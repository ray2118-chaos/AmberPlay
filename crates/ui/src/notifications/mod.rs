//! Top-right sliding notification window (`300x64 DIP`, `4 px` theme accent strip).
//!
//! Runs on a dedicated thread using a persistent reusable DIB surface animated smoothly at ~125 Hz
//! while sliding and waiting interruptibly via `MsgWaitForMultipleObjects` during static `Hold`
//! so new notifications (especially errors) appear instantaneously with 0% idle CPU.

mod paint;

use std::collections::VecDeque;
use std::sync::atomic::{AtomicBool, AtomicU32, Ordering};
use std::time::{Duration, Instant};

use crossbeam_channel::{Receiver, Sender};
use parking_lot::Mutex;
use windows::Win32::Foundation::{COLORREF, HWND, LPARAM, LRESULT, POINT, SIZE, WPARAM};
use windows::Win32::Graphics::Gdi::{
    AC_SRC_ALPHA, AC_SRC_OVER, BI_RGB, BITMAPINFO, BITMAPINFOHEADER, BLENDFUNCTION,
    CreateCompatibleDC, CreateDIBSection, DIB_RGB_COLORS, DeleteDC, DeleteObject, GetDC,
    GetMonitorInfoW, HBITMAP, HDC, HGDIOBJ, HMONITOR, MONITOR_DEFAULTTOPRIMARY, MONITORINFO,
    MonitorFromPoint, ReleaseDC, SelectObject,
};
use windows::Win32::System::LibraryLoader::GetModuleHandleW;
use windows::Win32::System::Threading::GetCurrentThreadId;
use windows::Win32::UI::HiDpi::{
    DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2, GetDpiForMonitor, MDT_EFFECTIVE_DPI,
    SetThreadDpiAwarenessContext,
};
use windows::Win32::UI::WindowsAndMessaging::{
    CreateWindowExW, DefWindowProcW, DispatchMessageW, GetMessageW, HWND_TOPMOST, MSG,
    MsgWaitForMultipleObjects, PM_NOREMOVE, PM_REMOVE, PeekMessageW, PostThreadMessageW,
    QS_ALLINPUT, RegisterClassW, SW_HIDE, SW_SHOWNOACTIVATE, SWP_NOACTIVATE, SWP_NOMOVE,
    SWP_NOSIZE, SetWindowDisplayAffinity, SetWindowPos, ShowWindow, TranslateMessage, ULW_ALPHA,
    UpdateLayeredWindow, WDA_EXCLUDEFROMCAPTURE, WDA_NONE, WM_APP, WM_QUIT, WNDCLASSW,
    WS_EX_LAYERED, WS_EX_NOACTIVATE, WS_EX_TOOLWINDOW, WS_EX_TOPMOST, WS_EX_TRANSPARENT, WS_POPUP,
};
use windows::core::w;

use paint::{Card, FADE, Glyph, Look, SHOWN, look_in, look_out};

const TOP_DIP: f32 = 100.0;
const FRAME_INTERVAL: Duration = Duration::from_millis(8);

static HOLD_MS: AtomicU32 = AtomicU32::new(4000);
static HIDE_FROM_CAPTURE: AtomicBool = AtomicBool::new(false);
static ACCENT_RGB: Mutex<[u8; 3]> = Mutex::new([229, 57, 53]);

/// Excludes or includes the notification window in screen recordings.
pub fn set_capture_hidden(hidden: bool) {
    HIDE_FROM_CAPTURE.store(hidden, Ordering::Relaxed);
}

/// Sets how long each notification stays visible (`"fast"` 2s, `"normal"` 4s, `"slow"` 6s).
pub fn set_speed(speed: &str) {
    let ms = match speed {
        "slow" => 6000,
        "fast" => 2000,
        _ => 4000,
    };
    HOLD_MS.store(ms, Ordering::Relaxed);
}

/// Updates the active theme accent RGB used for both normal and error notifications.
pub fn set_accent(rgb: [u8; 3]) {
    *ACCENT_RGB.lock() = rgb;
}

fn hold_seconds() -> f32 {
    HOLD_MS.load(Ordering::Relaxed) as f32 / 1000.0
}

/// Event types rendered by the notification popup window.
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
            Notice::ReplayOn
            | Notice::ReplayOff
            | Notice::ReplaySaved(_)
            | Notice::CaptureSwitched(_) => Glyph::Replay,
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

/// Cloneable handle used to enqueue toast notifications from any thread.
#[derive(Clone)]
pub struct Notifier {
    tx: Sender<(Notice, isize)>,
    thread: u32,
}

impl Notifier {
    /// Spawns the background notification thread and returns its handle.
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

    /// Queues a notification on `monitor` (`0` = primary monitor) and wakes the thread immediately.
    pub fn show(&self, notice: Notice, monitor: isize) {
        let _ = self.tx.send((notice, monitor));
        unsafe {
            let _ = PostThreadMessageW(self.thread, WM_APP, WPARAM(0), LPARAM(0));
        }
    }
}

/// Persistent DIB surface reused across all animation frames of a card (zero GDI churn).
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

fn drain_messages(
    hwnd: HWND,
    rx: &Receiver<(Notice, isize)>,
    queue: &mut VecDeque<(Notice, isize)>,
) -> bool {
    let mut msg = MSG::default();
    unsafe {
        while PeekMessageW(&mut msg, None, 0, 0, PM_REMOVE).as_bool() {
            if msg.message == WM_QUIT {
                return false;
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
    true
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
            } else if !drain_messages(hwnd, &rx, &mut queue) {
                return Ok(());
            }

            let now = Instant::now();
            if let Some((n, mon)) = queue.pop_front() {
                let is_err = n.is_error();
                let next = prepare(n, mon);
                match &stage {
                    Stage::Idle => {
                        shown = Some(next);
                        last_look = None;
                        stage = Stage::In(now);
                    }
                    Stage::In(_) | Stage::Hold { .. } | Stage::Out(_) => {
                        let same = shown.as_ref().is_some_and(|s| {
                            s.card.w == next.card.w
                                && s.card.h == next.card.h
                                && s.pos.x == next.pos.x
                                && s.pos.y == next.pos.y
                        });
                        if same {
                            let prev_surface = shown.take().and_then(|s| s.surface);
                            let mut next = next;
                            next.surface = prev_surface;
                            shown = Some(next);
                            last_look = None;
                            let text_up = matches!(
                                &stage,
                                Stage::Hold { content_since, .. } if content_since.elapsed().as_secs_f32() >= FADE
                            );
                            let content_since = if text_up { now - Duration::from_secs(1) } else { now };
                            stage = Stage::Hold { since: now, content_since };
                        } else {
                            // Swap immediately so newer notices (especially errors) never wait
                            // behind an older card's hold or exit cycle.
                            shown = Some(next);
                            last_look = None;
                            stage = if is_err {
                                Stage::Hold { since: now, content_since: now }
                            } else {
                                Stage::In(now)
                            };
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
                        let _ = SetWindowPos(
                            hwnd,
                            Some(HWND_TOPMOST),
                            0,
                            0,
                            0,
                            0,
                            SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE,
                        );
                        visible = true;
                    }
                    if last_look != Some(l) {
                        if let Some(ref mut surf) = s.surface {
                            surf.present(hwnd, s.pos, &s.card, l);
                        }
                        last_look = Some(l);
                    }
                    // Interruptible wait wakes instantly when a new WM_APP notification arrives.
                    let wait_ms = if matches!(stage, Stage::Hold { .. }) && last_look == Some(SHOWN) {
                        100u32
                    } else {
                        FRAME_INTERVAL.as_millis() as u32
                    };
                    let _ = MsgWaitForMultipleObjects(None, false, wait_ms, QS_ALLINPUT);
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
        let accent = *ACCENT_RGB.lock();
        let card = Card::new(
            &notice.text(),
            notice.glyph(),
            notice.is_error(),
            notice.is_dim(),
            accent,
            scale,
        );
        let surface = Surface::new(card.w as i32, card.h as i32);
        let r = info.rcMonitor;
        let pos = POINT { x: r.right - card.w as i32, y: r.top + (TOP_DIP * scale).round() as i32 };
        Shown { card, pos, surface }
    }
}
