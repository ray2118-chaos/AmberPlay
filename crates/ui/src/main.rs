//! AmberPlay: native GPU screen recorder and instant replay for Windows.
//! Frontend overlay matched to `runitback` / `gpu-screen-recorder-ui` (GPL-3.0-only).

#![cfg_attr(not(debug_assertions), windows_subsystem = "windows")]

mod app;
mod assets;
mod front;
mod hotkeys;
mod theme;
mod tray;

use std::sync::Arc;

use amberplay_core::config::Config;
use amberplay_core::{APP_NAME, EngineCommand, ScreenshotMode};
use amberplay_engine::win::detector;
use amberplay_engine::win::engine::Engine;
use futures::StreamExt;
use gpui_kit::*;
use parking_lot::RwLock;
use windows::Win32::Foundation::{HWND, LPARAM, LRESULT, WPARAM};
use windows::Win32::Graphics::Gdi::{GetMonitorInfoW, MONITOR_DEFAULTTONEAREST, MONITORINFO, MonitorFromWindow};
use windows::Win32::UI::WindowsAndMessaging::{
    CallWindowProcW, GWL_EXSTYLE, GWLP_WNDPROC, GetForegroundWindow, GetWindowLongPtrW, HWND_TOPMOST,
    MA_NOACTIVATE, SW_HIDE, SWP_ASYNCWINDOWPOS, SWP_NOACTIVATE, SWP_SHOWWINDOW, SetForegroundWindow,
    SetWindowDisplayAffinity, SetWindowLongPtrW, SetWindowPos, ShowWindowAsync, WDA_EXCLUDEFROMCAPTURE,
    WDA_NONE, WM_MOUSEACTIVATE, WNDPROC, WS_EX_NOACTIVATE,
};

pub enum UiMsg {
    Show,
    Toggle,
    Escape,
    ToggleReplay,
    SaveReplay,
    ToggleRecording,
    TogglePause,
    Screenshot,
    ScreenshotWindow,
    ToggleMic,
}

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

pub fn set_capture_hidden(hwnd: isize, hidden: bool) {
    let affinity = if hidden { WDA_EXCLUDEFROMCAPTURE } else { WDA_NONE };
    if hwnd != 0 {
        let _ = unsafe { SetWindowDisplayAffinity(HWND(hwnd as _), affinity) };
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
        use windows::Win32::Foundation::{POINT, RECT};
        use windows::Win32::Graphics::Gdi::ClientToScreen;
        use windows::Win32::UI::WindowsAndMessaging::{GetClientRect, GetWindowRect};
        let h_ = HWND(hwnd as _);
        let (mut wr, mut cr, mut origin) = (RECT::default(), RECT::default(), POINT::default());
        let (mut l, mut t, mut r, mut b) = (0, 0, 0, 0);
        if GetWindowRect(h_, &mut wr).is_ok()
            && GetClientRect(h_, &mut cr).is_ok()
            && ClientToScreen(h_, &mut origin).as_bool()
        {
            l = origin.x - wr.left;
            t = origin.y - wr.top;
            r = (wr.right - wr.left) - l - cr.right;
            b = (wr.bottom - wr.top) - t - cr.bottom;
        }
        let _ = SetWindowPos(
            h_,
            Some(HWND_TOPMOST),
            x - l,
            y - t,
            w + l + r,
            h + t + b,
            SWP_SHOWWINDOW | SWP_ASYNCWINDOWPOS | SWP_NOACTIVATE,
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

fn main() {
    detector::enable_dpi_awareness();
    if !claim_single_instance() {
        return;
    }
    let args: Vec<String> = std::env::args().skip(1).collect();
    let show = !args.iter().any(|a| a == "--minimized" || a == "--startup");

    let cfg = Arc::new(RwLock::new(Config::load()));
    let engine = Engine::spawn(cfg.read().clone());

    let (ui_tx, mut ui_rx) = futures::channel::mpsc::unbounded::<UiMsg>();
    listen_for_relaunch(ui_tx.clone());

    let hk_tx = ui_tx.clone();
    let hotkeys = Arc::new(hotkeys::Hotkeys::spawn(move |action| {
        let msg = match action {
            hotkeys::HotkeyAction::ToggleUi => UiMsg::Toggle,
            hotkeys::HotkeyAction::Escape => UiMsg::Escape,
            hotkeys::HotkeyAction::ToggleReplay => UiMsg::ToggleReplay,
            hotkeys::HotkeyAction::SaveReplay => UiMsg::SaveReplay,
            hotkeys::HotkeyAction::ToggleRecording => UiMsg::ToggleRecording,
            hotkeys::HotkeyAction::TogglePause => UiMsg::TogglePause,
            hotkeys::HotkeyAction::Screenshot => UiMsg::Screenshot,
            hotkeys::HotkeyAction::ScreenshotWindow => UiMsg::ScreenshotWindow,
            hotkeys::HotkeyAction::ToggleMic => UiMsg::ToggleMic,
        };
        let _ = hk_tx.unbounded_send(msg);
    }));
    hotkeys.apply(&cfg.read().shortcuts, false);

    gpui_kit::application().with_assets(assets::Assets).run(move |cx| {
        gpui_kit::init(cx);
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
        gpui_kit::open_window(options, cx, move |window, cx| {
            let view = cx.new(|cx| app::Overlay::new(cfg, engine, hotkeys, show, window, cx));
            let weak = view.downgrade();
            window
                .spawn(cx, async move |cx| {
                    while let Some(m) = ui_rx.next().await {
                        let r = weak.update_in(cx, |this, window, cx| match m {
                            UiMsg::Show => this.show(window, cx),
                            UiMsg::Toggle => this.toggle(window, cx),
                            UiMsg::Escape => this.back(cx),
                            UiMsg::ToggleReplay => {
                                if this.st.replay_running {
                                    this.send(EngineCommand::StopReplay);
                                } else {
                                    this.send(EngineCommand::StartReplay);
                                }
                            }
                            UiMsg::SaveReplay => this.send(EngineCommand::SaveReplay { seconds: None }),
                            UiMsg::ToggleRecording => {
                                if this.st.recording {
                                    this.send(EngineCommand::StopRecording);
                                } else {
                                    this.send(EngineCommand::StartRecording { output: None });
                                }
                            }
                            UiMsg::TogglePause => this.send(EngineCommand::TogglePause),
                            UiMsg::Screenshot => this.send(EngineCommand::TakeScreenshot {
                                mode: ScreenshotMode::Monitor,
                                output: None,
                            }),
                            UiMsg::ScreenshotWindow => this.send(EngineCommand::TakeScreenshot {
                                mode: ScreenshotMode::FocusedWindow,
                                output: None,
                            }),
                            UiMsg::ToggleMic => {
                                let muted = {
                                    let mut c = this.cfg.write();
                                    c.audio.mic_muted = !c.audio.mic_muted;
                                    let _ = c.save();
                                    c.audio.mic_muted
                                };
                                this.send(EngineCommand::SetMicMuted(muted));
                                cx.notify();
                            }
                        });
                        if r.is_err() {
                            break;
                        }
                    }
                })
                .detach();
            view
        })
        .detach_and_log_err(cx);
    });
}
