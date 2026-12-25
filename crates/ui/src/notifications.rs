//! Layered click-through notification toast window with symmetric fade-in/out speed,
//! reusable GDI DIB/DC (zero per-frame alloc/free), and WDA_EXCLUDEFROMCAPTURE support.

use std::collections::VecDeque;
use std::sync::atomic::{AtomicBool, Ordering};
use std::time::Instant;

use crossbeam_channel::{Receiver, Sender};
use windows::core::w;
use windows::Win32::Foundation::{COLORREF, HWND, LPARAM, LRESULT, POINT, RECT, SIZE, WPARAM};
use windows::Win32::Graphics::Gdi::{
    CreateCompatibleDC, CreateDIBSection, CreateFontW, DeleteDC, DeleteObject, DrawTextW,
    GetDC, ReleaseDC, SelectObject, SetBkMode, SetTextColor, AC_SRC_ALPHA, AC_SRC_OVER,
    ANTIALIASED_QUALITY, BITMAPINFO, BITMAPINFOHEADER, BI_RGB, BLENDFUNCTION,
    CLIP_DEFAULT_PRECIS, DEFAULT_CHARSET, DIB_RGB_COLORS, DT_END_ELLIPSIS, DT_NOPREFIX,
    DT_SINGLELINE, DT_VCENTER, FF_DONTCARE, FW_SEMIBOLD, OUT_TT_PRECIS, TRANSPARENT,
};
use windows::Win32::System::LibraryLoader::GetModuleHandleW;
use windows::Win32::System::Threading::GetCurrentThreadId;
use windows::Win32::UI::WindowsAndMessaging::{
    CreateWindowExW, DefWindowProcW, DispatchMessageW, GetMessageW, GetSystemMetrics,
    KillTimer, PeekMessageW, PostThreadMessageW, RegisterClassW, SetTimer,
    SetWindowDisplayAffinity, SetWindowPos, ShowWindow, TranslateMessage, UpdateLayeredWindow,
    HWND_TOPMOST, MSG, PM_NOREMOVE, SM_CXSCREEN, SWP_NOACTIVATE, SWP_NOMOVE, SWP_NOSIZE,
    SW_HIDE, SW_SHOWNOACTIVATE, ULW_ALPHA, WDA_EXCLUDEFROMCAPTURE, WDA_NONE, WM_APP, WM_TIMER,
    WNDCLASSW, WS_EX_LAYERED, WS_EX_NOACTIVATE, WS_EX_TOOLWINDOW, WS_EX_TOPMOST,
    WS_EX_TRANSPARENT, WS_POPUP,
};

const W: i32 = 300;
const H: i32 = 56;
const FADE_SECS: f32 = 0.28; // Symmetric fade-in and fade-out speed.
const HOLD_SECS: f32 = 3.2;

static HIDE_CAPTURE: AtomicBool = AtomicBool::new(false);

pub fn set_hide_from_capture(hide: bool) {
    HIDE_CAPTURE.store(hide, Ordering::Relaxed);
}

#[derive(Clone)]
pub struct Notifier {
    tx: Sender<(String, bool)>,
    thread_id: u32,
}

impl Notifier {
    pub fn spawn() -> Self {
        let (tx, rx) = crossbeam_channel::unbounded();
        let (id_tx, id_rx) = crossbeam_channel::bounded(1);
        std::thread::Builder::new()
            .name("notifications".into())
            .spawn(move || {
                let mut msg = MSG::default();
                unsafe {
                    let _ = PeekMessageW(&mut msg, None, 0, 0, PM_NOREMOVE);
                    let _ = id_tx.send(GetCurrentThreadId());
                }
                run(rx);
            })
            .expect("spawn notifications");
        Self { tx, thread_id: id_rx.recv().unwrap_or(0) }
    }

    pub fn show(&self, text: impl Into<String>, is_error: bool) {
        let _ = self.tx.send((text.into(), is_error));
        unsafe {
            let _ = PostThreadMessageW(self.thread_id, WM_APP, WPARAM(0), LPARAM(0));
        }
    }
}

unsafe extern "system" fn wndproc(h: HWND, m: u32, w: WPARAM, l: LPARAM) -> LRESULT {
    unsafe { DefWindowProcW(h, m, w, l) }
}

fn render_card_bgra(text: &str, is_error: bool) -> Vec<u8> {
    let mut px = vec![0u8; (W * H * 4) as usize];
    let accent: [u8; 3] = if is_error { [0x4D, 0x48, 0xE5] } else { [0x35, 0x39, 0xE5] }; // BGR (#E53935 red)
    // Background dark translucent panel + 4px left accent bar.
    for y in 0..H {
        for x in 0..W {
            let i = ((y * W + x) * 4) as usize;
            if x < 4 {
                px[i] = accent[0];
                px[i + 1] = accent[1];
                px[i + 2] = accent[2];
                px[i + 3] = 245;
            } else {
                px[i] = 20;
                px[i + 1] = 20;
                px[i + 2] = 22;
                px[i + 3] = 225;
            }
        }
    }
    // Draw text onto a temporary GDI DIB mask and blend cleanly over the card.
    unsafe {
        let dc = CreateCompatibleDC(None);
        let bmi = BITMAPINFO {
            bmiHeader: BITMAPINFOHEADER {
                biSize: std::mem::size_of::<BITMAPINFOHEADER>() as u32,
                biWidth: W,
                biHeight: -H,
                biPlanes: 1,
                biBitCount: 32,
                biCompression: BI_RGB.0,
                ..Default::default()
            },
            ..Default::default()
        };
        let mut bits = std::ptr::null_mut();
        if let Ok(bmp) = CreateDIBSection(Some(dc), &bmi, DIB_RGB_COLORS, &mut bits, None, 0) {
            let old = SelectObject(dc, bmp.into());
            let font = CreateFontW(
                -15,
                0,
                0,
                0,
                FW_SEMIBOLD.0 as i32,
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
            let old_f = SelectObject(dc, font.into());
            SetBkMode(dc, TRANSPARENT);
            SetTextColor(dc, COLORREF(0x00FF_FFFF));
            let mut wide: Vec<u16> = text.encode_utf16().collect();
            let mut rc = RECT { left: 16, top: 0, right: W - 12, bottom: H };
            DrawTextW(dc, &mut wide, &mut rc, DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);
            let mask = std::slice::from_raw_parts(bits as *const u8, (W * H * 4) as usize);
            for i in (0..px.len()).step_by(4) {
                let a = mask[i].max(mask[i + 1]).max(mask[i + 2]) as u32;
                if a > 0 {
                    px[i] = ((245 * a + px[i] as u32 * (255 - a)) / 255) as u8;
                    px[i + 1] = ((245 * a + px[i + 1] as u32 * (255 - a)) / 255) as u8;
                    px[i + 2] = ((245 * a + px[i + 2] as u32 * (255 - a)) / 255) as u8;
                    px[i + 3] = px[i + 3].max(a as u8);
                }
            }
            SelectObject(dc, old_f);
            SelectObject(dc, old);
            let _ = DeleteObject(font.into());
            let _ = DeleteObject(bmp.into());
        }
        let _ = DeleteDC(dc);
    }
    px
}

fn run(rx: Receiver<(String, bool)>) {
    unsafe {
        let inst = GetModuleHandleW(None).unwrap_or_default();
        let class = WNDCLASSW {
            lpfnWndProc: Some(wndproc),
            hInstance: inst.into(),
            lpszClassName: w!("AmberPlayToast"),
            ..Default::default()
        };
        RegisterClassW(&class);
        let hwnd = match CreateWindowExW(
            WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOPMOST | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW,
            w!("AmberPlayToast"),
            w!(""),
            WS_POPUP,
            0,
            0,
            W,
            H,
            None,
            None,
            Some(inst.into()),
            None,
        ) {
            Ok(h) => h,
            Err(_) => return,
        };

        // Single reusable DIB/DC for all toast frames (zero per-frame alloc/free).
        let screen = GetDC(None);
        let mem_dc = CreateCompatibleDC(Some(screen));
        let bmi = BITMAPINFO {
            bmiHeader: BITMAPINFOHEADER {
                biSize: std::mem::size_of::<BITMAPINFOHEADER>() as u32,
                biWidth: W,
                biHeight: -H,
                biPlanes: 1,
                biBitCount: 32,
                biCompression: BI_RGB.0,
                ..Default::default()
            },
            ..Default::default()
        };
        let mut bits = std::ptr::null_mut();
        let Ok(bmp) = CreateDIBSection(Some(mem_dc), &bmi, DIB_RGB_COLORS, &mut bits, None, 0) else {
            let _ = DeleteDC(mem_dc);
            ReleaseDC(None, screen);
            return;
        };
        let old_bmp = SelectObject(mem_dc, bmp.into());

        let mut queue: VecDeque<(String, bool)> = VecDeque::new();
        let mut current: Option<(Vec<u8>, Instant)> = None;
        let mut timer_on = false;
        let mut msg = MSG::default();

        while GetMessageW(&mut msg, None, 0, 0).0 > 0 {
            if msg.message == WM_APP {
                queue.extend(rx.try_iter());
                let aff = if HIDE_CAPTURE.load(Ordering::Relaxed) { WDA_EXCLUDEFROMCAPTURE } else { WDA_NONE };
                let _ = SetWindowDisplayAffinity(hwnd, aff);
            } else if msg.message != WM_TIMER {
                let _ = TranslateMessage(&msg);
                DispatchMessageW(&msg);
                continue;
            }

            if current.is_none() {
                if let Some((text, is_err)) = queue.pop_front() {
                    current = Some((render_card_bgra(&text, is_err), Instant::now()));
                    if !timer_on {
                        let _ = ShowWindow(hwnd, SW_SHOWNOACTIVATE);
                        let _ = SetWindowPos(hwnd, Some(HWND_TOPMOST), 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
                        SetTimer(Some(hwnd), 1, 16, None);
                        timer_on = true;
                    }
                }
            }

            if let Some((ref card, started)) = current {
                let t = started.elapsed().as_secs_f32();
                let total = FADE_SECS + HOLD_SECS + FADE_SECS;
                if t >= total {
                    current = None;
                    if queue.is_empty() && timer_on {
                        let _ = KillTimer(Some(hwnd), 1);
                        let _ = ShowWindow(hwnd, SW_HIDE);
                        timer_on = false;
                    }
                    continue;
                }
                // Symmetric slow fade-in and fade-out.
                let alpha = if t < FADE_SECS {
                    t / FADE_SECS
                } else if t > FADE_SECS + HOLD_SECS {
                    1.0 - (t - FADE_SECS - HOLD_SECS) / FADE_SECS
                } else {
                    1.0
                }
                .clamp(0.0, 1.0);
                std::ptr::copy_nonoverlapping(card.as_ptr(), bits as *mut u8, card.len());
                let x = GetSystemMetrics(SM_CXSCREEN) - W - 16;
                let y = 24;
                let blend = BLENDFUNCTION {
                    BlendOp: AC_SRC_OVER as u8,
                    BlendFlags: 0,
                    SourceConstantAlpha: (alpha * 255.0).round() as u8,
                    AlphaFormat: AC_SRC_ALPHA as u8,
                };
                let _ = UpdateLayeredWindow(
                    hwnd,
                    Some(screen),
                    Some(&POINT { x, y }),
                    Some(&SIZE { cx: W, cy: H }),
                    Some(mem_dc),
                    Some(&POINT::default()),
                    COLORREF(0),
                    Some(&blend),
                    ULW_ALPHA,
                );
            }
        }
        SelectObject(mem_dc, old_bmp);
        let _ = DeleteObject(bmp.into());
        let _ = DeleteDC(mem_dc);
        ReleaseDC(None, screen);
    }
}
