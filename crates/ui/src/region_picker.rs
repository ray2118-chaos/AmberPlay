//! Interactive native Win32 region selector for partial-screen screenshots.
//!
//! Covers the entire virtual desktop with a semi-transparent darkened window and a crosshair
//! cursor. Dragging draws a clear cutout with a crisp accent border and `W x H` size readout;
//! releasing captures that exact physical region, and `Esc` or right-click cancels.

use std::cell::RefCell;

use windows::Win32::Foundation::{COLORREF, HINSTANCE, HWND, LPARAM, LRESULT, POINT, RECT, WPARAM};
use windows::Win32::Graphics::Gdi::{
    CreatePen, CreateSolidBrush, DeleteObject, FillRect, FrameRect, GetDC, InvalidateRect,
    PS_SOLID, ReleaseDC, SelectObject, SetBkMode, SetTextColor, TRANSPARENT, TextOutW,
};
use windows::Win32::System::LibraryLoader::GetModuleHandleW;
use windows::Win32::UI::HiDpi::{DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2, SetThreadDpiAwarenessContext};
use windows::Win32::UI::Input::KeyboardAndMouse::{ReleaseCapture, SetCapture, VK_ESCAPE};
use windows::Win32::UI::WindowsAndMessaging::{
    CreateWindowExW, DefWindowProcW, DestroyWindow, DispatchMessageW, GetMessageW, GetSystemMetrics,
    IDC_CROSS, LWA_ALPHA, LoadCursorW, MSG, PostQuitMessage, RegisterClassW, SM_CXVIRTUALSCREEN,
    SM_CYVIRTUALSCREEN, SM_XVIRTUALSCREEN, SM_YVIRTUALSCREEN, SW_SHOW, SetForegroundWindow,
    SetLayeredWindowAttributes, ShowWindow, TranslateMessage, WM_KEYDOWN, WM_LBUTTONDOWN,
    WM_LBUTTONUP, WM_MOUSEMOVE, WM_PAINT, WM_RBUTTONDOWN, WNDCLASSW, WS_EX_TOOLWINDOW,
    WS_EX_TOPMOST, WS_EX_LAYERED, WS_POPUP,
};
use windows::core::w;

#[derive(Clone, Copy, Debug)]
pub struct RegionRect {
    pub x: i32,
    pub y: i32,
    pub width: u32,
    pub height: u32,
}

struct PickerState {
    origin_x: i32,
    origin_y: i32,
    dragging: bool,
    start: (i32, i32),
    current: (i32, i32),
    accent: u32, // COLORREF 0x00BBGGRR
    result: Option<RegionRect>,
}

thread_local! {
    static STATE: RefCell<Option<PickerState>> = const { RefCell::new(None) };
}

pub fn pick_region_async(accent_rgb: [u8; 3], on_done: impl FnOnce(Option<RegionRect>) + Send + 'static) {
    let accent = (accent_rgb[0] as u32) | ((accent_rgb[1] as u32) << 8) | ((accent_rgb[2] as u32) << 16);
    std::thread::Builder::new()
        .name("amberplay-region".into())
        .spawn(move || {
            let picked = run_picker(accent);
            on_done(picked);
        })
        .ok();
}

fn normalized_rect(a: (i32, i32), b: (i32, i32)) -> RECT {
    RECT {
        left: a.0.min(b.0),
        top: a.1.min(b.1),
        right: a.0.max(b.0),
        bottom: a.1.max(b.1),
    }
}

unsafe extern "system" fn picker_wndproc(hwnd: HWND, msg: u32, wp: WPARAM, lp: LPARAM) -> LRESULT {
    let x = (lp.0 as u16) as i16 as i32;
    let y = ((lp.0 >> 16) as u16) as i16 as i32;
    match msg {
        WM_KEYDOWN => {
            if wp.0 as u16 == VK_ESCAPE.0 {
                let _ = DestroyWindow(hwnd);
                PostQuitMessage(0);
            }
            LRESULT(0)
        }
        WM_RBUTTONDOWN => {
            let _ = DestroyWindow(hwnd);
            PostQuitMessage(0);
            LRESULT(0)
        }
        WM_LBUTTONDOWN => {
            unsafe { SetCapture(hwnd) };
            STATE.with(|s| {
                if let Some(st) = s.borrow_mut().as_mut() {
                    st.dragging = true;
                    st.start = (x, y);
                    st.current = (x, y);
                }
            });
            let _ = unsafe { InvalidateRect(Some(hwnd), None, false) };
            LRESULT(0)
        }
        WM_MOUSEMOVE => {
            let dragging = STATE.with(|s| {
                if let Some(st) = s.borrow_mut().as_mut() {
                    if st.dragging {
                        st.current = (x, y);
                        return true;
                    }
                }
                false
            });
            if dragging {
                let _ = unsafe { InvalidateRect(Some(hwnd), None, false) };
            }
            LRESULT(0)
        }
        WM_LBUTTONUP => {
            let _ = unsafe { ReleaseCapture() };
            STATE.with(|s| {
                if let Some(st) = s.borrow_mut().as_mut() {
                    if st.dragging {
                        st.dragging = false;
                        let r = normalized_rect(st.start, (x, y));
                        let w = (r.right - r.left).max(0) as u32;
                        let h = (r.bottom - r.top).max(0) as u32;
                        if w >= 4 && h >= 4 {
                            st.result = Some(RegionRect {
                                x: st.origin_x + r.left,
                                y: st.origin_y + r.top,
                                width: w,
                                height: h,
                            });
                        }
                    }
                }
            });
            let _ = unsafe { DestroyWindow(hwnd) };
            unsafe { PostQuitMessage(0) };
            LRESULT(0)
        }
        WM_PAINT => {
            unsafe {
                let hdc = GetDC(Some(hwnd));
                let mut client = RECT::default();
                let _ = windows::Win32::UI::WindowsAndMessaging::GetClientRect(hwnd, &mut client);
                let bg = CreateSolidBrush(COLORREF(0x0010_1010));
                FillRect(hdc, &client, bg);
                let _ = DeleteObject(bg.into());

                STATE.with(|s| {
                    if let Some(st) = s.borrow().as_ref() {
                        if st.dragging {
                            let r = normalized_rect(st.start, st.current);
                            let fill = CreateSolidBrush(COLORREF(0x0038_3838));
                            FillRect(hdc, &r, fill);
                            let _ = DeleteObject(fill.into());

                            let border = CreateSolidBrush(COLORREF(st.accent));
                            FrameRect(hdc, &r, border);
                            let r2 = RECT {
                                left: r.left + 1,
                                top: r.top + 1,
                                right: r.right - 1,
                                bottom: r.bottom - 1,
                            };
                            FrameRect(hdc, &r2, border);
                            let _ = DeleteObject(border.into());

                            let w = (r.right - r.left).max(0);
                            let h = (r.bottom - r.top).max(0);
                            let label: Vec<u16> = format!("{w} × {h}").encode_utf16().collect();
                            let pen = CreatePen(PS_SOLID, 1, COLORREF(st.accent));
                            let old_p = SelectObject(hdc, pen.into());
                            SetBkMode(hdc, TRANSPARENT);
                            SetTextColor(hdc, COLORREF(0x00FF_FFFF));
                            let tx = r.left + 6;
                            let ty = if r.top >= 24 { r.top - 22 } else { r.top + 6 };
                            let _ = TextOutW(hdc, tx, ty, &label);
                            SelectObject(hdc, old_p);
                            let _ = DeleteObject(pen.into());
                        }
                    }
                });
                ReleaseDC(Some(hwnd), hdc);
                let _ = windows::Win32::Graphics::Gdi::ValidateRect(Some(hwnd), None);
            }
            LRESULT(0)
        }
        _ => unsafe { DefWindowProcW(hwnd, msg, wp, lp) },
    }
}

fn run_picker(accent: u32) -> Option<RegionRect> {
    unsafe {
        let _ = SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
        let vx = GetSystemMetrics(SM_XVIRTUALSCREEN);
        let vy = GetSystemMetrics(SM_YVIRTUALSCREEN);
        let vw = GetSystemMetrics(SM_CXVIRTUALSCREEN).max(1);
        let vh = GetSystemMetrics(SM_CYVIRTUALSCREEN).max(1);

        STATE.with(|s| {
            *s.borrow_mut() = Some(PickerState {
                origin_x: vx,
                origin_y: vy,
                dragging: false,
                start: (0, 0),
                current: (0, 0),
                accent,
                result: None,
            });
        });

        let hinst: HINSTANCE = GetModuleHandleW(None).unwrap_or_default().into();
        let cls = w!("AmberPlayRegionPicker");
        let cursor = LoadCursorW(None, IDC_CROSS).ok().unwrap_or_default();
        let wc = WNDCLASSW {
            lpfnWndProc: Some(picker_wndproc),
            hInstance: hinst,
            hCursor: cursor,
            lpszClassName: cls,
            ..Default::default()
        };
        let _ = RegisterClassW(&wc);

        let hwnd = CreateWindowExW(
            WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_LAYERED,
            cls,
            w!("Select Region"),
            WS_POPUP,
            vx,
            vy,
            vw,
            vh,
            None,
            None,
            Some(hinst),
            None,
        )
        .ok()?;
        let _ = SetLayeredWindowAttributes(hwnd, COLORREF(0), 110, LWA_ALPHA);
        let _ = ShowWindow(hwnd, SW_SHOW);
        let _ = SetForegroundWindow(hwnd);
        let _ = POINT::default();

        let mut msg = MSG::default();
        while GetMessageW(&mut msg, None, 0, 0).0 > 0 {
            let _ = TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        STATE.with(|s| s.borrow_mut().take().and_then(|st| st.result))
    }
}
