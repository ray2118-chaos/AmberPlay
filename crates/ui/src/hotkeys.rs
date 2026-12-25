//! Dedicated hotkey thread: `RegisterHotKey` for keyboard shortcuts (0-CPU wait).
//! `Esc` is only bound while the overlay is open so pressing `Esc` in games never reopens it.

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
    ToggleOverlay,
    ToggleRecording,
    PauseRecording,
    ToggleReplay,
    SaveReplay,
    SaveReplay1Min,
    SaveReplay10Min,
    ScreenshotMonitor,
    ScreenshotWindow,
    ToggleMicMute,
    EscapeClose,
}

pub struct HotkeyManager {
    thread_id: u32,
    bindings: Arc<Mutex<Vec<(Hotkey, HotkeyAction)>>>,
    failed: Arc<Mutex<Vec<Hotkey>>>,
    thread: Option<JoinHandle<()>>,
}

impl HotkeyManager {
    pub fn spawn(on_action: impl Fn(HotkeyAction) + Send + 'static) -> Self {
        let bindings: Arc<Mutex<Vec<(Hotkey, HotkeyAction)>>> = Arc::default();
        let failed: Arc<Mutex<Vec<Hotkey>>> = Arc::default();
        let (tx, rx) = crossbeam_channel::bounded(1);
        let b2 = bindings.clone();
        let f2 = failed.clone();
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
                            if let Some(&act) = live.get(msg.wParam.0) {
                                on_action(act);
                            }
                        }
                        WM_APP => {
                            for id in 0..live.len() {
                                let _ = UnregisterHotKey(None, id as i32);
                            }
                            live.clear();
                            let mut fail_lock = f2.lock();
                            fail_lock.clear();
                            for (hk, act) in b2.lock().iter() {
                                if hk.is_mouse {
                                    // Mouse3/4/5 handled via dedicated hook/poll when bound.
                                    continue;
                                }
                                let mods = HOT_KEY_MODIFIERS(hk.mods) | MOD_NOREPEAT;
                                if RegisterHotKey(None, live.len() as i32, mods, hk.vk).is_err() {
                                    fail_lock.push(*hk);
                                }
                                live.push(*act);
                            }
                        }
                        _ => {}
                    }
                }
                for id in 0..live.len() {
                    let _ = UnregisterHotKey(None, id as i32);
                }
            })
            .expect("spawn hotkeys thread");
        let thread_id = rx.recv().unwrap_or(0);
        Self { thread_id, bindings, failed, thread: Some(thread) }
    }

    pub fn apply(&self, cfg: &ShortcutConfig, overlay_open: bool) {
        let mut list = Vec::new();
        let push = |list: &mut Vec<(Hotkey, HotkeyAction)>, opt: Option<Hotkey>, act: HotkeyAction| {
            if let Some(hk) = opt {
                list.push((hk, act));
            }
        };
        push(&mut list, cfg.toggle_overlay, HotkeyAction::ToggleOverlay);
        push(&mut list, cfg.toggle_recording, HotkeyAction::ToggleRecording);
        push(&mut list, cfg.pause_recording, HotkeyAction::PauseRecording);
        push(&mut list, cfg.toggle_replay, HotkeyAction::ToggleReplay);
        push(&mut list, cfg.save_replay, HotkeyAction::SaveReplay);
        push(&mut list, cfg.save_replay_1min, HotkeyAction::SaveReplay1Min);
        push(&mut list, cfg.save_replay_10min, HotkeyAction::SaveReplay10Min);
        push(&mut list, cfg.screenshot_monitor, HotkeyAction::ScreenshotMonitor);
        push(&mut list, cfg.screenshot_window, HotkeyAction::ScreenshotWindow);
        push(&mut list, cfg.toggle_mic_mute, HotkeyAction::ToggleMicMute);
        if overlay_open {
            list.push((Hotkey::key(0, 0x1B), HotkeyAction::EscapeClose));
        }
        *self.bindings.lock() = list;
        unsafe {
            let _ = PostThreadMessageW(self.thread_id, WM_APP, WPARAM(0), LPARAM(0));
        }
    }

    pub fn failed(&self) -> Vec<Hotkey> {
        self.failed.lock().clone()
    }
}

impl Drop for HotkeyManager {
    fn drop(&mut self) {
        unsafe {
            let _ = PostThreadMessageW(self.thread_id, WM_QUIT, WPARAM(0), LPARAM(0));
        }
        if let Some(t) = self.thread.take() {
            let _ = t.join();
        }
    }
}
