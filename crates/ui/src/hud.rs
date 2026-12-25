//! Minimal corner status HUD layered window (continuous X/Y, min 12 px, grey slashed mic/cam off).

use amberplay_core::config::GeneralConfig;
use amberplay_core::EngineStatus;
use windows::core::w;
use windows::Win32::Foundation::{COLORREF, HWND, LPARAM, LRESULT, POINT, SIZE, WPARAM};
use windows::Win32::Graphics::Gdi::{
    CreateCompatibleDC, CreateDIBSection, DeleteDC, DeleteObject, GetDC, ReleaseDC, SelectObject,
    AC_SRC_ALPHA, AC_SRC_OVER, BITMAPINFO, BITMAPINFOHEADER, BI_RGB, BLENDFUNCTION, DIB_RGB_COLORS,
};
use windows::Win32::System::LibraryLoader::GetModuleHandleW;
use windows::Win32::UI::WindowsAndMessaging::{
    CreateWindowExW, DefWindowProcW, GetSystemMetrics, RegisterClassW, SetWindowDisplayAffinity,
    SetWindowPos, ShowWindow, UpdateLayeredWindow, HWND_TOPMOST, SM_CXSCREEN, SM_CYSCREEN,
    SWP_NOACTIVATE, SWP_NOMOVE, SWP_NOSIZE, SW_HIDE, SW_SHOWNOACTIVATE, ULW_ALPHA,
    WDA_EXCLUDEFROMCAPTURE, WDA_NONE, WNDCLASSW, WS_EX_LAYERED, WS_EX_NOACTIVATE,
    WS_EX_TOOLWINDOW, WS_EX_TOPMOST, WS_EX_TRANSPARENT, WS_POPUP,
};

pub struct HudWindow {
    hwnd: HWND,
    last_sig: (bool, bool, bool, bool, u32, i32, i32, bool),
}

unsafe extern "system" fn wndproc(h: HWND, m: u32, w: WPARAM, l: LPARAM) -> LRESULT {
    unsafe { DefWindowProcW(h, m, w, l) }
}

impl HudWindow {
    pub fn new() -> Option<Self> {
        unsafe {
            let inst = GetModuleHandleW(None).ok()?;
            let class = WNDCLASSW {
                lpfnWndProc: Some(wndproc),
                hInstance: inst.into(),
                lpszClassName: w!("AmberPlayHud"),
                ..Default::default()
            };
            RegisterClassW(&class);
            let hwnd = CreateWindowExW(
                WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOPMOST | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW,
                w!("AmberPlayHud"),
                w!(""),
                WS_POPUP,
                0,
                0,
                16,
                16,
                None,
                None,
                Some(inst.into()),
                None,
            )
            .ok()?;
            Some(Self {
                hwnd,
                last_sig: (false, false, false, false, 0, -1, -1, false),
            })
        }
    }

    /// Updates HUD only when state/position/size changes (0 GPU/CPU work otherwise).
    pub fn sync(&mut self, cfg: &GeneralConfig, st: &EngineStatus) {
        let show = cfg.hud_enabled && (st.recording || st.replay_running);
        let sz = cfg.hud_size_px.clamp(12.0, 96.0).round() as i32;
        let gap = (sz / 3).max(4);
        let icons = 3; // status dot, mic, cam-off
        let w = icons * sz + (icons + 1) * gap;
        let h = sz + gap;
        let sw = unsafe { GetSystemMetrics(SM_CXSCREEN) };
        let sh = unsafe { GetSystemMetrics(SM_CYSCREEN) };
        let x = ((sw - w) as f32 * cfg.hud_x.clamp(0.0, 1.0)).round() as i32;
        let y = ((sh - h) as f32 * cfg.hud_y.clamp(0.0, 1.0)).round() as i32;
        let sig = (
            show,
            st.recording,
            st.recording_paused,
            st.mic_muted,
            sz as u32,
            x,
            y,
            cfg.hide_ui_from_capture,
        );
        if self.last_sig == sig {
            return;
        }
        self.last_sig = sig;
        unsafe {
            let aff = if cfg.hide_ui_from_capture { WDA_EXCLUDEFROMCAPTURE } else { WDA_NONE };
            let _ = SetWindowDisplayAffinity(self.hwnd, aff);
            if !show {
                let _ = ShowWindow(self.hwnd, SW_HIDE);
                return;
            }
            let _ = ShowWindow(self.hwnd, SW_SHOWNOACTIVATE);
            let _ = SetWindowPos(self.hwnd, Some(HWND_TOPMOST), 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        }

        // Draw crisp circular status dots (record/replay red/amber, mic green/grey slashed, cam grey slashed).
        let mut px = vec![0u8; (w * h * 4) as usize];
        let draw_dot = |buf: &mut [u8], cx: i32, cy: i32, r: f32, bgr: [u8; 3], slash: bool| {
            for py in 0..h {
                for px_x in 0..w {
                    let dx = px_x as f32 - cx as f32;
                    let dy = py as f32 - cy as f32;
                    let d = (dx * dx + dy * dy).sqrt();
                    if d <= r {
                        let i = ((py * w + px_x) * 4) as usize;
                        buf[i] = bgr[0];
                        buf[i + 1] = bgr[1];
                        buf[i + 2] = bgr[2];
                        buf[i + 3] = 235;
                    }
                    if slash && (dx - dy).abs() <= 1.2 && d <= r + 1.5 {
                        let i = ((py * w + px_x) * 4) as usize;
                        buf[i] = 220;
                        buf[i + 1] = 220;
                        buf[i + 2] = 220;
                        buf[i + 3] = 250;
                    }
                }
            }
        };
        let r = (sz as f32 * 0.42).max(4.0);
        let cy = h / 2;
        let rec_bgr = if st.recording && !st.recording_paused {
            [0x35, 0x39, 0xE5] // red
        } else if st.recording_paused {
            [0x00, 0xA5, 0xFF] // amber
        } else {
            [0x35, 0x7A, 0xE5] // replay warm red-orange
        };
        let mic_bgr = if st.mic_muted { [120, 120, 125] } else { [0x50, 0xB9, 0x3F] };
        let cam_bgr = [110, 110, 115]; // grey slashed off
        draw_dot(&mut px, gap + sz / 2, cy, r, rec_bgr, false);
        draw_dot(&mut px, gap * 2 + sz + sz / 2, cy, r, mic_bgr, st.mic_muted);
        draw_dot(&mut px, gap * 3 + sz * 2 + sz / 2, cy, r, cam_bgr, true);

        unsafe {
            let screen = GetDC(None);
            let dc = CreateCompatibleDC(Some(screen));
            let bmi = BITMAPINFO {
                bmiHeader: BITMAPINFOHEADER {
                    biSize: std::mem::size_of::<BITMAPINFOHEADER>() as u32,
                    biWidth: w,
                    biHeight: -h,
                    biPlanes: 1,
                    biBitCount: 32,
                    biCompression: BI_RGB.0,
                    ..Default::default()
                },
                ..Default::default()
            };
            let mut bits = std::ptr::null_mut();
            if let Ok(bmp) = CreateDIBSection(Some(dc), &bmi, DIB_RGB_COLORS, &mut bits, None, 0) {
                std::ptr::copy_nonoverlapping(px.as_ptr(), bits as *mut u8, px.len());
                let old = SelectObject(dc, bmp.into());
                let blend = BLENDFUNCTION {
                    BlendOp: AC_SRC_OVER as u8,
                    BlendFlags: 0,
                    SourceConstantAlpha: 255,
                    AlphaFormat: AC_SRC_ALPHA as u8,
                };
                let _ = UpdateLayeredWindow(
                    self.hwnd,
                    Some(screen),
                    Some(&POINT { x, y }),
                    Some(&SIZE { cx: w, cy: h }),
                    Some(dc),
                    Some(&POINT::default()),
                    COLORREF(0),
                    Some(&blend),
                    ULW_ALPHA,
                );
                SelectObject(dc, old);
                let _ = DeleteObject(bmp.into());
            }
            let _ = DeleteDC(dc);
            ReleaseDC(None, screen);
        }
    }
}
