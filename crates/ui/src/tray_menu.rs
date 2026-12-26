//! Custom dark, accent-themed Win32 popup menu for the system tray icon.
//!
//! Replaces the default light Windows `TrackPopupMenu` so right-clicking the tray icon matches
//! AmberPlay's dark aesthetic and dynamically tracks the user's selected theme accent color.
//! The window is created only while the menu is open (0 RAM and 0% CPU when closed).

use std::cell::Cell;
use std::sync::atomic::{AtomicBool, Ordering};

use crossbeam_channel::Sender;
use windows::Win32::Foundation::{COLORREF, HINSTANCE, HWND, LPARAM, LRESULT, POINT, RECT, WPARAM};
use windows::Win32::Graphics::Gdi::{
    ANTIALIASED_QUALITY, BeginPaint, CLIP_DEFAULT_PRECIS, CreateFontW, CreateSolidBrush,
    DEFAULT_CHARSET, DT_LEFT, DT_NOPREFIX, DT_RIGHT, DT_SINGLELINE, DT_VCENTER, DeleteObject,
    DrawTextW, EndPaint, FF_DONTCARE, FW_NORMAL, FillRect, FrameRect, GetMonitorInfoW, HDC,
    MONITOR_DEFAULTTONEAREST, MONITORINFO, MonitorFromPoint, OUT_TT_PRECIS, PAINTSTRUCT,
    SelectObject, SetBkMode, SetTextColor, TRANSPARENT, InvalidateRect,
};
use windows::Win32::System::LibraryLoader::GetModuleHandleW;
use windows::Win32::UI::HiDpi::{
    DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2, GetDpiForMonitor, MDT_EFFECTIVE_DPI,
    SetThreadDpiAwarenessContext,
};
use windows::Win32::UI::Input::KeyboardAndMouse::VK_ESCAPE;
use windows::Win32::UI::WindowsAndMessaging::{
    CreateWindowExW, DefWindowProcW, DestroyWindow, DispatchMessageW, GetCursorPos, GetMessageW,
    GetWindowRect, KillTimer, MSG, PostQuitMessage, RegisterClassW, SW_SHOW, SetForegroundWindow,
    SetTimer, ShowWindow, TranslateMessage, WA_INACTIVE, WM_ACTIVATE, WM_DESTROY, WM_KEYDOWN,
    WM_KILLFOCUS, WM_LBUTTONDOWN, WM_LBUTTONUP, WM_MOUSEMOVE, WM_PAINT, WM_TIMER, WNDCLASSW,
    WS_EX_TOOLWINDOW, WS_EX_TOPMOST, WS_POPUP,
};
use windows::core::w;

const HOVER_TIMER_ID: usize = 1;

use crate::tray::TrayAction;

// Menu geometry in DIPs (compact fit for "Show Overlay  Alt+Z" and "Quit AmberPlay").
const MENU_W: f32 = 168.0;
const TOP_BAR_H: f32 = 3.0;
const PAD_V: f32 = 5.0;
const ROW_H: f32 = 30.0;
const SEP_H: f32 = 7.0;
const PAD_H: f32 = 12.0;
const FONT_PX: f32 = 13.0;

// Dark palette matching the main overlay and settings panel.
const BG_RGB: [u8; 3] = [0x18, 0x1B, 0x1F];
const BORDER_RGB: [u8; 3] = [0x30, 0x36, 0x3E];
const SEP_RGB: [u8; 3] = [0x2A, 0x2F, 0x36];
const TEXT_RGB: [u8; 3] = [0xF2, 0xF4, 0xF7];
const MUTED_RGB: [u8; 3] = [0x90, 0x98, 0xA4];

static OPEN: AtomicBool = AtomicBool::new(false);

struct MenuState {
    ui_visible: bool,
    accent_rgb: [u8; 3],
    scale: f32,
    hovered: Cell<Option<usize>>,
    pressed: Cell<Option<usize>>,
    tx: Sender<TrayAction>,
    row_rects: [RECT; 2],
    sep_y: i32,
    width: i32,
    height: i32,
}

thread_local! {
    static STATE: Cell<*const MenuState> = const { Cell::new(std::ptr::null()) };
}

fn colorref([r, g, b]: [u8; 3]) -> COLORREF {
    COLORREF((r as u32) | ((g as u32) << 8) | ((b as u32) << 16))
}

fn hit_row(state: &MenuState, y: i32) -> Option<usize> {
    for (i, r) in state.row_rects.iter().enumerate() {
        if y >= r.top && y < r.bottom {
            return Some(i);
        }
    }
    None
}

fn fill_rgb(hdc: HDC, rect: &RECT, rgb: [u8; 3]) {
    unsafe {
        let brush = CreateSolidBrush(colorref(rgb));
        FillRect(hdc, rect, brush);
        let _ = DeleteObject(brush.into());
    }
}

fn paint_menu(hwnd: HWND, state: &MenuState) {
    unsafe {
        let mut ps = PAINTSTRUCT::default();
        let hdc = BeginPaint(hwnd, &mut ps);

        let full = RECT { left: 0, top: 0, right: state.width, bottom: state.height };
        fill_rgb(hdc, &full, BG_RGB);

        // 1 px subtle border framing the dark panel.
        let border_brush = CreateSolidBrush(colorref(BORDER_RGB));
        FrameRect(hdc, &full, border_brush);
        let _ = DeleteObject(border_brush.into());

        // Top theme accent stripe.
        let bar_h = (TOP_BAR_H * state.scale).round().max(2.0) as i32;
        let bar_rect = RECT { left: 0, top: 0, right: state.width, bottom: bar_h };
        fill_rgb(hdc, &bar_rect, state.accent_rgb);

        // Separator hairline between Show/Hide and Quit.
        let sep_pad = (PAD_H * state.scale).round() as i32;
        let sep_rect = RECT {
            left: sep_pad,
            top: state.sep_y,
            right: state.width - sep_pad,
            bottom: state.sep_y + 1,
        };
        fill_rgb(hdc, &sep_rect, SEP_RGB);

        let font = CreateFontW(
            -(FONT_PX * state.scale).round() as i32,
            0,
            0,
            0,
            FW_NORMAL.0 as i32,
            0,
            0,
            0,
            DEFAULT_CHARSET,
            OUT_TT_PRECIS,
            CLIP_DEFAULT_PRECIS,
            ANTIALIASED_QUALITY,
            FF_DONTCARE.0 as u32,
            w!("Segoe UI"),
        );
        let old_font = SelectObject(hdc, font.into());
        SetBkMode(hdc, TRANSPARENT);

        let hovered = state.hovered.get();
        let primary_label = if state.ui_visible { "Hide Overlay" } else { "Show Overlay" };
        let items: [(&str, &str); 2] = [(primary_label, "Alt+Z"), ("Quit AmberPlay", "")];

        for (i, (label, hint)) in items.iter().enumerate() {
            let mut r = state.row_rects[i];
            let is_hov = hovered == Some(i);
            if is_hov {
                let hi = RECT { left: 1, top: r.top, right: state.width - 1, bottom: r.bottom };
                fill_rgb(hdc, &hi, state.accent_rgb);
            }
            r.left = sep_pad;
            r.right = state.width - sep_pad;

            SetTextColor(hdc, colorref(TEXT_RGB));
            let mut label_w: Vec<u16> = label.encode_utf16().collect();
            let _ = DrawTextW(hdc, &mut label_w, &mut r, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);

            if !hint.is_empty() {
                SetTextColor(hdc, colorref(if is_hov { TEXT_RGB } else { MUTED_RGB }));
                let mut hint_w: Vec<u16> = hint.encode_utf16().collect();
                let _ = DrawTextW(hdc, &mut hint_w, &mut r, DT_RIGHT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
            }
        }

        SelectObject(hdc, old_font);
        let _ = DeleteObject(font.into());
        let _ = EndPaint(hwnd, &ps);
    }
}

unsafe extern "system" fn menu_wndproc(hwnd: HWND, msg: u32, wp: WPARAM, lp: LPARAM) -> LRESULT {
    let ptr = STATE.with(|c| c.get());
    if ptr.is_null() {
        return unsafe { DefWindowProcW(hwnd, msg, wp, lp) };
    }
    let state = unsafe { &*ptr };

    match msg {
        WM_PAINT => {
            paint_menu(hwnd, state);
            LRESULT(0)
        }
        WM_MOUSEMOVE => {
            let y = ((lp.0 >> 16) & 0xFFFF) as i16 as i32;
            let hit = hit_row(state, y);
            if state.hovered.get() != hit {
                state.hovered.set(hit);
                unsafe {
                    if hit.is_some() {
                        let _ = SetTimer(Some(hwnd), HOVER_TIMER_ID, 60, None);
                    }
                    let _ = InvalidateRect(Some(hwnd), None, false);
                }
            }
            LRESULT(0)
        }
        WM_TIMER => {
            // Clear hover highlight if the cursor leaves the menu bounds.
            if wp.0 == HOVER_TIMER_ID && state.hovered.get().is_some() {
                let mut pt = POINT::default();
                let mut rc = RECT::default();
                unsafe {
                    if GetCursorPos(&mut pt).is_ok() && GetWindowRect(hwnd, &mut rc).is_ok() {
                        let inside = pt.x >= rc.left && pt.x < rc.right && pt.y >= rc.top && pt.y < rc.bottom;
                        if !inside {
                            state.hovered.set(None);
                            let _ = KillTimer(Some(hwnd), HOVER_TIMER_ID);
                            let _ = InvalidateRect(Some(hwnd), None, false);
                        }
                    }
                }
            }
            LRESULT(0)
        }
        WM_LBUTTONDOWN => {
            let y = ((lp.0 >> 16) & 0xFFFF) as i16 as i32;
            state.pressed.set(hit_row(state, y));
            LRESULT(0)
        }
        WM_LBUTTONUP => {
            let y = ((lp.0 >> 16) & 0xFFFF) as i16 as i32;
            let hit = hit_row(state, y);
            let down = state.pressed.take();
            if hit.is_some() && hit == down {
                let action = if hit == Some(0) { TrayAction::ShowHide } else { TrayAction::Quit };
                let _ = state.tx.send(action);
            }
            unsafe { let _ = DestroyWindow(hwnd); }
            LRESULT(0)
        }
        WM_KEYDOWN => {
            if wp.0 as u16 == VK_ESCAPE.0 {
                unsafe { let _ = DestroyWindow(hwnd); }
            }
            LRESULT(0)
        }
        WM_ACTIVATE => {
            if (wp.0 & 0xFFFF) == WA_INACTIVE as usize {
                unsafe { let _ = DestroyWindow(hwnd); }
            }
            LRESULT(0)
        }
        WM_KILLFOCUS => {
            unsafe { let _ = DestroyWindow(hwnd); }
            LRESULT(0)
        }
        WM_DESTROY => {
            unsafe { PostQuitMessage(0); }
            LRESULT(0)
        }
        _ => unsafe { DefWindowProcW(hwnd, msg, wp, lp) },
    }
}

/// Opens the dark, accent-themed tray popup menu near screen point `(x, y)`.
///
/// Spawns a short-lived thread for its own modal message loop so the GPUI event loop never blocks.
pub fn open_popup(x: i32, y: i32, ui_visible: bool, accent_rgb: [u8; 3], tx: Sender<TrayAction>) {
    if OPEN.swap(true, Ordering::AcqRel) {
        return;
    }
    let _ = std::thread::Builder::new()
        .name("amberplay-tray-menu".into())
        .spawn(move || {
            run_popup(x, y, ui_visible, accent_rgb, tx);
            OPEN.store(false, Ordering::Release);
        });
}

fn run_popup(anchor_x: i32, anchor_y: i32, ui_visible: bool, accent_rgb: [u8; 3], tx: Sender<TrayAction>) {
    unsafe {
        let _ = SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
        let mon = MonitorFromPoint(POINT { x: anchor_x, y: anchor_y }, MONITOR_DEFAULTTONEAREST);
        let mut info = MONITORINFO { cbSize: size_of::<MONITORINFO>() as u32, ..Default::default() };
        let _ = GetMonitorInfoW(mon, &mut info);
        let (mut dx, mut dy) = (96u32, 96u32);
        let _ = GetDpiForMonitor(mon, MDT_EFFECTIVE_DPI, &mut dx, &mut dy);
        let scale = dx as f32 / 96.0;

        let width = (MENU_W * scale).round() as i32;
        let top_bar = (TOP_BAR_H * scale).round().max(2.0) as i32;
        let pad_v = (PAD_V * scale).round() as i32;
        let row_h = (ROW_H * scale).round() as i32;
        let sep_h = (SEP_H * scale).round() as i32;
        let r0_top = top_bar + pad_v;
        let r0_bot = r0_top + row_h;
        let sep_y = r0_bot + sep_h / 2;
        let r1_top = r0_bot + sep_h;
        let r1_bot = r1_top + row_h;
        let height = r1_bot + pad_v;

        // Place menu above and left-aligned from the tray icon cursor, clamped inside monitor bounds.
        let mr = info.rcMonitor;
        let px = anchor_x.clamp(mr.left + 4, (mr.right - width - 4).max(mr.left + 4));
        let py = if anchor_y - height >= mr.top + 4 {
            anchor_y - height
        } else {
            anchor_y.clamp(mr.top + 4, (mr.bottom - height - 4).max(mr.top + 4))
        };

        let state = MenuState {
            ui_visible,
            accent_rgb,
            scale,
            hovered: Cell::new(None),
            pressed: Cell::new(None),
            tx,
            row_rects: [
                RECT { left: 0, top: r0_top, right: width, bottom: r0_bot },
                RECT { left: 0, top: r1_top, right: width, bottom: r1_bot },
            ],
            sep_y,
            width,
            height,
        };
        STATE.with(|c| c.set(&state));

        let hinst: HINSTANCE = GetModuleHandleW(None).unwrap_or_default().into();
        let cls = w!("AmberPlayTrayMenu");
        let wc = WNDCLASSW {
            lpfnWndProc: Some(menu_wndproc),
            hInstance: hinst,
            lpszClassName: cls,
            ..Default::default()
        };
        let _ = RegisterClassW(&wc);
        let hwnd = CreateWindowExW(
            WS_EX_TOPMOST | WS_EX_TOOLWINDOW,
            cls,
            w!(""),
            WS_POPUP,
            px,
            py,
            width,
            height,
            None,
            None,
            Some(hinst),
            None,
        )
        .unwrap_or_default();

        if !hwnd.0.is_null() {
            let _ = ShowWindow(hwnd, SW_SHOW);
            let _ = SetForegroundWindow(hwnd);
            let mut msg = MSG::default();
            while GetMessageW(&mut msg, None, 0, 0).0 > 0 {
                let _ = TranslateMessage(&msg);
                DispatchMessageW(&msg);
            }
        }

        STATE.with(|c| c.set(std::ptr::null()));
    }
}
