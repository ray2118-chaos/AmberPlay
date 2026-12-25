//! AmberPlay-RS native GPUI desktop & game overlay entrypoint (MIT).
//! Publisher: Absoulte Chaos.

#![cfg_attr(not(debug_assertions), windows_subsystem = "windows")]

mod app;
mod assets;
mod hotkeys;
mod hud;
mod notifications;
mod startup;
mod theme;
mod tray;

use std::sync::Arc;

use amberplay_core::config::Config;
use amberplay_core::{EngineCommand, ScreenshotMode, APP_NAME};
use amberplay_engine::win::{detector, engine::Engine};
use futures::StreamExt;
use gpui_kit::*;
use parking_lot::RwLock;
use windows::core::w;
use windows::Win32::Foundation::{ERROR_ALREADY_EXISTS, GetLastError, HWND, LPARAM, LRESULT, WPARAM};
use windows::Win32::System::Threading::{CreateEventW, CreateMutexW, SetEvent, WaitForSingleObject, INFINITE};
use windows::Win32::UI::WindowsAndMessaging::{
    CallWindowProcW, GetSystemMetrics, GetWindowLongPtrW, SetWindowDisplayAffinity, SetWindowLongPtrW,
    SetWindowPos, ShowWindowAsync, GWL_EXSTYLE, GWLP_WNDPROC, HWND_TOPMOST, MA_NOACTIVATE,
    SM_CXSCREEN, SM_CYSCREEN, SWP_ASYNCWINDOWPOS, SWP_NOACTIVATE, SWP_SHOWWINDOW, SW_HIDE,
    WDA_EXCLUDEFROMCAPTURE, WDA_NONE, WM_MOUSEACTIVATE, WNDPROC, WS_EX_NOACTIVATE,
};

use hotkeys::{HotkeyAction, HotkeyManager};
use notifications::Notifier;

enum UiMsg {
    Show,
    Toggle,
    Hide,
}

static PREV_WNDPROC: std::sync::atomic::AtomicIsize = std::sync::atomic::AtomicIsize::new(0);

pub fn window_hwnd(window: &Window) -> isize {
    use raw_window_handle::{HasWindowHandle, RawWindowHandle};
    match HasWindowHandle::window_handle(window).map(|h| h.as_raw()) {
        Ok(RawWindowHandle::Win32(w)) => w.hwnd.get(),
        _ => 0,
    }
}

unsafe extern "system" fn overlay_wndproc(hwnd: HWND, msg: u32, wp: WPARAM, lp: LPARAM) -> LRESULT {
    if msg == WM_MOUSEACTIVATE {
        return LRESULT(MA_NOACTIVATE as isize);
    }
    let prev: WNDPROC = std::mem::transmute(PREV_WNDPROC.load(std::sync::atomic::Ordering::Relaxed));
    CallWindowProcW(prev, hwnd, msg, wp, lp)
}

pub fn prepare_overlay_hwnd(hwnd: isize) {
    if hwnd == 0 {
        return;
    }
    unsafe {
        let h = HWND(hwnd as _);
        SetWindowLongPtrW(h, GWL_EXSTYLE, GetWindowLongPtrW(h, GWL_EXSTYLE) | WS_EX_NOACTIVATE.0 as isize);
        let prev = SetWindowLongPtrW(h, GWLP_WNDPROC, overlay_wndproc as *const () as isize);
        PREV_WNDPROC.store(prev, std::sync::atomic::Ordering::Relaxed);
    }
}

pub fn set_capture_affinity(hwnd: isize, hide: bool) {
    if hwnd == 0 {
        return;
    }
    let aff = if hide { WDA_EXCLUDEFROMCAPTURE } else { WDA_NONE };
    unsafe {
        let _ = SetWindowDisplayAffinity(HWND(hwnd as _), aff);
    }
}

pub fn show_fullscreen_hwnd(hwnd: isize) {
    if hwnd == 0 {
        return;
    }
    std::thread::spawn(move || unsafe {
        let w = GetSystemMetrics(SM_CXSCREEN);
        let h = GetSystemMetrics(SM_CYSCREEN);
        let _ = SetWindowPos(
            HWND(hwnd as _),
            Some(HWND_TOPMOST),
            0,
            0,
            w,
            h,
            SWP_SHOWWINDOW | SWP_ASYNCWINDOWPOS | SWP_NOACTIVATE,
        );
    });
}

pub fn hide_hwnd(hwnd: isize) {
    if hwnd != 0 {
        unsafe {
            let _ = ShowWindowAsync(HWND(hwnd as _), SW_HIDE);
        }
    }
}

fn claim_single_instance() -> bool {
    unsafe {
        let _mutex = CreateMutexW(None, false, w!("Local\\AmberPlayRS.single-instance"));
        if GetLastError() == ERROR_ALREADY_EXISTS {
            if let Ok(ev) = CreateEventW(None, false, false, w!("Local\\AmberPlayRS.show-ui")) {
                let _ = SetEvent(ev);
            }
            return false;
        }
    }
    true
}

fn listen_relaunch(tx: futures::channel::mpsc::UnboundedSender<UiMsg>) {
    std::thread::spawn(move || unsafe {
        let Ok(ev) = CreateEventW(None, false, false, w!("Local\\AmberPlayRS.show-ui")) else {
            return;
        };
        while WaitForSingleObject(ev, INFINITE).0 == 0 {
            if tx.unbounded_send(UiMsg::Show).is_err() {
                break;
            }
        }
    });
}

fn main() {
    detector::enable_dpi_awareness();
    if !claim_single_instance() {
        return;
    }

    let minimized = std::env::args().any(|a| a == "--minimized" || a == "--startup");
    let cfg = Arc::new(RwLock::new(Config::load()));
    notifications::set_hide_from_capture(cfg.read().general.hide_ui_from_capture);

    let engine = Arc::new(Engine::spawn(cfg.read().clone()));
    let notifier = Notifier::spawn();
    let (ui_tx, mut ui_rx) = futures::channel::mpsc::unbounded::<UiMsg>();
    listen_relaunch(ui_tx.clone());

    let eng_hk = engine.clone();
    let cfg_hk = cfg.clone();
    let hotkeys = Arc::new(HotkeyManager::spawn(move |act| match act {
        HotkeyAction::ToggleOverlay => {
            let _ = ui_tx.unbounded_send(UiMsg::Toggle);
        }
        HotkeyAction::EscapeClose => {
            let _ = ui_tx.unbounded_send(UiMsg::Hide);
        }
        HotkeyAction::ToggleRecording => {
            if eng_hk.status().recording {
                eng_hk.send(EngineCommand::StopRecording);
            } else {
                eng_hk.send(EngineCommand::StartRecording { output: None });
            }
        }
        HotkeyAction::PauseRecording => eng_hk.send(EngineCommand::TogglePause),
        HotkeyAction::ToggleReplay => {
            if eng_hk.status().replay_running {
                eng_hk.send(EngineCommand::StopReplay);
            } else {
                eng_hk.send(EngineCommand::StartReplay);
            }
        }
        HotkeyAction::SaveReplay => eng_hk.send(EngineCommand::SaveReplay { seconds: None }),
        HotkeyAction::SaveReplay1Min => eng_hk.send(EngineCommand::SaveReplay { seconds: Some(60) }),
        HotkeyAction::SaveReplay10Min => eng_hk.send(EngineCommand::SaveReplay { seconds: Some(600) }),
        HotkeyAction::ScreenshotMonitor => eng_hk.send(EngineCommand::TakeScreenshot {
            mode: ScreenshotMode::Monitor,
            output: None,
        }),
        HotkeyAction::ScreenshotWindow => eng_hk.send(EngineCommand::TakeScreenshot {
            mode: ScreenshotMode::FocusedWindow,
            output: None,
        }),
        HotkeyAction::ToggleMicMute => {
            let next = !eng_hk.status().mic_muted;
            eng_hk.send(EngineCommand::SetMicMuted(next));
            let mut c = cfg_hk.write();
            c.audio.mic_muted = next;
            let _ = c.save();
        }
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
            let view = cx.new(|cx| {
                app::AmberPlayApp::new(cfg, engine, hotkeys, notifier, !minimized, window, cx)
            });
            let weak = view.downgrade();
            window
                .spawn(cx, async move |cx| {
                    while let Some(m) = ui_rx.next().await {
                        let r = weak.update_in(cx, |this, window, cx| match m {
                            UiMsg::Show => this.show(window, cx),
                            UiMsg::Toggle => this.toggle(window, cx),
                            UiMsg::Hide => this.hide(cx),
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
