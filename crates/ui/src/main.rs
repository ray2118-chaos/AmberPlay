//! AmberPlay: native GPU screen recorder, instant replay, and screenshot overlay for Windows.
//!
//! Coordinates the background capture engine, global hotkey thread, tray icon, click-through
//! HUD window, sliding notification window, and lazily created GPUI overlay window.

#![cfg_attr(not(debug_assertions), windows_subsystem = "windows")]

mod app;
mod assets;
mod camera;
mod folder_picker;
mod front;
mod hotkeys;
mod hud;
mod notifications;
mod region_picker;
mod settings;
mod startup;
mod theme;
mod tray;
mod tray_menu;

use std::cell::{Cell, RefCell};
use std::rc::Rc;
use std::sync::Arc;
use std::time::Duration;

use amberplay_core::config::Config;
use amberplay_core::{APP_NAME, EngineCommand, ScreenshotMode};
use amberplay_engine::win::detector;
use amberplay_engine::win::engine::Engine;
use futures::StreamExt;
use gpui_kit::*;
use parking_lot::RwLock;
use windows::Win32::Foundation::{HWND, LPARAM, LRESULT, WPARAM};
use windows::Win32::Graphics::Gdi::{
    GetMonitorInfoW, MONITOR_DEFAULTTONEAREST, MONITORINFO, MonitorFromWindow,
};
use windows::Win32::UI::WindowsAndMessaging::{
    CallWindowProcW, GWL_EXSTYLE, GWL_STYLE, GWLP_WNDPROC, GetForegroundWindow, GetWindowLongPtrW,
    HWND_TOPMOST, MA_NOACTIVATE, SW_HIDE, SWP_ASYNCWINDOWPOS, SWP_FRAMECHANGED, SWP_NOACTIVATE,
    SWP_SHOWWINDOW, SetForegroundWindow, SetWindowDisplayAffinity, SetWindowLongPtrW, SetWindowPos,
    ShowWindowAsync, WDA_EXCLUDEFROMCAPTURE, WDA_NONE, WM_MOUSEACTIVATE, WM_NCCALCSIZE, WNDPROC,
    WS_EX_NOACTIVATE, WS_POPUP, WS_VISIBLE,
};

pub enum UiMsg {
    Show,
    Toggle,
    Escape,
    ToggleReplay,
    SaveReplay,
    SaveReplay1Min,
    SaveReplay10Min,
    ToggleRecording,
    TogglePause,
    Screenshot,
    ScreenshotRegion,
    CaptureRegion(ScreenshotMode),
    ToggleMic,
    PttDown,
    PttUp,
}

static UI_TX: std::sync::OnceLock<futures::channel::mpsc::UnboundedSender<UiMsg>> = std::sync::OnceLock::new();

pub fn trigger_region_screenshot(accent_rgb: [u8; 3]) {
    region_picker::pick_region_async(accent_rgb, |rect| {
        if let (Some(r), Some(tx)) = (rect, UI_TX.get()) {
            let _ = tx.unbounded_send(UiMsg::CaptureRegion(ScreenshotMode::Region {
                x: r.x,
                y: r.y,
                width: r.width,
                height: r.height,
            }));
        }
    });
}

/// Ensures only one AmberPlay process runs; signals the existing instance to show its overlay.
fn claim_single_instance() -> bool {
    use windows::Win32::Foundation::{ERROR_ALREADY_EXISTS, GetLastError};
    use windows::Win32::System::Threading::{CreateEventW, CreateMutexW, SetEvent};
    unsafe {
        let _mutex = CreateMutexW(None, false, windows::core::w!("Local\\AmberPlayRS.single-instance"));
        if GetLastError() == ERROR_ALREADY_EXISTS {
            if let Ok(ev) = CreateEventW(None, false, false, windows::core::w!("Local\\AmberPlayRS.show-ui")) {
                let _ = SetEvent(ev);
            }
            return false;
        }
    }
    true
}

fn listen_for_relaunch(tx: futures::channel::mpsc::UnboundedSender<UiMsg>) {
    use windows::Win32::System::Threading::{CreateEventW, INFINITE, WaitForSingleObject};
    std::thread::spawn(move || unsafe {
        let Ok(ev) = CreateEventW(None, false, false, windows::core::w!("Local\\AmberPlayRS.show-ui")) else {
            return;
        };
        while WaitForSingleObject(ev, INFINITE).0 == 0 {
            if tx.unbounded_send(UiMsg::Show).is_err() {
                return;
            }
        }
    });
}

/// Asks Windows to move unused pages out of the process working set when idle/hidden.
pub fn trim_working_set() {
    use windows::Win32::System::Threading::{GetCurrentProcess, SetProcessWorkingSetSize};
    unsafe {
        let _ = SetProcessWorkingSetSize(GetCurrentProcess(), usize::MAX, usize::MAX);
    }
}

pub fn window_handle(window: &Window) -> isize {
    use raw_window_handle::{HasWindowHandle, RawWindowHandle};
    match HasWindowHandle::window_handle(window).map(|h| h.as_raw()) {
        Ok(RawWindowHandle::Win32(w)) => w.hwnd.get(),
        _ => 0,
    }
}

static GPUI_WNDPROC: std::sync::atomic::AtomicIsize = std::sync::atomic::AtomicIsize::new(0);

unsafe extern "system" fn overlay_wndproc(hwnd: HWND, msg: u32, wp: WPARAM, lp: LPARAM) -> LRESULT {
    if msg == WM_MOUSEACTIVATE {
        return LRESULT(MA_NOACTIVATE as isize);
    }
    // Guarantee zero non-client border even when DWM recomputes frame bounds
    // (e.g., when toggling WDA_EXCLUDEFROMCAPTURE on Windows 10).
    if msg == WM_NCCALCSIZE && wp.0 != 0 {
        return LRESULT(0);
    }
    unsafe {
        let prev: WNDPROC = std::mem::transmute(GPUI_WNDPROC.load(std::sync::atomic::Ordering::Relaxed));
        CallWindowProcW(prev, hwnd, msg, wp, lp)
    }
}

pub fn prepare_overlay_window(hwnd: isize) {
    if hwnd == 0 {
        return;
    }
    let h = HWND(hwnd as _);
    unsafe {
        let style = GetWindowLongPtrW(h, GWL_STYLE);
        SetWindowLongPtrW(h, GWL_STYLE, (style & WS_VISIBLE.0 as isize) | WS_POPUP.0 as isize);
        SetWindowLongPtrW(h, GWL_EXSTYLE, GetWindowLongPtrW(h, GWL_EXSTYLE) | WS_EX_NOACTIVATE.0 as isize);
        let prev = SetWindowLongPtrW(h, GWLP_WNDPROC, overlay_wndproc as *const () as isize);
        GPUI_WNDPROC.store(prev, std::sync::atomic::Ordering::Relaxed);
    }
    no_animation(hwnd);
}

pub fn set_cloak(hwnd: isize, on: bool) {
    use windows::Win32::Graphics::Dwm::{DWMWA_CLOAK, DwmSetWindowAttribute};
    let v = windows::core::BOOL(on as i32);
    if hwnd != 0 {
        let _ = unsafe {
            DwmSetWindowAttribute(
                HWND(hwnd as _),
                DWMWA_CLOAK,
                &v as *const _ as _,
                std::mem::size_of_val(&v) as u32,
            )
        };
    }
}

fn no_animation(hwnd: isize) {
    use windows::Win32::Graphics::Dwm::{DWMWA_TRANSITIONS_FORCEDISABLED, DwmSetWindowAttribute};
    let off = windows::core::BOOL(1);
    let _ = unsafe {
        DwmSetWindowAttribute(
            HWND(hwnd as _),
            DWMWA_TRANSITIONS_FORCEDISABLED,
            &off as *const _ as _,
            std::mem::size_of_val(&off) as u32,
        )
    };
}

pub fn activate(hwnd: isize) {
    if hwnd != 0 {
        std::thread::spawn(move || unsafe {
            let _ = SetForegroundWindow(HWND(hwnd as _));
        });
    }
}

pub fn set_capture_hidden(hwnd: isize, hidden: bool) {
    set_capture_hidden_and_realign(hwnd, hidden, None);
}

/// Applies `WDA_EXCLUDEFROMCAPTURE` and, when visible, re-snaps the window frame to the full
/// monitor rect so Windows 10 DWM frame changes don't shift the overlay left leaving a right gap.
pub fn set_capture_hidden_and_realign(hwnd: isize, hidden: bool, rect: Option<(i32, i32, i32, i32)>) {
    let affinity = if hidden { WDA_EXCLUDEFROMCAPTURE } else { WDA_NONE };
    if hwnd != 0 {
        let _ = unsafe { SetWindowDisplayAffinity(HWND(hwnd as _), affinity) };
        if let Some((x, y, w, h)) = rect {
            std::thread::spawn(move || {
                // Allow DWM a tick to update non-client metrics after changing display affinity.
                std::thread::sleep(std::time::Duration::from_millis(16));
                cover_monitor(hwnd, x, y, w, h, false);
            });
        }
    }
}

pub fn exclusive_fullscreen() -> bool {
    use windows::Win32::UI::Shell::{QUNS_RUNNING_D3D_FULL_SCREEN, SHQueryUserNotificationState};
    unsafe { SHQueryUserNotificationState() }.is_ok_and(|s| s == QUNS_RUNNING_D3D_FULL_SCREEN)
}

pub fn foreground() -> isize {
    unsafe { GetForegroundWindow().0 as isize }
}

pub fn focused_monitor_rect() -> (i32, i32, i32, i32) {
    unsafe {
        let fg = GetForegroundWindow();
        let mon = MonitorFromWindow(fg, MONITOR_DEFAULTTONEAREST);
        let mut info = MONITORINFO {
            cbSize: std::mem::size_of::<MONITORINFO>() as u32,
            ..Default::default()
        };
        if GetMonitorInfoW(mon, &mut info).as_bool() {
            let r = info.rcMonitor;
            return (r.left, r.top, r.right - r.left, r.bottom - r.top);
        }
    }
    detector::monitors()
        .first()
        .map(|m| m.rect)
        .unwrap_or((0, 0, 1920, 1080))
}

pub fn give_focus_back(hwnd: isize) {
    use windows::Win32::UI::WindowsAndMessaging::IsWindow;
    if hwnd != 0 {
        std::thread::spawn(move || unsafe {
            if IsWindow(Some(HWND(hwnd as _))).as_bool() {
                let _ = SetForegroundWindow(HWND(hwnd as _));
            }
        });
    }
}

pub fn cover_monitor(hwnd: isize, x: i32, y: i32, w: i32, h: i32, take_focus: bool) {
    if hwnd == 0 {
        return;
    }
    std::thread::spawn(move || unsafe {
        let h_ = HWND(hwnd as _);
        // Window is strict borderless WS_POPUP with WM_NCCALCSIZE = 0, so client rect == window rect.
        let _ = SetWindowPos(
            h_,
            Some(HWND_TOPMOST),
            x,
            y,
            w,
            h,
            SWP_FRAMECHANGED | SWP_SHOWWINDOW | SWP_ASYNCWINDOWPOS | SWP_NOACTIVATE,
        );
        if take_focus {
            use windows::Win32::UI::WindowsAndMessaging::{ClipCursor, IsWindowVisible};
            for _ in 0..50 {
                if IsWindowVisible(h_).as_bool() {
                    break;
                }
                std::thread::sleep(std::time::Duration::from_millis(5));
            }
            let _ = SetForegroundWindow(h_);
            let _ = ClipCursor(None);
        }
    });
}

pub fn show_window(hwnd: isize, show: bool) {
    if hwnd != 0 && !show {
        unsafe {
            let _ = ShowWindowAsync(HWND(hwnd as _), SW_HIDE);
        }
    }
}

pub fn apply_theme(window: &mut Window, cx: &mut App) {
    use gpui_kit::component::{Theme, ThemeMode};
    Theme::change(ThemeMode::Dark, Some(window), cx);
    let t = Theme::global_mut(cx);
    t.font_family = theme::FONT.into();
    t.foreground = gpui_kit::white();
    t.caret = gpui_kit::white();
    t.background = gpui_kit::transparent_black();
    // Root paints this behind everything; the overlay must see through.
    t.tokens.background = gpui_kit::transparent_black().into();
    t.input = gpui_kit::transparent_black();
    t.muted_foreground = rgba(0xffffff80).into();
}

type OverlaySlot = Rc<RefCell<Option<(AnyWindowHandle, WeakEntity<app::Overlay>)>>>;

/// Lazily creates the transparent GPUI overlay window on first show (skipped on `--minimized`).
fn ensure_overlay_window(
    slot: &OverlaySlot,
    opening: &Rc<Cell<bool>>,
    cfg: &Arc<RwLock<Config>>,
    engine: &Rc<RefCell<Option<Engine>>>,
    hotkeys: &Arc<hotkeys::Hotkeys>,
    hud: &Arc<hud::Hud>,
    camera: &Arc<camera::Camera>,
    notifier: &notifications::Notifier,
    show_now: bool,
    cx: &mut App,
) {
    if slot.borrow().as_ref().is_some_and(|p| p.1.upgrade().is_some()) || opening.get() {
        return;
    }
    opening.set(true);
    let bounds = cx.primary_display().map(|d| d.bounds()).unwrap_or(Bounds {
        origin: point(px(0.0), px(0.0)),
        size: size(px(1920.0), px(1080.0)),
    });
    let options = WindowOptions {
        window_bounds: Some(WindowBounds::Windowed(bounds)),
        titlebar: None,
        kind: WindowKind::PopUp,
        window_background: WindowBackgroundAppearance::Transparent,
        focus: false,
        show: false,
        is_resizable: false,
        is_movable: false,
        is_minimizable: false,
        app_id: Some(APP_NAME.into()),
        ..Default::default()
    };
    let cfg_c = cfg.clone();
    let engine_c = engine.clone();
    let hk_c = hotkeys.clone();
    let hud_c = hud.clone();
    let cam_c = camera.clone();
    let notif_c = notifier.clone();
    let task = gpui_kit::open_window(options, cx, move |window, cx| {
        cx.new(|cx| app::Overlay::new(cfg_c, engine_c, hk_c, hud_c, cam_c, notif_c, show_now, window, cx))
    });
    let slot_c = slot.clone();
    let opening_c = opening.clone();
    cx.spawn(async move |_| {
        if let Ok((handle, entity)) = task.await {
            *slot_c.borrow_mut() = Some((handle, entity.downgrade()));
        }
        opening_c.set(false);
    })
    .detach();
}

/// Maps background engine events into toast notifications filtered by user preferences.
fn notice_from_event(ev: amberplay_core::EngineEvent, c: &Config) -> Option<notifications::Notice> {
    use amberplay_core::EngineEvent;
    use notifications::Notice;
    let g = &c.general;
    match ev {
        EngineEvent::RecordingStarted(_) => g.notify_recording_started.then_some(Notice::RecordingStarted),
        EngineEvent::RecordingPaused => g.notify_recording_started.then_some(Notice::RecordingPaused),
        EngineEvent::RecordingResumed => g.notify_recording_started.then_some(Notice::RecordingResumed),
        EngineEvent::RecordingSaved { .. } => g.notify_recording_saved.then_some(Notice::RecordingSaved),
        EngineEvent::ReplayStarted => g.notify_replay_toggled.then_some(Notice::ReplayOn),
        EngineEvent::ReplayStopped => g.notify_replay_toggled.then_some(Notice::ReplayOff),
        EngineEvent::ReplaySaved { duration_secs, .. } => {
            if !g.notify_replay_saved {
                return None;
            }
            let s = duration_secs.round() as u64;
            let txt = if s >= 60 { format!("{}m {}s", s / 60, s % 60) } else { format!("{s}s") };
            Some(Notice::ReplaySaved(txt))
        }
        EngineEvent::ScreenshotSaved { .. } => g.notify_screenshot_saved.then_some(Notice::ScreenshotSaved),
        EngineEvent::CaptureMethodSwitched { to, .. } => {
            c.video.auto_switch.notify_on_switch.then_some(Notice::CaptureSwitched(to.label().into()))
        }
        EngineEvent::Info(s) => Some(Notice::Info(s)),
        EngineEvent::Error(s) => g.notify_errors.then_some(Notice::Error(s)),
    }
}

fn main() {
    detector::enable_dpi_awareness();
    if !claim_single_instance() {
        return;
    }
    let args: Vec<String> = std::env::args().skip(1).collect();
    let start_shown = !args.iter().any(|a| a == "--minimized" || a == "--startup");

    let cfg = Arc::new(RwLock::new(Config::load()));
    let init_accent = theme::parse_hex_rgb(&cfg.read().general.accent_color);
    let (init_cam_w, init_cam_corner) = {
        let g = &cfg.read().general;
        (g.camera_size_px.round() as u32, g.camera_corner)
    };
    notifications::set_capture_hidden(cfg.read().general.hide_ui_from_capture);
    notifications::set_speed(&cfg.read().general.notification_speed);
    notifications::set_accent(init_accent);
    let notifier = notifications::Notifier::spawn();
    let camera_handle = Arc::new(camera::Camera::new(init_cam_w, init_cam_corner, init_accent));
    camera_handle.set_capture_hidden(cfg.read().general.hide_ui_from_capture);
    let engine = Rc::new(RefCell::new(Some(Engine::spawn(cfg.read().clone()))));
    let initial_st = engine.borrow().as_ref().map(|e| e.status()).unwrap_or_default();
    let hud_handle = Arc::new(hud::Hud::spawn(hud::HudState::from_cfg_status(
        &cfg.read(),
        &initial_st,
        false,
    )));

    let (ui_tx, mut ui_rx) = futures::channel::mpsc::unbounded::<UiMsg>();
    let _ = UI_TX.set(ui_tx.clone());
    listen_for_relaunch(ui_tx.clone());

    let hk_tx = ui_tx.clone();
    let hotkeys = Arc::new(hotkeys::Hotkeys::spawn(move |action| {
        let msg = match action {
            hotkeys::HotkeyAction::ToggleUi => UiMsg::Toggle,
            hotkeys::HotkeyAction::Escape => UiMsg::Escape,
            hotkeys::HotkeyAction::ToggleReplay => UiMsg::ToggleReplay,
            hotkeys::HotkeyAction::SaveReplay => UiMsg::SaveReplay,
            hotkeys::HotkeyAction::SaveReplay1Min => UiMsg::SaveReplay1Min,
            hotkeys::HotkeyAction::SaveReplay10Min => UiMsg::SaveReplay10Min,
            hotkeys::HotkeyAction::ToggleRecording => UiMsg::ToggleRecording,
            hotkeys::HotkeyAction::TogglePause => UiMsg::TogglePause,
            hotkeys::HotkeyAction::Screenshot => UiMsg::Screenshot,
            hotkeys::HotkeyAction::ScreenshotRegion => UiMsg::ScreenshotRegion,
            hotkeys::HotkeyAction::ToggleMic => UiMsg::ToggleMic,
            hotkeys::HotkeyAction::PttDown => UiMsg::PttDown,
            hotkeys::HotkeyAction::PttUp => UiMsg::PttUp,
        };
        let _ = hk_tx.unbounded_send(msg);
    }));
    hotkeys.apply(&cfg.read().shortcuts, false);

    gpui_kit::application().with_assets(assets::Assets).run(move |cx| {
        gpui_kit::init(cx);
        let tray = Rc::new(RefCell::new(tray::Tray::new(init_accent).ok()));
        let overlay: OverlaySlot = Rc::new(RefCell::new(None));
        let opening = Rc::new(Cell::new(false));

        // Open immediately only when launched normally; on --minimized / --startup,
        // delay creating the GPUI overlay window until first Alt+Z / tray click.
        if start_shown {
            ensure_overlay_window(&overlay, &opening, &cfg, &engine, &hotkeys, &hud_handle, &camera_handle, &notifier, true, cx);
        } else {
            trim_working_set();
        }

        // App-scoped hotkey/relaunch message loop (works even with 0 windows open).
        {
            let overlay = overlay.clone();
            let opening = opening.clone();
            let cfg = cfg.clone();
            let engine = engine.clone();
            let hotkeys = hotkeys.clone();
            let hud_handle = hud_handle.clone();
            let camera_handle = camera_handle.clone();
            let notifier = notifier.clone();
            cx.spawn(async move |cx| {
                while let Some(m) = ui_rx.next().await {
                    let _ = cx.update(|cx| match m {
                        UiMsg::Show => {
                            if let Some(pair) = overlay.borrow().clone() {
                                let _ = cx.update_window(pair.0, |_, window, cx| {
                                    let _ = pair.1.update(cx, |this, cx| this.show(window, cx));
                                });
                            } else {
                                ensure_overlay_window(&overlay, &opening, &cfg, &engine, &hotkeys, &hud_handle, &camera_handle, &notifier, true, cx);
                            }
                        }
                        UiMsg::Toggle => {
                            if let Some(pair) = overlay.borrow().clone() {
                                let _ = cx.update_window(pair.0, |_, window, cx| {
                                    let _ = pair.1.update(cx, |this, cx| this.toggle(window, cx));
                                });
                            } else {
                                ensure_overlay_window(&overlay, &opening, &cfg, &engine, &hotkeys, &hud_handle, &camera_handle, &notifier, true, cx);
                            }
                        }
                        UiMsg::Escape => {
                            if let Some(pair) = overlay.borrow().clone() {
                                let _ = pair.1.update(cx, |this, cx| this.back(cx));
                            }
                        }
                        UiMsg::ToggleReplay => {
                            if let Some(ref e) = *engine.borrow() {
                                let running = e.status().replay_running;
                                e.send(if running {
                                    EngineCommand::StopReplay
                                } else {
                                    EngineCommand::StartReplay
                                });
                            }
                        }
                        UiMsg::SaveReplay => {
                            if let Some(ref e) = *engine.borrow() {
                                e.send(EngineCommand::SaveReplay { seconds: None });
                            }
                        }
                        UiMsg::SaveReplay1Min => {
                            if let Some(ref e) = *engine.borrow() {
                                e.send(EngineCommand::SaveReplay { seconds: Some(60) });
                            }
                        }
                        UiMsg::SaveReplay10Min => {
                            if let Some(ref e) = *engine.borrow() {
                                e.send(EngineCommand::SaveReplay { seconds: Some(600) });
                            }
                        }
                        UiMsg::ToggleRecording => {
                            if let Some(ref e) = *engine.borrow() {
                                let recording = e.status().recording;
                                e.send(if recording {
                                    EngineCommand::StopRecording
                                } else {
                                    EngineCommand::StartRecording { output: None }
                                });
                            }
                        }
                        UiMsg::TogglePause => {
                            if let Some(ref e) = *engine.borrow() {
                                e.send(EngineCommand::TogglePause);
                            }
                        }
                        UiMsg::Screenshot => {
                            if let Some(ref e) = *engine.borrow() {
                                e.send(EngineCommand::TakeScreenshot {
                                    mode: ScreenshotMode::Monitor,
                                    output: None,
                                });
                            }
                        }
                        UiMsg::ScreenshotRegion => {
                            if let Some(pair) = overlay.borrow().clone() {
                                let _ = pair.1.update(cx, |this, cx| this.hide(cx));
                            }
                            let rgb = theme::parse_hex_rgb(&cfg.read().general.accent_color);
                            trigger_region_screenshot(rgb);
                        }
                        UiMsg::CaptureRegion(mode) => {
                            if let Some(ref e) = *engine.borrow() {
                                e.send(EngineCommand::TakeScreenshot { mode, output: None });
                            }
                        }
                        UiMsg::ToggleMic => {
                            let (muted, show_n) = {
                                let mut c = cfg.write();
                                c.audio.mic_muted = !c.audio.mic_muted;
                                let _ = c.save();
                                (c.audio.mic_muted, c.general.show_notifications && c.general.notify_mic_toggled)
                            };
                            if let Some(ref e) = *engine.borrow() {
                                e.send(EngineCommand::SetMicMuted(muted));
                            }
                            if show_n {
                                notifier.show(
                                    if muted { notifications::Notice::MicMuted } else { notifications::Notice::MicUnmuted },
                                    0,
                                );
                            }
                        }
                        UiMsg::PttDown => {
                            if let Some(ref e) = *engine.borrow() {
                                e.send(EngineCommand::SetPttActive(true));
                            }
                        }
                        UiMsg::PttUp => {
                            if let Some(ref e) = *engine.borrow() {
                                e.send(EngineCommand::SetPttActive(false));
                            }
                        }
                    });
                }
            })
            .detach();
        }

        // App-scoped tray & status sync loop (never calls cx.notify() when overlay is hidden).
        {
            let tray = tray.clone();
            let overlay = overlay.clone();
            let opening = opening.clone();
            let cfg = cfg.clone();
            let engine = engine.clone();
            let hotkeys = hotkeys.clone();
            let hud_handle = hud_handle.clone();
            let camera_handle = camera_handle.clone();
            let notifier = notifier.clone();
            cx.spawn(async move |cx| {
                loop {
                    cx.background_executor().timer(Duration::from_millis(250)).await;
                    let quit = cx.update(|cx| {
                        let actions = tray
                            .borrow()
                            .as_ref()
                            .map(|t| t.actions())
                            .unwrap_or_default();
                        for a in actions {
                            match a {
                                tray::TrayAction::ShowHide => {
                                    if let Some(pair) = overlay.borrow().clone() {
                                        let _ = cx.update_window(pair.0, |_, window, cx| {
                                            let _ = pair
                                                .1
                                                .update(cx, |this, cx| this.toggle(window, cx));
                                        });
                                    } else {
                                        ensure_overlay_window(
                                            &overlay, &opening, &cfg, &engine, &hotkeys, &hud_handle, &camera_handle, &notifier, true, cx,
                                        );
                                    }
                                }
                                tray::TrayAction::Quit => {
                                    camera_handle.stop();
                                    if let Some(e) = engine.borrow_mut().take() {
                                        e.shutdown();
                                    }
                                    cx.quit();
                                    return true;
                                }
                            }
                        }
                        let st = {
                            let eng = engine.borrow();
                            if let Some(ref e) = *eng {
                                let c = cfg.read();
                                let accent_rgb = theme::parse_hex_rgb(&c.general.accent_color);
                                notifications::set_capture_hidden(c.general.hide_ui_from_capture);
                                notifications::set_speed(&c.general.notification_speed);
                                notifications::set_accent(accent_rgb);
                                camera_handle.set_accent(accent_rgb);
                                while let Ok(ev) = e.events.try_recv() {
                                    if c.general.show_notifications {
                                        if let Some(notice) = notice_from_event(ev, &c) {
                                            notifier.show(notice, 0);
                                        }
                                    }
                                }
                                e.status()
                            } else {
                                amberplay_core::EngineStatus::default()
                            }
                        };
                        hud_handle.sync(hud::HudState::from_cfg_status(&cfg.read(), &st, camera_handle.is_on()));
                        let mut ui_visible = false;
                        if let Some(pair) = overlay.borrow().clone() {
                            let _ = cx.update_window(pair.0, |_, window, cx| {
                                let _ = pair.1.update(cx, |this, cx| {
                                    ui_visible = this.visible;
                                    this.sync_status(st.clone(), window, cx);
                                });
                            });
                        }
                        if let Some(ref mut t) = *tray.borrow_mut() {
                            t.set_accent(theme::parse_hex_rgb(&cfg.read().general.accent_color));
                            t.sync(&st, ui_visible);
                        }
                        false
                    });
                    if quit {
                        break;
                    }
                }
            })
            .detach();
        }
    });
}
