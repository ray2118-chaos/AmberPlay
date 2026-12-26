//! Ultra-lightweight native Win32 click-through HUD indicator window.
//!
//! - Uses `WS_EX_TOPMOST | WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE`
//!   so clicks pass straight through (including over the Windows taskbar).
//! - Positions against full monitor bounds (`rcMonitor`, NOT `rcWork`) so 0% / 100% reaches the
//!   absolute screen corner and can sit directly over the taskbar.
//! - Uses `UpdateLayeredWindow` with premultiplied BGRA DIB: 0% GPU, ~0 MB RAM, 0% CPU when idle.

use std::sync::Arc;
use std::thread::JoinHandle;

use amberplay_core::config::Config;
use amberplay_core::EngineStatus;
use image::imageops::{FilterType, resize};
use image::{Rgba, RgbaImage};
use parking_lot::Mutex;
use windows::Win32::Foundation::{COLORREF, HINSTANCE, HWND, LPARAM, LRESULT, POINT, SIZE, WPARAM};
use windows::Win32::Graphics::Gdi::{
    AC_SRC_ALPHA, AC_SRC_OVER, BI_RGB, BITMAPINFO, BITMAPINFOHEADER, BLENDFUNCTION,
    CreateCompatibleDC, CreateDIBSection, DIB_RGB_COLORS, DeleteDC, DeleteObject,
    GetMonitorInfoW, MONITOR_DEFAULTTOPRIMARY, MONITORINFO, MonitorFromPoint, SelectObject,
};
use windows::Win32::System::LibraryLoader::GetModuleHandleW;
use windows::Win32::System::Threading::GetCurrentThreadId;
use windows::Win32::UI::WindowsAndMessaging::{
    CreateWindowExW, DefWindowProcW, DestroyWindow, DispatchMessageW, GetMessageW, MSG,
    PM_NOREMOVE, PeekMessageW, PostThreadMessageW, RegisterClassW, SW_HIDE, SW_SHOWNOACTIVATE,
    SetWindowDisplayAffinity, ShowWindow, TranslateMessage, ULW_ALPHA, UpdateLayeredWindow,
    WDA_EXCLUDEFROMCAPTURE, WDA_NONE, WM_APP, WM_QUIT, WNDCLASSW, WS_EX_LAYERED,
    WS_EX_NOACTIVATE, WS_EX_TOOLWINDOW, WS_EX_TOPMOST, WS_EX_TRANSPARENT, WS_POPUP,
};
use windows::core::w;

#[derive(Clone, Debug, PartialEq)]
pub struct HudState {
    pub enabled: bool,
    pub horizontal: bool,
    pub x_norm: f32,
    pub y_norm: f32,
    pub size_px: u32,
    pub show_record: bool,
    pub show_replay: bool,
    pub show_mic: bool,
    pub show_camera: bool,
    pub recording: bool,
    pub recording_paused: bool,
    pub replay_running: bool,
    pub mic_muted: bool,
    pub camera_on: bool,
    pub hide_from_capture: bool,
    pub accent_rgb: [u8; 3],
}

impl HudState {
    pub fn from_cfg_status(cfg: &Config, st: &EngineStatus, camera_on: bool) -> Self {
        let g = &cfg.general;
        Self {
            enabled: g.hud_enabled,
            horizontal: g.hud_horizontal,
            x_norm: g.hud_x.clamp(0.0, 1.0),
            y_norm: g.hud_y.clamp(0.0, 1.0),
            size_px: g.hud_size_px.round().clamp(12.0, 96.0) as u32,
            show_record: g.hud_show_record,
            show_replay: g.hud_show_replay,
            show_mic: g.hud_show_mic,
            show_camera: g.hud_show_camera,
            recording: st.recording,
            recording_paused: st.recording_paused,
            replay_running: st.replay_running,
            mic_muted: cfg.audio.mic_muted || st.mic_muted,
            camera_on,
            hide_from_capture: g.hide_ui_from_capture,
            accent_rgb: crate::theme::parse_hex_rgb(&g.accent_color),
        }
    }
}

pub struct Hud {
    thread_id: u32,
    state: Arc<Mutex<(HudState, Option<HudState>)>>,
    thread: Option<JoinHandle<()>>,
}

impl Hud {
    pub fn spawn(initial: HudState) -> Self {
        let state = Arc::new(Mutex::new((initial, None)));
        let st_bg = state.clone();
        let (tx, rx) = crossbeam_channel::bounded(1);
        let thread = std::thread::Builder::new()
            .name("amberplay-hud".into())
            .spawn(move || run_hud_thread(st_bg, tx))
            .expect("spawn hud thread");
        let thread_id = rx.recv().unwrap_or(0);
        unsafe {
            let _ = PostThreadMessageW(thread_id, WM_APP, WPARAM(0), LPARAM(0));
        }
        Self { thread_id, state, thread: Some(thread) }
    }

    pub fn sync(&self, next: HudState) {
        {
            let mut guard = self.state.lock();
            if guard.0 == next {
                return;
            }
            guard.0 = next;
        }
        unsafe {
            let _ = PostThreadMessageW(self.thread_id, WM_APP, WPARAM(0), LPARAM(0));
        }
    }
}

impl Drop for Hud {
    fn drop(&mut self) {
        unsafe {
            let _ = PostThreadMessageW(self.thread_id, WM_QUIT, WPARAM(0), LPARAM(0));
        }
        if let Some(t) = self.thread.take() {
            let _ = t.join();
        }
    }
}

unsafe extern "system" fn hud_wndproc(hwnd: HWND, msg: u32, wp: WPARAM, lp: LPARAM) -> LRESULT {
    unsafe { DefWindowProcW(hwnd, msg, wp, lp) }
}

fn primary_monitor_rect() -> (i32, i32, i32, i32) {
    unsafe {
        let mon = MonitorFromPoint(POINT { x: 0, y: 0 }, MONITOR_DEFAULTTOPRIMARY);
        let mut info = MONITORINFO {
            cbSize: std::mem::size_of::<MONITORINFO>() as u32,
            ..Default::default()
        };
        if GetMonitorInfoW(mon, &mut info).as_bool() {
            let r = info.rcMonitor; // Full monitor bounds (includes taskbar!)
            return (r.left, r.top, r.right - r.left, r.bottom - r.top);
        }
    }
    (0, 0, 1920, 1080)
}

fn run_hud_thread(state: Arc<Mutex<(HudState, Option<HudState>)>>, ready: crossbeam_channel::Sender<u32>) {
    unsafe {
        let mut msg = MSG::default();
        let _ = PeekMessageW(&mut msg, None, 0, 0, PM_NOREMOVE);

        let hinst: HINSTANCE = GetModuleHandleW(None).unwrap_or_default().into();
        let class_name = w!("AmberPlayHudWindow");
        let wc = WNDCLASSW {
            lpfnWndProc: Some(hud_wndproc),
            hInstance: hinst,
            lpszClassName: class_name,
            ..Default::default()
        };
        let _ = RegisterClassW(&wc);

        let ex_style = WS_EX_TOPMOST
            | WS_EX_LAYERED
            | WS_EX_TRANSPARENT
            | WS_EX_TOOLWINDOW
            | WS_EX_NOACTIVATE;
        let hwnd = CreateWindowExW(
            ex_style,
            class_name,
            w!("AmberPlay HUD"),
            WS_POPUP,
            0,
            0,
            1,
            1,
            None,
            None,
            Some(hinst),
            None,
        )
        .unwrap_or_default();

        let _ = ready.send(GetCurrentThreadId());

        let record_src = render_record_icon(128);
        let replay_src = render_replay_icon(128);
        let mic_on_src = render_mic_icon(64, false);
        let mic_off_src = render_mic_icon(64, true);
        let cam_on_src = render_cam_icon(64, false);
        let cam_off_src = render_cam_icon(64, true);

        while GetMessageW(&mut msg, None, 0, 0).0 > 0 {
            if msg.message == WM_QUIT {
                break;
            }
            if msg.message == WM_APP && !hwnd.0.is_null() {
                let s = {
                    let mut guard = state.lock();
                    if guard.1.as_ref() == Some(&guard.0) {
                        continue;
                    }
                    let next = guard.0.clone();
                    guard.1 = Some(next.clone());
                    next
                };
                let aff = if s.hide_from_capture { WDA_EXCLUDEFROMCAPTURE } else { WDA_NONE };
                let _ = SetWindowDisplayAffinity(hwnd, aff);

                let any_badge = s.show_record || s.show_replay || s.show_mic || s.show_camera;
                if !s.enabled || !any_badge {
                    let _ = ShowWindow(hwnd, SW_HIDE);
                    continue;
                }

                let bmp = render_hud_bitmap(
                    &s,
                    &record_src,
                    &replay_src,
                    &mic_on_src,
                    &mic_off_src,
                    &cam_on_src,
                    &cam_off_src,
                );
                let (w, h) = (bmp.width() as i32, bmp.height() as i32);
                let (ml, mt, mw, mh) = primary_monitor_rect();
                let px = ml + ((mw - w).max(0) as f32 * s.x_norm).round() as i32;
                let py = mt + ((mh - h).max(0) as f32 * s.y_norm).round() as i32;
                push_layered_bitmap(hwnd, px, py, &bmp);
                let _ = ShowWindow(hwnd, SW_SHOWNOACTIVATE);
                continue;
            }
            let _ = TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }

        if !hwnd.0.is_null() {
            let _ = DestroyWindow(hwnd);
        }
    }
}

fn push_layered_bitmap(hwnd: HWND, x: i32, y: i32, img: &RgbaImage) {
    let w = img.width() as i32;
    let h = img.height() as i32;
    if w <= 0 || h <= 0 {
        return;
    }
    unsafe {
        let hdc = CreateCompatibleDC(None);
        if hdc.0.is_null() {
            return;
        }
        let bmi = BITMAPINFO {
            bmiHeader: BITMAPINFOHEADER {
                biSize: std::mem::size_of::<BITMAPINFOHEADER>() as u32,
                biWidth: w,
                biHeight: -h, // top-down
                biPlanes: 1,
                biBitCount: 32,
                biCompression: BI_RGB.0,
                ..Default::default()
            },
            ..Default::default()
        };
        let mut bits: *mut std::ffi::c_void = std::ptr::null_mut();
        let Ok(hbm) = CreateDIBSection(Some(hdc), &bmi, DIB_RGB_COLORS, &mut bits, None, 0) else {
            let _ = DeleteDC(hdc);
            return;
        };
        if !bits.is_null() {
            let dst = std::slice::from_raw_parts_mut(bits as *mut u8, (w * h * 4) as usize);
            let src = img.as_raw();
            for i in (0..src.len()).step_by(4) {
                let a = src[i + 3] as u32;
                dst[i] = ((src[i + 2] as u32 * a + 127) / 255) as u8;     // B
                dst[i + 1] = ((src[i + 1] as u32 * a + 127) / 255) as u8; // G
                dst[i + 2] = ((src[i] as u32 * a + 127) / 255) as u8;     // R
                dst[i + 3] = a as u8;                                      // A
            }
        }
        let old = SelectObject(hdc, hbm.into());
        let pt_dst = POINT { x, y };
        let pt_src = POINT { x: 0, y: 0 };
        let size = SIZE { cx: w, cy: h };
        let blend = BLENDFUNCTION {
            BlendOp: AC_SRC_OVER as u8,
            BlendFlags: 0,
            SourceConstantAlpha: 255,
            AlphaFormat: AC_SRC_ALPHA as u8,
        };
        let _ = UpdateLayeredWindow(
            hwnd,
            None,
            Some(&pt_dst),
            Some(&size),
            Some(hdc),
            Some(&pt_src),
            COLORREF(0),
            Some(&blend),
            ULW_ALPHA,
        );
        SelectObject(hdc, old);
        let _ = DeleteObject(hbm.into());
        let _ = DeleteDC(hdc);
    }
}

fn tint_icon(src: &RgbaImage, icon_sz: u32, tint: [u8; 3]) -> RgbaImage {
    let mut scaled = resize(src, icon_sz, icon_sz, FilterType::CatmullRom);
    for p in scaled.pixels_mut() {
        p.0[0] = ((p.0[0] as u16 * tint[0] as u16) / 255) as u8;
        p.0[1] = ((p.0[1] as u16 * tint[1] as u16) / 255) as u8;
        p.0[2] = ((p.0[2] as u16 * tint[2] as u16) / 255) as u8;
    }
    scaled
}

fn render_hud_bitmap(
    s: &HudState,
    record_src: &RgbaImage,
    replay_src: &RgbaImage,
    mic_on_src: &RgbaImage,
    mic_off_src: &RgbaImage,
    cam_on_src: &RgbaImage,
    cam_off_src: &RgbaImage,
) -> RgbaImage {
    let icon_sz = s.size_px.clamp(12, 96);
    let pad = (icon_sz as f32 * 0.38).round().max(4.0) as u32;
    let badge_sz = icon_sz + pad * 2;
    let gap = (icon_sz as f32 * 0.25).round().max(3.0) as u32;
    let radius = (badge_sz as f32 * 0.20).round().max(3.0);

    let white = [255, 255, 255];
    let accent = s.accent_rgb;
    let amber = [255, 193, 7];
    let grey = [138, 144, 152];

    let mut badges: Vec<RgbaImage> = Vec::new();
    if s.show_record {
        let color = if s.recording && s.recording_paused {
            amber
        } else if s.recording {
            accent
        } else {
            white
        };
        badges.push(tint_icon(record_src, icon_sz, color));
    }
    if s.show_replay {
        let color = if s.replay_running { accent } else { white };
        badges.push(tint_icon(replay_src, icon_sz, color));
    }
    if s.show_mic {
        let (src, color) = if s.mic_muted {
            (mic_off_src, grey)
        } else {
            (mic_on_src, white)
        };
        badges.push(tint_icon(src, icon_sz, color));
    }
    if s.show_camera {
        let (src, color) = if s.camera_on {
            (cam_on_src, white)
        } else {
            (cam_off_src, grey)
        };
        badges.push(tint_icon(src, icon_sz, color));
    }

    let n = badges.len().max(1) as u32;
    let (cw, ch) = if s.horizontal {
        (n * badge_sz + (n - 1) * gap, badge_sz)
    } else {
        (badge_sz, n * badge_sz + (n - 1) * gap)
    };

    let mut canvas = RgbaImage::new(cw, ch);
    for (i, icon) in badges.iter().enumerate() {
        let bx = if s.horizontal { i as u32 * (badge_sz + gap) } else { 0 };
        let by = if s.horizontal { 0 } else { i as u32 * (badge_sz + gap) };
        draw_rounded_rect(&mut canvas, bx, by, badge_sz, badge_sz, radius, [5, 6, 8, 232]);
        blit_over(&mut canvas, icon, bx + pad, by + pad);
    }
    canvas
}

fn draw_rounded_rect(dst: &mut RgbaImage, x0: u32, y0: u32, w: u32, h: u32, r: f32, col: [u8; 4]) {
    let fw = w as f32;
    let fh = h as f32;
    let r = r.min(fw * 0.5).min(fh * 0.5);
    for dy in 0..h {
        for dx in 0..w {
            let px = dx as f32 + 0.5;
            let py = dy as f32 + 0.5;
            let cx = if px < r { r } else if px > fw - r { fw - r } else { px };
            let cy = if py < r { r } else if py > fh - r { fh - r } else { py };
            let dist = ((px - cx).powi(2) + (py - cy).powi(2)).sqrt() - r;
            let cov = (0.5 - dist).clamp(0.0, 1.0);
            if cov > 0.0 {
                let a = (col[3] as f32 * cov).round() as u8;
                dst.put_pixel(x0 + dx, y0 + dy, Rgba([col[0], col[1], col[2], a]));
            }
        }
    }
}

fn blit_over(dst: &mut RgbaImage, src: &RgbaImage, ox: u32, oy: u32) {
    for sy in 0..src.height() {
        for sx in 0..src.width() {
            let s = src.get_pixel(sx, sy).0;
            let sa = s[3] as f32 / 255.0;
            if sa <= 0.0 {
                continue;
            }
            let d = dst.get_pixel(ox + sx, oy + sy).0;
            let da = d[3] as f32 / 255.0;
            let out_a = sa + da * (1.0 - sa);
            if out_a <= 0.0 {
                continue;
            }
            let mix = |sc: u8, dc: u8| -> u8 {
                (((sc as f32 * sa + dc as f32 * da * (1.0 - sa)) / out_a).round()).clamp(0.0, 255.0) as u8
            };
            dst.put_pixel(
                ox + sx,
                oy + sy,
                Rgba([mix(s[0], d[0]), mix(s[1], d[1]), mix(s[2], d[2]), (out_a * 255.0).round() as u8]),
            );
        }
    }
}

fn point_in_tri(px: f32, py: f32, a: (f32, f32), b: (f32, f32), c: (f32, f32)) -> bool {
    let sign = |p1: (f32, f32), p2: (f32, f32), p3: (f32, f32)| {
        (p1.0 - p3.0) * (p2.1 - p3.1) - (p2.0 - p3.0) * (p1.1 - p3.1)
    };
    let d1 = sign((px, py), a, b);
    let d2 = sign((px, py), b, c);
    let d3 = sign((px, py), c, a);
    let has_neg = d1 < 0.0 || d2 < 0.0 || d3 < 0.0;
    let has_pos = d1 > 0.0 || d2 > 0.0 || d3 > 0.0;
    !(has_neg && has_pos)
}

/// Exact 1:1 rasterization of `assets/menu/record.svg` (`viewBox="0 0 98 93"`),
/// centred inside a square pure-white alpha mask.
fn render_record_icon(sz: u32) -> RgbaImage {
    let mut img = RgbaImage::new(sz, sz);
    let ss = 4u32;
    let side = 100.0f32;
    let ox = (side - 98.0) * 0.5;
    let oy = (side - 93.0) * 0.5;
    let f = (sz * ss) as f32;
    for y in 0..sz {
        for x in 0..sz {
            let mut hit = 0u32;
            for sy in 0..ss {
                for sx in 0..ss {
                    let u = ((x * ss + sx) as f32 + 0.5) / f * side - ox;
                    let v = ((y * ss + sy) as f32 + 0.5) / f * side - oy;
                    let dx = u - 46.5;
                    let dy = v - 46.5;
                    let dist = (dx * dx + dy * dy).sqrt();
                    let mut ang = dy.atan2(dx).to_degrees();
                    if ang < 0.0 {
                        ang += 360.0;
                    }
                    // Arc clockwise from 112.0 deg to 360.0 deg (0 deg), r=41.5, width=10
                    let arc = (dist - 41.5).abs() <= 5.0 && ang >= 112.0;
                    let arrow = point_in_tri(u, v, (76.0, 45.5), (98.0, 45.5), (76.0, 64.5));
                    let tail = ((u - 30.95).powi(2) + (v - 84.98).powi(2)).sqrt() <= 7.5;
                    let dot = dist <= 16.5;
                    if arc || arrow || tail || dot {
                        hit += 1;
                    }
                }
            }
            if hit > 0 {
                let a = ((hit as f32 / (ss * ss) as f32) * 255.0).round() as u8;
                img.put_pixel(x, y, Rgba([255, 255, 255, a]));
            }
        }
    }
    img
}

/// Exact 1:1 rasterization of `assets/menu/replay.svg` (`viewBox="0 0 89 109"`),
/// centred inside a square pure-white alpha mask.
fn render_replay_icon(sz: u32) -> RgbaImage {
    let mut img = RgbaImage::new(sz, sz);
    let ss = 4u32;
    let side = 110.0f32;
    let ox = (side - 89.0) * 0.5;
    let oy = (side - 109.0) * 0.5;
    let f = (sz * ss) as f32;
    for y in 0..sz {
        for x in 0..sz {
            let mut hit = 0u32;
            for sy in 0..ss {
                for sx in 0..ss {
                    let u = ((x * ss + sx) as f32 + 0.5) / f * side - ox;
                    let v = ((y * ss + sy) as f32 + 0.5) / f * side - oy;
                    let dx = u - 44.5;
                    let dy = v - 54.5;
                    let dist = (dx * dx + dy * dy).sqrt();
                    let mut ang = dy.atan2(dx).to_degrees();
                    if ang < 0.0 {
                        ang += 360.0;
                    }
                    // Left arc: 100.0..=262.0 deg; Right arc: 280.0..=360.0 or 0.0..=82.0 deg
                    let on_ring = (dist - 39.5).abs() <= 5.0;
                    let left_arc = on_ring && (100.0..=262.0).contains(&ang);
                    let right_arc = on_ring && (ang >= 280.0 || ang <= 82.0);
                    let top_arrow = point_in_tri(u, v, (36.85, 0.04), (55.84, 13.02), (41.16, 30.73));
                    let bot_arrow = point_in_tri(u, v, (52.15, 108.96), (33.16, 95.98), (47.84, 78.27));
                    let dot = dist <= 16.5;
                    if left_arc || right_arc || top_arrow || bot_arrow || dot {
                        hit += 1;
                    }
                }
            }
            if hit > 0 {
                let a = ((hit as f32 / (ss * ss) as f32) * 255.0).round() as u8;
                img.put_pixel(x, y, Rgba([255, 255, 255, a]));
            }
        }
    }
    img
}

/// Renders a crisp 64x64 anti-aliased microphone icon (`slash = true` for muted).
fn render_mic_icon(sz: u32, slash: bool) -> RgbaImage {
    let mut img = RgbaImage::new(sz, sz);
    let ss = 4u32; // 4x supersampling for razor-sharp edges
    let f = (sz * ss) as f32;
    for y in 0..sz {
        for x in 0..sz {
            let mut hit = 0u32;
            for sy in 0..ss {
                for sx in 0..ss {
                    let u = (x * ss + sx) as f32 / f;
                    let v = (y * ss + sy) as f32 / f;
                    let capsule = sd_capsule(u, v, 0.5, 0.22, 0.5, 0.48, 0.145) <= 0.0;
                    let cradle_d = ((u - 0.5).powi(2) + (v - 0.48).powi(2)).sqrt();
                    let cradle = v >= 0.46 && (cradle_d - 0.245).abs() <= 0.036;
                    let arm_l = (u - 0.255).abs() <= 0.036 && v >= 0.42 && v <= 0.48;
                    let arm_r = (u - 0.745).abs() <= 0.036 && v >= 0.42 && v <= 0.48;
                    let stem = (u - 0.5).abs() <= 0.042 && v >= 0.72 && v <= 0.87;
                    let base = (v - 0.87).abs() <= 0.042 && (u - 0.5).abs() <= 0.19;
                    let mut on = capsule || cradle || arm_l || arm_r || stem || base;
                    if slash {
                        let d_slash = sd_capsule(u, v, 0.14, 0.86, 0.86, 0.14, 0.038);
                        if d_slash <= 0.04 {
                            on = d_slash <= 0.0;
                        }
                    }
                    if on {
                        hit += 1;
                    }
                }
            }
            if hit > 0 {
                let a = ((hit as f32 / (ss * ss) as f32) * 255.0).round() as u8;
                img.put_pixel(x, y, Rgba([255, 255, 255, a]));
            }
        }
    }
    img
}

/// Renders a crisp 64x64 anti-aliased camera icon (`slash = true` when off).
fn render_cam_icon(sz: u32, slash: bool) -> RgbaImage {
    let mut img = RgbaImage::new(sz, sz);
    let ss = 4u32;
    let f = (sz * ss) as f32;
    for y in 0..sz {
        for x in 0..sz {
            let mut hit = 0u32;
            for sy in 0..ss {
                for sx in 0..ss {
                    let u = (x * ss + sx) as f32 / f;
                    let v = (y * ss + sy) as f32 / f;
                    let body = sd_round_box(u, v, 0.10, 0.25, 0.68, 0.75, 0.07) <= 0.0;
                    let lens = u >= 0.70 && u <= 0.92 && (v - 0.5).abs() <= (u - 0.66) * 0.92;
                    let mut on = body || lens;
                    if slash {
                        let d_slash = sd_capsule(u, v, 0.14, 0.84, 0.86, 0.16, 0.038);
                        if d_slash <= 0.04 {
                            on = d_slash <= 0.0;
                        }
                    }
                    if on {
                        hit += 1;
                    }
                }
            }
            if hit > 0 {
                let a = ((hit as f32 / (ss * ss) as f32) * 255.0).round() as u8;
                img.put_pixel(x, y, Rgba([255, 255, 255, a]));
            }
        }
    }
    img
}

fn sd_capsule(px: f32, py: f32, ax: f32, ay: f32, bx: f32, by: f32, r: f32) -> f32 {
    let pax = px - ax;
    let pay = py - ay;
    let bax = bx - ax;
    let bay = by - ay;
    let h = ((pax * bax + pay * bay) / (bax * bax + bay * bay)).clamp(0.0, 1.0);
    ((pax - bax * h).powi(2) + (pay - bay * h).powi(2)).sqrt() - r
}

fn sd_round_box(px: f32, py: f32, x0: f32, y0: f32, x1: f32, y1: f32, r: f32) -> f32 {
    let cx = (x0 + x1) * 0.5;
    let cy = (y0 + y1) * 0.5;
    let hx = (x1 - x0) * 0.5 - r;
    let hy = (y1 - y0) * 0.5 - r;
    let dx = (px - cx).abs() - hx;
    let dy = (py - cy).abs() - hy;
    dx.max(0.0).hypot(dy.max(0.0)) + dx.max(dy).min(0.0) - r
}
