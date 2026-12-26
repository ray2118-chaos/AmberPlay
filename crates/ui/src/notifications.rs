//! Top-right sliding notification window (`300x64 DIP`, `4 px` accent strip).
//!
//! Runs on a dedicated thread using a persistent reusable DIB surface animated smoothly at ~125 Hz
//! while visible, blocking on `GetMessageW` at 0% CPU when idle. Click-through, topmost, never
//! activates, and respects `WDA_EXCLUDEFROMCAPTURE`.

use std::collections::VecDeque;
use std::sync::atomic::{AtomicBool, AtomicU32, Ordering};
use std::time::{Duration, Instant};

use crossbeam_channel::{Receiver, Sender};
use parking_lot::Mutex;
use windows::Win32::Foundation::{COLORREF, HWND, LPARAM, LRESULT, POINT, RECT, SIZE, WPARAM};
use windows::Win32::Graphics::Gdi::{
    AC_SRC_ALPHA, AC_SRC_OVER, ANTIALIASED_QUALITY, BI_RGB, BITMAPINFO, BITMAPINFOHEADER,
    BLENDFUNCTION, CLIP_DEFAULT_PRECIS, CreateCompatibleDC, CreateDIBSection, CreateFontW,
    DEFAULT_CHARSET, DIB_RGB_COLORS, DT_CALCRECT, DT_END_ELLIPSIS, DT_NOPREFIX, DT_SINGLELINE,
    DT_VCENTER, DT_WORDBREAK, DeleteDC, DeleteObject, DrawTextW, FF_DONTCARE, FW_NORMAL, GetDC,
    GetMonitorInfoW, HBITMAP, HDC, HFONT, HGDIOBJ, HMONITOR, MONITOR_DEFAULTTOPRIMARY, MONITORINFO,
    MonitorFromPoint, OUT_TT_PRECIS, ReleaseDC, SelectObject, SetBkMode, SetTextColor, TRANSPARENT,
};
use windows::Win32::System::LibraryLoader::GetModuleHandleW;
use windows::Win32::System::Threading::GetCurrentThreadId;
use windows::Win32::UI::HiDpi::{
    DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2, GetDpiForMonitor, MDT_EFFECTIVE_DPI,
    SetThreadDpiAwarenessContext,
};
use windows::Win32::UI::WindowsAndMessaging::{
    CreateWindowExW, DefWindowProcW, DispatchMessageW, GetMessageW, HWND_TOPMOST, MSG,
    PM_NOREMOVE, PM_REMOVE, PeekMessageW, PostThreadMessageW, RegisterClassW, SW_HIDE,
    SW_SHOWNOACTIVATE, SWP_NOACTIVATE, SWP_NOMOVE, SWP_NOSIZE, SetWindowDisplayAffinity,
    SetWindowPos, ShowWindow, TranslateMessage, ULW_ALPHA, UpdateLayeredWindow,
    WDA_EXCLUDEFROMCAPTURE, WDA_NONE, WM_APP, WM_QUIT, WNDCLASSW, WS_EX_LAYERED, WS_EX_NOACTIVATE,
    WS_EX_TOOLWINDOW, WS_EX_TOPMOST, WS_EX_TRANSPARENT, WS_POPUP,
};
use windows::core::w;

// Sleeker, thinner notification card dimensions (in DIPs).
const W: f32 = 300.0;
const H: f32 = 64.0;
const TOP: f32 = 100.0;
const ACCENT_W: f32 = 4.0;
const ICON: f32 = 36.0;
const ICON_CX: f32 = 40.0;
const TEXT_X: f32 = 74.0;
const FONT_PX: f32 = 14.0;
const MAX_W: f32 = 460.0;
const PANEL_ALPHA: f32 = 0.85;
const DIM: [u8; 3] = [0x8C, 0x8C, 0x8C];
const ERR_RED: [u8; 3] = [0xE5, 0x48, 0x4D];
const TEXT_COL: [u8; 3] = [0xEC, 0xEC, 0xEC];

// Balanced smooth animation timings (seconds).
const SLIDE_IN: f32 = 0.22;
const COLLAPSE: f32 = 0.18;
const FADE: f32 = 0.16;
const EXPAND: f32 = 0.18;
const SLIDE_OUT: f32 = 0.20;
const FRAME_INTERVAL: Duration = Duration::from_millis(8); // ~125 Hz while animating

static HOLD_MS: AtomicU32 = AtomicU32::new(4000);
static HIDE_FROM_CAPTURE: AtomicBool = AtomicBool::new(false);
static ACCENT_RGB: Mutex<[u8; 3]> = Mutex::new([229, 57, 53]);

pub fn set_capture_hidden(hidden: bool) {
    HIDE_FROM_CAPTURE.store(hidden, Ordering::Relaxed);
}

pub fn set_speed(speed: &str) {
    let ms = match speed {
        "slow" => 6000,
        "fast" => 2000,
        _ => 4000,
    };
    HOLD_MS.store(ms, Ordering::Relaxed);
}

pub fn set_accent(rgb: [u8; 3]) {
    *ACCENT_RGB.lock() = rgb;
}

fn hold_seconds() -> f32 {
    HOLD_MS.load(Ordering::Relaxed) as f32 / 1000.0
}

#[derive(Clone, Debug)]
pub enum Notice {
    RecordingStarted,
    RecordingPaused,
    RecordingResumed,
    RecordingSaved,
    ReplayOn,
    ReplayOff,
    ReplaySaved(String),
    ScreenshotSaved,
    CaptureSwitched(String),
    MicMuted,
    MicUnmuted,
    CameraOn,
    CameraOff,
    Info(String),
    Error(String),
}

#[derive(Clone, Copy, Debug)]
enum Glyph {
    Record,
    Replay,
    Screenshot,
    Mic { muted: bool },
    Camera { on: bool },
    Error,
}

impl Notice {
    fn text(&self) -> String {
        match self {
            Notice::RecordingStarted => "Recording started".into(),
            Notice::RecordingPaused => "Recording paused".into(),
            Notice::RecordingResumed => "Recording resumed".into(),
            Notice::RecordingSaved => "Recording saved to Gallery".into(),
            Notice::ReplayOn => "Instant Replay is now on".into(),
            Notice::ReplayOff => "Instant Replay is now off".into(),
            Notice::ReplaySaved(len) => format!("Saved {len} replay to Gallery"),
            Notice::ScreenshotSaved => "Screenshot saved to Gallery".into(),
            Notice::CaptureSwitched(to) => format!("Capture switched to {to}"),
            Notice::MicMuted => "Microphone muted".into(),
            Notice::MicUnmuted => "Microphone unmuted".into(),
            Notice::CameraOn => "Camera turned on".into(),
            Notice::CameraOff => "Camera turned off".into(),
            Notice::Info(s) | Notice::Error(s) => s.clone(),
        }
    }

    fn glyph(&self) -> Glyph {
        match self {
            Notice::RecordingStarted
            | Notice::RecordingPaused
            | Notice::RecordingResumed
            | Notice::RecordingSaved => Glyph::Record,
            Notice::ReplayOn | Notice::ReplayOff | Notice::ReplaySaved(_) | Notice::CaptureSwitched(_) => Glyph::Replay,
            Notice::ScreenshotSaved => Glyph::Screenshot,
            Notice::MicMuted => Glyph::Mic { muted: true },
            Notice::MicUnmuted => Glyph::Mic { muted: false },
            Notice::CameraOn => Glyph::Camera { on: true },
            Notice::CameraOff => Glyph::Camera { on: false },
            Notice::Info(_) => Glyph::Record,
            Notice::Error(_) => Glyph::Error,
        }
    }

    fn is_dim(&self) -> bool {
        matches!(
            self,
            Notice::ReplayOff | Notice::RecordingPaused | Notice::MicMuted | Notice::CameraOff
        )
    }

    fn is_error(&self) -> bool {
        matches!(self, Notice::Error(_))
    }
}

#[derive(Clone)]
pub struct Notifier {
    tx: Sender<(Notice, isize)>,
    thread: u32,
}

impl Notifier {
    pub fn spawn() -> Self {
        let (tx, rx) = crossbeam_channel::unbounded();
        let (id_tx, id_rx) = crossbeam_channel::bounded(1);
        std::thread::Builder::new()
            .name("amberplay-notify".into())
            .spawn(move || {
                let mut msg = MSG::default();
                unsafe {
                    let _ = PeekMessageW(&mut msg, None, 0, 0, PM_NOREMOVE);
                    let _ = id_tx.send(GetCurrentThreadId());
                }
                let _ = run(rx);
            })
            .expect("spawn notifier thread");
        Self { tx, thread: id_rx.recv().unwrap_or(0) }
    }

    pub fn show(&self, notice: Notice, monitor: isize) {
        let _ = self.tx.send((notice, monitor));
        unsafe {
            let _ = PostThreadMessageW(self.thread, WM_APP, WPARAM(0), LPARAM(0));
        }
    }
}

#[derive(Clone, Copy, PartialEq)]
struct Look {
    bar_off: f32,
    bar_w: f32,
    panel: bool,
    content: f32,
}

const SHOWN: Look = Look { bar_off: 0.0, bar_w: ACCENT_W, panel: true, content: 1.0 };

fn ease_out(t: f32) -> f32 {
    1.0 - (1.0 - t).powi(3)
}

fn ease_in_out(t: f32) -> f32 {
    if t < 0.5 { 4.0 * t * t * t } else { 1.0 - (-2.0 * t + 2.0).powi(3) / 2.0 }
}

fn look_in(t: f32, w: f32) -> Option<Look> {
    if t < SLIDE_IN {
        Some(Look { bar_off: 1.0 - ease_out(t / SLIDE_IN), bar_w: w, panel: false, content: 0.0 })
    } else if t < SLIDE_IN + COLLAPSE {
        let k = ease_in_out((t - SLIDE_IN) / COLLAPSE);
        Some(Look { bar_off: 0.0, bar_w: w + (ACCENT_W - w) * k, panel: true, content: 0.0 })
    } else if t < SLIDE_IN + COLLAPSE + FADE {
        Some(Look { bar_off: 0.0, bar_w: ACCENT_W, panel: true, content: (t - SLIDE_IN - COLLAPSE) / FADE })
    } else {
        None
    }
}

fn look_out(t: f32, w: f32) -> Option<Look> {
    if t < EXPAND {
        Some(Look { bar_off: 0.0, bar_w: ACCENT_W + (w - ACCENT_W) * ease_in_out(t / EXPAND), panel: true, content: 0.0 })
    } else if t < EXPAND + SLIDE_OUT {
        let k = (t - EXPAND) / SLIDE_OUT;
        Some(Look { bar_off: k * k * k, bar_w: w, panel: false, content: 0.0 })
    } else {
        None
    }
}

struct Card {
    w: usize,
    h: usize,
    scale: f32,
    w_dip: f32,
    accent: [u8; 3],
    content: Vec<[f32; 4]>,
}

impl Card {
    fn new(notice: &Notice, scale: f32) -> Self {
        let accent = *ACCENT_RGB.lock();
        let text = notice.text();
        let long = notice.is_error();
        let (w_dip, h_dip) = if long {
            let (tw, th) = measure(&text, scale, (MAX_W - TEXT_X - 18.0) * scale);
            ((TEXT_X + tw / scale + 18.0).clamp(W, MAX_W), (th / scale + 28.0).max(H))
        } else {
            (W, H)
        };
        let (w, h) = ((w_dip * scale).round() as usize, (h_dip * scale).round() as usize);
        let mut content = vec![[0.0f32; 4]; w * h];
        let cy = h_dip / 2.0;
        let glyph_col = if notice.is_error() {
            ERR_RED
        } else if notice.is_dim() {
            DIM
        } else {
            accent
        };
        draw_glyph(&mut content, w, h, scale, cy, glyph_col, notice.glyph());
        draw_text(&mut content, w, h, scale, &text, long);
        Self { w, h, scale, w_dip, accent: if notice.is_error() { ERR_RED } else { accent }, content }
    }

    fn compose_into(&self, look: Look, out: &mut [u8]) {
        let bar_x0 = look.bar_off * self.w as f32;
        let bar_x1 = bar_x0 + look.bar_w * self.scale;
        let a_col = self.accent.map(|v| v as f32 / 255.0);
        for y in 0..self.h {
            let row_off = y * self.w;
            for x in 0..self.w {
                let i = row_off + x;
                let mut px = if look.panel { [0.0, 0.0, 0.0, PANEL_ALPHA] } else { [0.0; 4] };
                if look.content > 0.0 {
                    let s = self.content[i];
                    let sa = s[3] * look.content;
                    if sa > 0.0 {
                        let inv = 1.0 - sa;
                        px = [
                            s[0] * look.content + px[0] * inv,
                            s[1] * look.content + px[1] * inv,
                            s[2] * look.content + px[2] * inv,
                            sa + px[3] * inv,
                        ];
                    }
                }
                let fx = x as f32;
                let cov = ((fx + 1.0).min(bar_x1) - fx.max(bar_x0)).clamp(0.0, 1.0);
                if cov > 0.0 {
                    let inv = 1.0 - cov;
                    px = [
                        a_col[2] * cov + px[0] * inv,
                        a_col[1] * cov + px[1] * inv,
                        a_col[0] * cov + px[2] * inv,
                        cov + px[3] * inv,
                    ];
                }
                let o = i * 4;
                out[o] = (px[0] * 255.0 + 0.5).clamp(0.0, 255.0) as u8;
                out[o + 1] = (px[1] * 255.0 + 0.5).clamp(0.0, 255.0) as u8;
                out[o + 2] = (px[2] * 255.0 + 0.5).clamp(0.0, 255.0) as u8;
                out[o + 3] = (px[3] * 255.0 + 0.5).clamp(0.0, 255.0) as u8;
            }
        }
    }
}

/// Persistent DIB surface reused across all animation frames (zero GDI/heap churn).
struct Surface {
    screen: HDC,
    dc: HDC,
    bmp: HBITMAP,
    old: HGDIOBJ,
    bits: *mut u8,
    w: i32,
    h: i32,
}

impl Surface {
    fn new(w: i32, h: i32) -> Option<Self> {
        unsafe {
            let screen = GetDC(None);
            let dc = CreateCompatibleDC(Some(screen));
            let bmi = BITMAPINFO {
                bmiHeader: BITMAPINFOHEADER {
                    biSize: size_of::<BITMAPINFOHEADER>() as u32,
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
            let Ok(bmp) = CreateDIBSection(Some(dc), &bmi, DIB_RGB_COLORS, &mut bits, None, 0) else {
                let _ = DeleteDC(dc);
                ReleaseDC(None, screen);
                return None;
            };
            let old = SelectObject(dc, bmp.into());
            Some(Self { screen, dc, bmp, old, bits: bits as *mut u8, w, h })
        }
    }

    fn present(&mut self, hwnd: HWND, pos: POINT, card: &Card, look: Look) {
        let len = (self.w * self.h * 4) as usize;
        unsafe {
            let slice = std::slice::from_raw_parts_mut(self.bits, len);
            card.compose_into(look, slice);
            let blend = BLENDFUNCTION {
                BlendOp: AC_SRC_OVER as u8,
                BlendFlags: 0,
                SourceConstantAlpha: 255,
                AlphaFormat: AC_SRC_ALPHA as u8,
            };
            let _ = UpdateLayeredWindow(
                hwnd,
                Some(self.screen),
                Some(&pos),
                Some(&SIZE { cx: self.w, cy: self.h }),
                Some(self.dc),
                Some(&POINT::default()),
                COLORREF(0),
                Some(&blend),
                ULW_ALPHA,
            );
        }
    }
}

impl Drop for Surface {
    fn drop(&mut self) {
        unsafe {
            SelectObject(self.dc, self.old);
            let _ = DeleteObject(self.bmp.into());
            let _ = DeleteDC(self.dc);
            ReleaseDC(None, self.screen);
        }
    }
}

enum Stage {
    Idle,
    In(Instant),
    Hold { since: Instant, content_since: Instant },
    Out(Instant),
}

struct Shown {
    card: Card,
    pos: POINT,
    surface: Option<Surface>,
}

unsafe extern "system" fn wndproc(h: HWND, m: u32, w: WPARAM, l: LPARAM) -> LRESULT {
    unsafe { DefWindowProcW(h, m, w, l) }
}

fn run(rx: Receiver<(Notice, isize)>) -> windows::core::Result<()> {
    unsafe {
        let _ = SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
        let instance = GetModuleHandleW(None)?;
        let class = WNDCLASSW {
            lpfnWndProc: Some(wndproc),
            hInstance: instance.into(),
            lpszClassName: w!("AmberPlayNotify"),
            ..Default::default()
        };
        RegisterClassW(&class);
        let hwnd = CreateWindowExW(
            WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOPMOST | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW,
            w!("AmberPlayNotify"),
            w!(""),
            WS_POPUP,
            0,
            0,
            1,
            1,
            None,
            None,
            Some(instance.into()),
            None,
        )?;
        let mut stage = Stage::Idle;
        let mut shown: Option<Shown> = None;
        let mut last_look: Option<Look> = None;
        let mut queue: VecDeque<(Notice, isize)> = VecDeque::new();
        let mut visible = false;
        let mut msg = MSG::default();

        loop {
            // Block at 0% CPU when completely idle; poll smoothly at ~125 Hz while animating.
            if matches!(stage, Stage::Idle) && queue.is_empty() {
                let r = GetMessageW(&mut msg, None, 0, 0).0;
                if r <= 0 {
                    break;
                }
                if msg.message == WM_APP && msg.hwnd.0.is_null() {
                    queue.extend(rx.try_iter());
                    let aff = if HIDE_FROM_CAPTURE.load(Ordering::Relaxed) {
                        WDA_EXCLUDEFROMCAPTURE
                    } else {
                        WDA_NONE
                    };
                    let _ = SetWindowDisplayAffinity(hwnd, aff);
                } else {
                    let _ = TranslateMessage(&msg);
                    DispatchMessageW(&msg);
                }
            } else {
                while PeekMessageW(&mut msg, None, 0, 0, PM_REMOVE).as_bool() {
                    if msg.message == WM_QUIT {
                        return Ok(());
                    }
                    if msg.message == WM_APP && msg.hwnd.0.is_null() {
                        queue.extend(rx.try_iter());
                        let aff = if HIDE_FROM_CAPTURE.load(Ordering::Relaxed) {
                            WDA_EXCLUDEFROMCAPTURE
                        } else {
                            WDA_NONE
                        };
                        let _ = SetWindowDisplayAffinity(hwnd, aff);
                    } else {
                        let _ = TranslateMessage(&msg);
                        DispatchMessageW(&msg);
                    }
                }
            }

            let now = Instant::now();
            if let Some((n, mon)) = queue.front().cloned() {
                match &stage {
                    Stage::Idle => {
                        queue.pop_front();
                        shown = Some(prepare(n, mon));
                        last_look = None;
                        stage = Stage::In(now);
                    }
                    Stage::In(_) | Stage::Hold { .. } | Stage::Out(_) => {
                        let leaving = matches!(stage, Stage::Out(_));
                        let next = prepare(n, mon);
                        let same = shown.as_ref().is_some_and(|s| {
                            s.card.w == next.card.w
                                && s.card.h == next.card.h
                                && s.pos.x == next.pos.x
                                && s.pos.y == next.pos.y
                        });
                        if same {
                            queue.pop_front();
                            let prev_surface = shown.take().and_then(|s| s.surface);
                            let mut next = next;
                            next.surface = prev_surface;
                            shown = Some(next);
                            last_look = None;
                            let text_up = matches!(&stage, Stage::Hold { content_since, .. } if content_since.elapsed().as_secs_f32() >= FADE);
                            let content_since = if text_up { now - Duration::from_secs(1) } else { now };
                            stage = Stage::Hold { since: now, content_since };
                        } else if !leaving {
                            stage = Stage::Out(now);
                        }
                    }
                }
            }

            let look: Option<Look> = match &stage {
                Stage::Idle => None,
                Stage::In(t0) => match shown.as_ref().and_then(|s| look_in(t0.elapsed().as_secs_f32(), s.card.w_dip)) {
                    Some(l) => Some(l),
                    None => {
                        stage = Stage::Hold { since: now, content_since: now - Duration::from_secs(1) };
                        Some(SHOWN)
                    }
                },
                Stage::Hold { since, content_since } => {
                    if since.elapsed().as_secs_f32() >= hold_seconds() {
                        stage = Stage::Out(now);
                        shown.as_ref().and_then(|s| look_out(0.0, s.card.w_dip))
                    } else {
                        Some(Look {
                            content: (content_since.elapsed().as_secs_f32() / FADE).min(1.0),
                            ..SHOWN
                        })
                    }
                }
                Stage::Out(t0) => match shown.as_ref().and_then(|s| look_out(t0.elapsed().as_secs_f32(), s.card.w_dip)) {
                    Some(l) => Some(l),
                    None => {
                        stage = Stage::Idle;
                        None
                    }
                },
            };

            match (look, shown.as_mut()) {
                (Some(l), Some(s)) => {
                    if !visible {
                        let _ = ShowWindow(hwnd, SW_SHOWNOACTIVATE);
                        let _ = SetWindowPos(hwnd, Some(HWND_TOPMOST), 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
                        visible = true;
                    }
                    // Skip redundant redraws during static Hold once fully faded in.
                    if last_look != Some(l) {
                        if let Some(ref mut surf) = s.surface {
                            surf.present(hwnd, s.pos, &s.card, l);
                        }
                        last_look = Some(l);
                    }
                    let sleep_ms = if matches!(stage, Stage::Hold { .. }) && last_look == Some(SHOWN) {
                        Duration::from_millis(25)
                    } else {
                        FRAME_INTERVAL
                    };
                    std::thread::sleep(sleep_ms);
                }
                _ => {
                    if visible {
                        let _ = ShowWindow(hwnd, SW_HIDE);
                        visible = false;
                    }
                    shown = None;
                    last_look = None;
                }
            }
        }
    }
    Ok(())
}

fn prepare(notice: Notice, monitor: isize) -> Shown {
    unsafe {
        let mon = if monitor == 0 {
            MonitorFromPoint(POINT::default(), MONITOR_DEFAULTTOPRIMARY)
        } else {
            HMONITOR(monitor as _)
        };
        let mut info = MONITORINFO { cbSize: size_of::<MONITORINFO>() as u32, ..Default::default() };
        let _ = GetMonitorInfoW(mon, &mut info);
        let (mut dx, mut dy) = (96u32, 96u32);
        let _ = GetDpiForMonitor(mon, MDT_EFFECTIVE_DPI, &mut dx, &mut dy);
        let scale = dx as f32 / 96.0;
        let card = Card::new(&notice, scale);
        let surface = Surface::new(card.w as i32, card.h as i32);
        let r = info.rcMonitor;
        let pos = POINT { x: r.right - card.w as i32, y: r.top + (TOP * scale).round() as i32 };
        Shown { card, pos, surface }
    }
}

fn over(dst: &mut [f32; 4], rgb: [u8; 3], a: f32) {
    let s = [rgb[2], rgb[1], rgb[0]].map(|v| v as f32 / 255.0 * a);
    for k in 0..3 {
        dst[k] = s[k] + dst[k] * (1.0 - a);
    }
    dst[3] = a + dst[3] * (1.0 - a);
}

fn point_in_tri(px: f32, py: f32, a: (f32, f32), b: (f32, f32), c: (f32, f32)) -> bool {
    let s = |p1: (f32, f32), p2: (f32, f32), p3: (f32, f32)| {
        (p1.0 - p3.0) * (p2.1 - p3.1) - (p2.0 - p3.0) * (p1.1 - p3.1)
    };
    let d1 = s((px, py), a, b);
    let d2 = s((px, py), b, c);
    let d3 = s((px, py), c, a);
    !((d1 < 0.0 || d2 < 0.0 || d3 < 0.0) && (d1 > 0.0 || d2 > 0.0 || d3 > 0.0))
}

fn sd_cap(px: f32, py: f32, ax: f32, ay: f32, bx: f32, by: f32, r: f32) -> f32 {
    let (pax, pay, bax, bay) = (px - ax, py - ay, bx - ax, by - ay);
    let h = ((pax * bax + pay * bay) / (bax * bax + bay * bay)).clamp(0.0, 1.0);
    ((pax - bax * h).powi(2) + (pay - bay * h).powi(2)).sqrt() - r
}

fn draw_glyph(buf: &mut [[f32; 4]], w: usize, h: usize, scale: f32, cy: f32, rgb: [u8; 3], glyph: Glyph) {
    let inside = |x: f32, y: f32| -> bool {
        // Normalize to 0..1 inside a 32x32 logical box centered on (0,0).
        let u = (x + 16.0) / 32.0;
        let v = (y + 16.0) / 32.0;
        let r = (x * x + y * y).sqrt();
        match glyph {
            Glyph::Error => {
                let ring = (r - 11.5).abs() < 1.3;
                let bar = x.abs() < 1.4 && (-6.2..=2.0).contains(&y);
                let dot = x * x + (y - 5.0).powi(2) < 1.6f32.powi(2);
                ring || bar || dot
            }
            Glyph::Record => {
                // Matches `menu/record.svg` (98x93).
                let rx = u * 100.0 - 1.0;
                let ry = v * 100.0 - 3.5;
                let dx = rx - 46.5;
                let dy = ry - 46.5;
                let dist = (dx * dx + dy * dy).sqrt();
                let mut ang = dy.atan2(dx).to_degrees();
                if ang < 0.0 {
                    ang += 360.0;
                }
                let arc = (dist - 41.5).abs() <= 5.0 && ang >= 112.0;
                let arrow = point_in_tri(rx, ry, (76.0, 45.5), (98.0, 45.5), (76.0, 64.5));
                let tail = ((rx - 30.95).powi(2) + (ry - 84.98).powi(2)).sqrt() <= 7.5;
                let dot = dist <= 16.5;
                arc || arrow || tail || dot
            }
            Glyph::Replay => {
                // Matches `menu/replay.svg` (89x109).
                let rx = u * 110.0 - 10.5;
                let ry = v * 110.0 - 0.5;
                let dx = rx - 44.5;
                let dy = ry - 54.5;
                let dist = (dx * dx + dy * dy).sqrt();
                let mut ang = dy.atan2(dx).to_degrees();
                if ang < 0.0 {
                    ang += 360.0;
                }
                let on_ring = (dist - 39.5).abs() <= 5.0;
                let left_arc = on_ring && (100.0..=262.0).contains(&ang);
                let right_arc = on_ring && (ang >= 280.0 || ang <= 82.0);
                let top_arr = point_in_tri(rx, ry, (36.85, 0.04), (55.84, 13.02), (41.16, 30.73));
                let bot_arr = point_in_tri(rx, ry, (52.15, 108.96), (33.16, 95.98), (47.84, 78.27));
                let dot = dist <= 16.5;
                left_arc || right_arc || top_arr || bot_arr || dot
            }
            Glyph::Screenshot => {
                // Matches `menu/screenshot_tile.svg` (4 circular viewfinder arcs + solid dot).
                let dx = u - 0.5;
                let dy = v - 0.5;
                let dist = (dx * dx + dy * dy).sqrt();
                let mut ang = dy.atan2(dx).to_degrees();
                if ang < 0.0 {
                    ang += 360.0;
                }
                let q = ang % 90.0;
                let on_arc = (dist - 0.39).abs() <= 0.055 && (17.0..=73.0).contains(&q);
                let dot = dist <= 0.16;
                on_arc || dot
            }
            Glyph::Mic { muted } => {
                let capsule = sd_cap(u, v, 0.5, 0.22, 0.5, 0.48, 0.14) <= 0.0;
                let cd = ((u - 0.5).powi(2) + (v - 0.48).powi(2)).sqrt();
                let cradle = v >= 0.46 && (cd - 0.24).abs() <= 0.036;
                let stem = (u - 0.5).abs() <= 0.04 && (0.72..=0.87).contains(&v);
                let base = (v - 0.87).abs() <= 0.04 && (u - 0.5).abs() <= 0.18;
                let mut on = capsule || cradle || stem || base;
                if muted {
                    let ds = sd_cap(u, v, 0.16, 0.84, 0.84, 0.16, 0.038);
                    if ds <= 0.04 {
                        on = ds <= 0.0;
                    }
                }
                on
            }
            Glyph::Camera { on: cam_on } => {
                let body = (0.12..=0.68).contains(&u) && (0.28..=0.72).contains(&v);
                let lens = (0.70..=0.90).contains(&u) && (v - 0.5).abs() <= (u - 0.66) * 0.90;
                let mut on = body || lens;
                if !cam_on {
                    let ds = sd_cap(u, v, 0.15, 0.83, 0.85, 0.17, 0.038);
                    if ds <= 0.04 {
                        on = ds <= 0.0;
                    }
                }
                on
            }
        }
    };
    let (cx_px, cy_px) = (ICON_CX * scale, cy * scale);
    let half = ICON / 2.0 * scale;
    let (x0, x1) = ((cx_px - half).floor().max(0.0) as usize, ((cx_px + half).ceil() as usize).min(w));
    let (y0, y1) = ((cy_px - half).floor().max(0.0) as usize, ((cy_px + half).ceil() as usize).min(h));
    for y in y0..y1 {
        for x in x0..x1 {
            let mut hits = 0;
            for sy in 0..4 {
                for sx in 0..4 {
                    let gx = (x as f32 + (sx as f32 + 0.5) / 4.0 - cx_px) / scale;
                    let gy = (y as f32 + (sy as f32 + 0.5) / 4.0 - cy_px) / scale;
                    hits += inside(gx, gy) as u32;
                }
            }
            if hits > 0 {
                over(&mut buf[y * w + x], rgb, hits as f32 / 16.0);
            }
        }
    }
}

fn font(scale: f32) -> HFONT {
    unsafe {
        CreateFontW(
            -(FONT_PX * scale).round() as i32,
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
        )
    }
}

fn with_dib<R>(w: usize, h: usize, scale: f32, f: impl FnOnce(HDC, &mut [u8]) -> R) -> R {
    unsafe {
        let dc = CreateCompatibleDC(None);
        let bmi = BITMAPINFO {
            bmiHeader: BITMAPINFOHEADER {
                biSize: size_of::<BITMAPINFOHEADER>() as u32,
                biWidth: w.max(1) as i32,
                biHeight: -(h.max(1) as i32),
                biPlanes: 1,
                biBitCount: 32,
                biCompression: BI_RGB.0,
                ..Default::default()
            },
            ..Default::default()
        };
        let mut bits = std::ptr::null_mut();
        let bmp = CreateDIBSection(Some(dc), &bmi, DIB_RGB_COLORS, &mut bits, None, 0).expect("CreateDIBSection");
        let old = SelectObject(dc, bmp.into());
        let f_ = font(scale);
        let old_font = SelectObject(dc, f_.into());
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, COLORREF(0x00FF_FFFF));
        let px = std::slice::from_raw_parts_mut(bits as *mut u8, w.max(1) * h.max(1) * 4);
        let r = f(dc, px);
        SelectObject(dc, old_font);
        SelectObject(dc, old);
        let _ = DeleteObject(f_.into());
        let _ = DeleteObject(bmp.into());
        let _ = DeleteDC(dc);
        r
    }
}

fn measure(text: &str, scale: f32, max_w: f32) -> (f32, f32) {
    let mut wide: Vec<u16> = text.encode_utf16().collect();
    with_dib(1, 1, scale, |dc, _| {
        let mut r = RECT { left: 0, top: 0, right: max_w as i32, bottom: 0 };
        unsafe { DrawTextW(dc, &mut wide, &mut r, DT_CALCRECT | DT_WORDBREAK | DT_NOPREFIX) };
        ((r.right - r.left) as f32, (r.bottom - r.top) as f32)
    })
}

fn draw_text(buf: &mut [[f32; 4]], w: usize, h: usize, scale: f32, text: &str, wrap: bool) {
    let mut wide: Vec<u16> = text.encode_utf16().collect();
    with_dib(w, h, scale, |dc, px| {
        let left = (TEXT_X * scale) as i32;
        let right = w as i32 - (14.0 * scale) as i32;
        unsafe {
            if wrap {
                let (_, th) = measure(text, scale, (right - left) as f32);
                let top = ((h as f32 - th) / 2.0).round() as i32;
                let mut r = RECT { left, top, right, bottom: top + th as i32 };
                DrawTextW(dc, &mut wide, &mut r, DT_WORDBREAK | DT_NOPREFIX);
            } else {
                let mut r = RECT { left, top: 0, right, bottom: h as i32 };
                DrawTextW(dc, &mut wide, &mut r, DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);
            }
        }
        for (i, d) in buf.iter_mut().enumerate() {
            let cov = px[i * 4..i * 4 + 3].iter().copied().max().unwrap_or(0) as f32 / 255.0;
            if cov > 0.0 {
                over(d, TEXT_COL, cov);
            }
        }
    });
}
