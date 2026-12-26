//! Dedicated hotkey thread (`RegisterHotKey`). `Esc` is only bound while the overlay is open.

use std::sync::Arc;
use std::thread::JoinHandle;

use amberplay_core::config::ShortcutConfig;
use amberplay_core::hotkey::Hotkey;
use parking_lot::Mutex;
use windows::Win32::Foundation::{LPARAM, WPARAM};
use windows::Win32::System::Threading::GetCurrentThreadId;
use windows::Win32::UI::Input::KeyboardAndMouse::{
    HOT_KEY_MODIFIERS, MOD_NOREPEAT, RegisterHotKey, UnregisterHotKey,
};
use windows::Win32::UI::WindowsAndMessaging::{
    GetMessageW, PeekMessageW, PostThreadMessageW, MSG, PM_NOREMOVE, WM_APP, WM_HOTKEY, WM_QUIT,
};

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum HotkeyAction {
    ToggleUi,
    Escape,
    ToggleReplay,
    SaveReplay,
    SaveReplay1Min,
    SaveReplay10Min,
    ToggleRecording,
    TogglePause,
    Screenshot,
    ScreenshotRegion,
    ToggleMic,
}

pub struct Hotkeys {
    thread_id: u32,
    wanted: Arc<Mutex<Vec<(Hotkey, HotkeyAction)>>>,
    thread: Option<JoinHandle<()>>,
}

impl Hotkeys {
    pub fn spawn(on: impl Fn(HotkeyAction) + Send + 'static) -> Self {
        let wanted: Arc<Mutex<Vec<(Hotkey, HotkeyAction)>>> = Arc::default();
        let (tx, rx) = crossbeam_channel::bounded(1);
        let w = wanted.clone();
        let thread = std::thread::Builder::new()
            .name("hotkeys".into())
            .spawn(move || unsafe {
                let mut msg = MSG::default();
                let _ = PeekMessageW(&mut msg, None, 0, 0, PM_NOREMOVE);
                let _ = tx.send(GetCurrentThreadId());
                let mut live: Vec<HotkeyAction> = Vec::new();
                while GetMessageW(&mut msg, None, 0, 0).0 > 0 {
                    match msg.message {
                        WM_QUIT => break,
                        WM_HOTKEY => {
                            if let Some(&a) = live.get(msg.wParam.0) {
                                on(a);
                            }
                        }
                        WM_APP => {
                            for id in 0..live.len() {
                                let _ = UnregisterHotKey(None, id as i32);
                            }
                            live.clear();
                            for (h, a) in w.lock().iter() {
                                if h.is_mouse {
                                    continue;
                                }
                                let mods = HOT_KEY_MODIFIERS(h.mods) | MOD_NOREPEAT;
                                let _ = RegisterHotKey(None, live.len() as i32, mods, h.vk);
                                live.push(*a);
                            }
                        }
                        _ => {}
                    }
                }
                for id in 0..live.len() {
                    let _ = UnregisterHotKey(None, id as i32);
                }
            })
            .expect("spawn hotkeys");
        Self { thread_id: rx.recv().unwrap_or(0), wanted, thread: Some(thread) }
    }

    pub fn apply(&self, cfg: &ShortcutConfig, ui_open: bool) {
        let mut list = Vec::new();
        let push = |l: &mut Vec<(Hotkey, HotkeyAction)>, h: Option<Hotkey>, a: HotkeyAction| {
            if let Some(k) = h {
                l.push((k, a));
            }
        };
        push(&mut list, cfg.toggle_overlay, HotkeyAction::ToggleUi);
        push(&mut list, cfg.toggle_replay, HotkeyAction::ToggleReplay);
        push(&mut list, cfg.save_replay, HotkeyAction::SaveReplay);
        push(&mut list, cfg.save_replay_1min, HotkeyAction::SaveReplay1Min);
        push(&mut list, cfg.save_replay_10min, HotkeyAction::SaveReplay10Min);
        push(&mut list, cfg.toggle_recording, HotkeyAction::ToggleRecording);
        push(&mut list, cfg.pause_recording, HotkeyAction::TogglePause);
        push(&mut list, cfg.screenshot_monitor, HotkeyAction::Screenshot);
        push(&mut list, cfg.screenshot_window, HotkeyAction::ScreenshotRegion);
        push(&mut list, cfg.toggle_mic_mute, HotkeyAction::ToggleMic);
        if ui_open {
            list.push((Hotkey::key(0, 0x1B), HotkeyAction::Escape));
        }
        *self.wanted.lock() = list;
        unsafe {
            let _ = PostThreadMessageW(self.thread_id, WM_APP, WPARAM(0), LPARAM(0));
        }
    }
}

impl Drop for Hotkeys {
    fn drop(&mut self) {
        unsafe {
            let _ = PostThreadMessageW(self.thread_id, WM_QUIT, WPARAM(0), LPARAM(0));
        }
        if let Some(t) = self.thread.take() {
            let _ = t.join();
        }
    }
}
