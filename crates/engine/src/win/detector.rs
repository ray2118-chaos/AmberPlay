//! Event-driven foreground game detector and hysteresis state machine for
//! gapless DXGI (Desktop) <-> WGC (Game / dGPU) auto-switching.
//!
//! Uses `SetWinEventHook(EVENT_SYSTEM_FOREGROUND)` on a sleeping message-loop
//! thread so idle detection costs 0% CPU.

use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::Arc;
use std::thread::JoinHandle;
use std::time::{Duration, Instant};

use amberplay_core::config::{AutoSwitchConfig, CaptureMode};
use amberplay_core::ActiveCaptureMethod;
use parking_lot::RwLock;
use windows::Win32::Foundation::{CloseHandle, HWND, LPARAM, RECT};
use windows::Win32::Graphics::Gdi::{
    EnumDisplayMonitors, GetMonitorInfoW, MonitorFromWindow, HDC, HMONITOR,
    MONITOR_DEFAULTTONEAREST, MONITORINFO, MONITORINFOEXW,
};
use windows::Win32::System::Power::{GetSystemPowerStatus, SYSTEM_POWER_STATUS};
use windows::Win32::System::Threading::{
    GetCurrentThreadId, OpenProcess, QueryFullProcessImageNameW, PROCESS_NAME_WIN32,
    PROCESS_QUERY_LIMITED_INFORMATION,
};
use windows::Win32::UI::Accessibility::{SetWinEventHook, UnhookWinEvent, HWINEVENTHOOK};
use windows::Win32::UI::WindowsAndMessaging::{
    EnumWindows, GetClassNameW, GetForegroundWindow, GetMessageW, GetWindowRect,
    GetWindowTextW, GetWindowThreadProcessId, IsWindowVisible, PostThreadMessageW,
    EVENT_SYSTEM_FOREGROUND, MSG, PM_NOREMOVE, PeekMessageW, WINEVENT_OUTOFCONTEXT,
    WINEVENT_SKIPOWNPROCESS, WM_QUIT,
};
use windows::core::{BOOL, PWSTR};

/// Apps that should NOT trigger WGC Game Mode even when fullscreen.
const NON_GAME_EXES: &[&str] = &[
    "explorer.exe",
    "brave.exe",
    "chrome.exe",
    "msedge.exe",
    "firefox.exe",
    "opera.exe",
    "vivaldi.exe",
    "vlc.exe",
    "mpv.exe",
    "mpc-hc64.exe",
    "mpc-be64.exe",
    "potplayermini64.exe",
    "applicationframehost.exe",
    "photos.exe",
    "powerpnt.exe",
    "winword.exe",
    "excel.exe",
    "acrord32.exe",
    "acrobat.exe",
    "code.exe",
    "devenv.exe",
    "windowsterminal.exe",
    "powershell.exe",
    "pwsh.exe",
    "cmd.exe",
    "discord.exe",
    "slack.exe",
    "spotify.exe",
    "notepad.exe",
    "notepad++.exe",
    "amberplay.exe",
    "amberplay-cli.exe",
];

#[derive(Clone, Debug)]
pub struct MonitorInfo {
    pub handle: isize,
    pub name: String,
    pub rect: (i32, i32, i32, i32),
    pub primary: bool,
}

#[derive(Clone, Debug)]
pub struct WindowEntry {
    pub hwnd: isize,
    pub title: String,
    pub exe: String,
}

pub fn monitors() -> Vec<MonitorInfo> {
    unsafe extern "system" fn cb(m: HMONITOR, _: HDC, _: *mut RECT, data: LPARAM) -> BOOL {
        let list = &mut *(data.0 as *mut Vec<MonitorInfo>);
        let mut info = MONITORINFOEXW::default();
        info.monitorInfo.cbSize = std::mem::size_of::<MONITORINFOEXW>() as u32;
        if GetMonitorInfoW(m, &mut info as *mut _ as *mut MONITORINFO).as_bool() {
            let r = info.monitorInfo.rcMonitor;
            let n = info.szDevice.iter().position(|c| *c == 0).unwrap_or(info.szDevice.len());
            list.push(MonitorInfo {
                handle: m.0 as isize,
                name: String::from_utf16_lossy(&info.szDevice[..n]),
                rect: (r.left, r.top, r.right - r.left, r.bottom - r.top),
                primary: info.monitorInfo.dwFlags & 1 != 0,
            });
        }
        true.into()
    }
    let mut list = Vec::new();
    unsafe {
        let _ = EnumDisplayMonitors(None, None, Some(cb), LPARAM(&mut list as *mut _ as isize));
    }
    list
}

pub fn visible_windows() -> Vec<WindowEntry> {
    unsafe extern "system" fn cb(h: HWND, data: LPARAM) -> BOOL {
        let list = &mut *(data.0 as *mut Vec<WindowEntry>);
        if IsWindowVisible(h).as_bool() {
            let mut buf = [0u16; 512];
            let n = GetWindowTextW(h, &mut buf);
            if n > 0 {
                let mut pid = 0u32;
                GetWindowThreadProcessId(h, Some(&mut pid));
                let exe = process_exe_name(pid).unwrap_or_default();
                list.push(WindowEntry {
                    hwnd: h.0 as isize,
                    title: String::from_utf16_lossy(&buf[..n as usize]),
                    exe,
                });
            }
        }
        true.into()
    }
    let mut list = Vec::new();
    unsafe {
        let _ = EnumWindows(Some(cb), LPARAM(&mut list as *mut _ as isize));
    }
    list
}

pub fn process_exe_name(pid: u32) -> Option<String> {
    if pid == 0 {
        return None;
    }
    unsafe {
        let h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, false, pid).ok()?;
        let mut buf = [0u16; 1024];
        let mut len = buf.len() as u32;
        let ok = QueryFullProcessImageNameW(h, PROCESS_NAME_WIN32, PWSTR(buf.as_mut_ptr()), &mut len).is_ok();
        let _ = CloseHandle(h);
        if !ok {
            return None;
        }
        let path = String::from_utf16_lossy(&buf[..len as usize]);
        std::path::Path::new(&path)
            .file_name()
            .map(|n| n.to_string_lossy().into_owned())
    }
}

pub fn window_class(hwnd: HWND) -> String {
    let mut buf = [0u16; 128];
    let n = unsafe { GetClassNameW(hwnd, &mut buf) };
    String::from_utf16_lossy(&buf[..n.max(0) as usize])
}

pub fn window_title(hwnd: HWND) -> String {
    let mut buf = [0u16; 512];
    let n = unsafe { GetWindowTextW(hwnd, &mut buf) };
    String::from_utf16_lossy(&buf[..n.max(0) as usize])
}

pub fn ac_power_connected() -> bool {
    let mut s = SYSTEM_POWER_STATUS::default();
    unsafe { GetSystemPowerStatus(&mut s).is_err() || s.ACLineStatus != 0 }
}

/// Marks the process Per-Monitor DPI Aware v2 so monitor dimensions and screenshots use physical pixels.
pub fn enable_dpi_awareness() {
    use windows::Win32::UI::HiDpi::{SetProcessDpiAwarenessContext, DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2};
    unsafe {
        let _ = SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    }
}

/// Snapshot of the current foreground window for classification.
#[derive(Clone, Debug, Default)]
pub struct ForegroundSnapshot {
    pub hwnd: isize,
    pub exe: String,
    pub title: String,
    pub covers_monitor: bool,
    pub is_shell: bool,
}

pub fn inspect_foreground() -> ForegroundSnapshot {
    unsafe {
        let h = GetForegroundWindow();
        if h.0.is_null() {
            return ForegroundSnapshot::default();
        }
        let mut pid = 0u32;
        GetWindowThreadProcessId(h, Some(&mut pid));
        if pid == std::process::id() {
            return ForegroundSnapshot::default();
        }
        let class = window_class(h);
        let is_shell = matches!(class.as_str(), "Progman" | "WorkerW" | "Shell_TrayWnd" | "Shell_SecondaryTrayWnd");
        let exe = process_exe_name(pid).unwrap_or_default();
        let title = window_title(h);
        let mut r = RECT::default();
        let covers_monitor = if GetWindowRect(h, &mut r).is_ok() {
            let mon = MonitorFromWindow(h, MONITOR_DEFAULTTONEAREST);
            let mut mi = MONITORINFO {
                cbSize: std::mem::size_of::<MONITORINFO>() as u32,
                ..Default::default()
            };
            if GetMonitorInfoW(mon, &mut mi).as_bool() {
                let m = mi.rcMonitor;
                r.left <= m.left && r.top <= m.top && r.right >= m.right && r.bottom >= m.bottom
            } else {
                false
            }
        } else {
            false
        };
        ForegroundSnapshot {
            hwnd: h.0 as isize,
            exe,
            title,
            covers_monitor,
            is_shell,
        }
    }
}

/// Pure classification: should this foreground window run in WGC Game Mode?
pub fn classify_window(snap: &ForegroundSnapshot, cfg: &AutoSwitchConfig) -> (ActiveCaptureMethod, String) {
    let exe_low = snap.exe.to_ascii_lowercase();
    if !exe_low.is_empty() {
        if cfg.always_wgc_apps.iter().any(|a| a.eq_ignore_ascii_case(&exe_low)) {
            return (ActiveCaptureMethod::Wgc, format!("{exe_low} (always-WGC override)"));
        }
        if cfg.always_dxgi_apps.iter().any(|a| a.eq_ignore_ascii_case(&exe_low)) {
            return (ActiveCaptureMethod::Dxgi, format!("{exe_low} (always-DXGI override)"));
        }
    }
    if snap.is_shell || exe_low.is_empty() {
        return (ActiveCaptureMethod::Dxgi, "desktop".into());
    }
    if snap.covers_monitor && !NON_GAME_EXES.contains(&exe_low.as_str()) {
        return (ActiveCaptureMethod::Wgc, format!("fullscreen game: {}", snap.exe));
    }
    (ActiveCaptureMethod::Dxgi, format!("non-game/windowed: {}", snap.exe))
}

/// Hysteresis state machine preventing Alt+Tab thrashing between DXGI and WGC.
#[derive(Clone, Debug)]
pub struct SwitchStateMachine {
    current: ActiveCaptureMethod,
    pending: Option<(ActiveCaptureMethod, String, Instant)>,
}

impl SwitchStateMachine {
    pub fn new(initial: ActiveCaptureMethod) -> Self {
        Self { current: initial, pending: None }
    }

    pub fn current(&self) -> ActiveCaptureMethod {
        self.current
    }

    /// Force an immediate switch (e.g., `DXGI_ERROR_ACCESS_LOST` -> `WGC` with 0 ms delay).
    pub fn force_switch(&mut self, target: ActiveCaptureMethod) {
        self.current = target;
        self.pending = None;
    }

    /// Evaluate desired mode at `now`. Returns `Some((new_method, reason))` once debounce elapses.
    pub fn evaluate(
        &mut self,
        mode: CaptureMode,
        snap: &ForegroundSnapshot,
        cfg: &AutoSwitchConfig,
        now: Instant,
    ) -> Option<(ActiveCaptureMethod, String)> {
        let (desired, reason) = match mode {
            CaptureMode::ForceWgc | CaptureMode::SpecificWindow => {
                (ActiveCaptureMethod::Wgc, "manual WGC mode".into())
            }
            CaptureMode::ForceDxgi => (ActiveCaptureMethod::Dxgi, "manual DXGI mode".into()),
            CaptureMode::Auto if !cfg.enabled => (ActiveCaptureMethod::Dxgi, "auto-switch disabled".into()),
            CaptureMode::Auto => classify_window(snap, cfg),
        };
        if desired == self.current {
            self.pending = None;
            return None;
        }
        // Manual mode switches happen instantly.
        let delay = if mode != CaptureMode::Auto || !cfg.enabled {
            Duration::ZERO
        } else if desired == ActiveCaptureMethod::Wgc {
            Duration::from_millis(cfg.to_wgc_delay_ms)
        } else {
            Duration::from_millis(cfg.to_dxgi_delay_ms)
        };
        match &self.pending {
            Some((p, _, since)) if *p == desired => {
                if now.saturating_duration_since(*since) >= delay {
                    self.current = desired;
                    self.pending = None;
                    return Some((desired, reason));
                }
            }
            _ => {
                if delay.is_zero() {
                    self.current = desired;
                    self.pending = None;
                    return Some((desired, reason));
                }
                self.pending = Some((desired, reason, now));
            }
        }
        None
    }
}

/// Global foreground event watcher backed by `SetWinEventHook`.
pub struct ForegroundWatcher {
    stop: Arc<AtomicBool>,
    thread_id: u32,
    thread: Option<JoinHandle<()>>,
    latest: Arc<RwLock<ForegroundSnapshot>>,
}

static HOOK_LATEST: std::sync::OnceLock<Arc<RwLock<ForegroundSnapshot>>> = std::sync::OnceLock::new();
static HOOK_DIRTY: std::sync::OnceLock<Arc<AtomicBool>> = std::sync::OnceLock::new();

unsafe extern "system" fn on_win_event(
    _hook: HWINEVENTHOOK,
    _event: u32,
    _hwnd: HWND,
    _id_obj: i32,
    _id_child: i32,
    _thread: u32,
    _time: u32,
) {
    if let Some(latest) = HOOK_LATEST.get() {
        *latest.write() = inspect_foreground();
    }
    if let Some(dirty) = HOOK_DIRTY.get() {
        dirty.store(true, Ordering::Release);
    }
}

impl ForegroundWatcher {
    pub fn spawn() -> (Self, Arc<AtomicBool>) {
        let initial = inspect_foreground();
        let latest = HOOK_LATEST
            .get_or_init(|| Arc::new(RwLock::new(initial.clone())))
            .clone();
        *latest.write() = initial;
        let dirty = HOOK_DIRTY
            .get_or_init(|| Arc::new(AtomicBool::new(false)))
            .clone();
        let stop = Arc::new(AtomicBool::new(false));
        let (tx, rx) = crossbeam_channel::bounded(1);
        let thread = std::thread::Builder::new()
            .name("fg-watcher".into())
            .spawn(move || unsafe {
                let mut msg = MSG::default();
                let _ = PeekMessageW(&mut msg, None, 0, 0, PM_NOREMOVE);
                let _ = tx.send(GetCurrentThreadId());
                let hook = SetWinEventHook(
                    EVENT_SYSTEM_FOREGROUND,
                    EVENT_SYSTEM_FOREGROUND,
                    None,
                    Some(on_win_event),
                    0,
                    0,
                    WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS,
                );
                while GetMessageW(&mut msg, None, 0, 0).0 > 0 {
                    if msg.message == WM_QUIT {
                        break;
                    }
                }
                if !hook.is_invalid() {
                    let _ = UnhookWinEvent(hook);
                }
            })
            .expect("spawn fg-watcher");
        let thread_id = rx.recv().unwrap_or(0);
        (Self { stop, thread_id, thread: Some(thread), latest }, dirty)
    }

    pub fn snapshot(&self) -> ForegroundSnapshot {
        self.latest.read().clone()
    }
}

impl Drop for ForegroundWatcher {
    fn drop(&mut self) {
        self.stop.store(true, Ordering::Relaxed);
        unsafe {
            let _ = PostThreadMessageW(self.thread_id, WM_QUIT, windows::Win32::Foundation::WPARAM(0), LPARAM(0));
        }
        if let Some(t) = self.thread.take() {
            let _ = t.join();
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn snap(exe: &str, covers: bool) -> ForegroundSnapshot {
        ForegroundSnapshot { hwnd: 1, exe: exe.into(), title: exe.into(), covers_monitor: covers, is_shell: false }
    }

    #[test]
    fn classifies_games_vs_desktop_and_overrides() {
        let mut cfg = AutoSwitchConfig::default();
        assert_eq!(classify_window(&snap("chrome.exe", true), &cfg).0, ActiveCaptureMethod::Dxgi);
        assert_eq!(classify_window(&snap("game.exe", true), &cfg).0, ActiveCaptureMethod::Wgc);
        assert_eq!(classify_window(&snap("game.exe", false), &cfg).0, ActiveCaptureMethod::Dxgi);
        cfg.always_wgc_apps.push("mygame.exe".into());
        assert_eq!(classify_window(&snap("mygame.exe", false), &cfg).0, ActiveCaptureMethod::Wgc);
        cfg.always_dxgi_apps.push("fullscreenapp.exe".into());
        assert_eq!(classify_window(&snap("fullscreenapp.exe", true), &cfg).0, ActiveCaptureMethod::Dxgi);
    }

    #[test]
    fn hysteresis_prevents_alt_tab_thrashing() {
        let cfg = AutoSwitchConfig { to_wgc_delay_ms: 1500, to_dxgi_delay_ms: 4000, ..Default::default() };
        let mut sm = SwitchStateMachine::new(ActiveCaptureMethod::Dxgi);
        let t0 = Instant::now();
        // Starts game: not switched yet at 0 ms or 1000 ms, switches at 1500 ms.
        assert!(sm.evaluate(CaptureMode::Auto, &snap("game.exe", true), &cfg, t0).is_none());
        assert!(sm.evaluate(CaptureMode::Auto, &snap("game.exe", true), &cfg, t0 + Duration::from_millis(1000)).is_none());
        assert_eq!(
            sm.evaluate(CaptureMode::Auto, &snap("game.exe", true), &cfg, t0 + Duration::from_millis(1600)).unwrap().0,
            ActiveCaptureMethod::Wgc
        );
        // Brief Alt+Tab to Discord (2 s) does NOT drop back to DXGI.
        let t1 = t0 + Duration::from_secs(5);
        assert!(sm.evaluate(CaptureMode::Auto, &snap("discord.exe", false), &cfg, t1).is_none());
        assert!(sm.evaluate(CaptureMode::Auto, &snap("discord.exe", false), &cfg, t1 + Duration::from_secs(2)).is_none());
        // Returning to game cancels pending switch.
        assert!(sm.evaluate(CaptureMode::Auto, &snap("game.exe", true), &cfg, t1 + Duration::from_secs(3)).is_none());
        // Leaving game for > 4 s switches back to DXGI.
        let t2 = t1 + Duration::from_secs(4);
        assert!(sm.evaluate(CaptureMode::Auto, &snap("explorer.exe", false), &cfg, t2).is_none());
        assert_eq!(
            sm.evaluate(CaptureMode::Auto, &snap("explorer.exe", false), &cfg, t2 + Duration::from_millis(4100)).unwrap().0,
            ActiveCaptureMethod::Dxgi
        );
    }
}
