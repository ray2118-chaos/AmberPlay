//! Dedicated global hotkey thread (`RegisterHotKey`).
//!
//! - `Esc` is registered only while the overlay is open.
//! - Push-to-Talk emits `PttDown` on `WM_HOTKEY` and polls key release with a lightweight 30 ms
//!   timer only while the key is held down (0% CPU at rest, no global keyboard hook).

use std::sync::Arc;
use std::thread::JoinHandle;

use amberplay_core::config::ShortcutConfig;
use amberplay_core::hotkey::{Hotkey, MOD_ALT, MOD_CTRL, MOD_SHIFT};
use parking_lot::Mutex;
use windows::Win32::Foundation::{LPARAM, WPARAM};
use windows::Win32::System::Threading::GetCurrentThreadId;
use windows::Win32::UI::Input::KeyboardAndMouse::{
    GetAsyncKeyState, HOT_KEY_MODIFIERS, MOD_NOREPEAT, RegisterHotKey, UnregisterHotKey,
    VK_CONTROL, VK_MENU, VK_SHIFT,
};
use windows::Win32::UI::WindowsAndMessaging::{
    GetMessageW, KillTimer, MSG, PM_NOREMOVE, PeekMessageW, PostThreadMessageW, SetTimer, WM_APP,
    WM_HOTKEY, WM_QUIT, WM_TIMER,
};

const PTT_TIMER_ID: usize = 1;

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
    PttDown,
    PttUp,
}

fn ptt_is_held(hk: Hotkey) -> bool {
    unsafe {
        if GetAsyncKeyState(hk.vk as i32) >= 0 {
            return false;
        }
        if (hk.mods & MOD_CTRL) != 0 && GetAsyncKeyState(VK_CONTROL.0 as i32) >= 0 {
            return false;
        }
        if (hk.mods & MOD_ALT) != 0 && GetAsyncKeyState(VK_MENU.0 as i32) >= 0 {
            return false;
        }
        if (hk.mods & MOD_SHIFT) != 0 && GetAsyncKeyState(VK_SHIFT.0 as i32) >= 0 {
            return false;
        }
        true
    }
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
                let mut live: Vec<(Hotkey, HotkeyAction)> = Vec::new();
                let mut held_ptt: Option<Hotkey> = None;
                let mut ptt_timer: usize = 0;

                while GetMessageW(&mut msg, None, 0, 0).0 > 0 {
                    match msg.message {
                        WM_QUIT => break,
                        WM_HOTKEY => {
                            if let Some(&(hk, a)) = live.get(msg.wParam.0) {
                                if a == HotkeyAction::PttDown {
                                    if held_ptt.is_none() {
                                        held_ptt = Some(hk);
                                        ptt_timer = SetTimer(None, PTT_TIMER_ID, 30, None);
                                        on(HotkeyAction::PttDown);
                                    }
                                } else {
                                    on(a);
                                }
                            }
                        }
                        WM_TIMER => {
                            if let Some(hk) = held_ptt {
                                if !ptt_is_held(hk) {
                                    held_ptt = None;
                                    if ptt_timer != 0 {
                                        let _ = KillTimer(None, ptt_timer);
                                        ptt_timer = 0;
                                    }
                                    on(HotkeyAction::PttUp);
                                }
                            }
                        }
                        WM_APP => {
                            if held_ptt.take().is_some() {
                                if ptt_timer != 0 {
                                    let _ = KillTimer(None, ptt_timer);
                                    ptt_timer = 0;
                                }
                                on(HotkeyAction::PttUp);
                            }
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
                                live.push((*h, *a));
                            }
                        }
                        _ => {}
                    }
                }
                if ptt_timer != 0 {
                    let _ = KillTimer(None, ptt_timer);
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
        push(&mut list, cfg.push_to_talk, HotkeyAction::PttDown);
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
