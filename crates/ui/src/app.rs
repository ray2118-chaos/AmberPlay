//! AmberPlay overlay window shell (adapted from `runitback/crates/ui/src/app.rs`, GPL-3.0-only).
//!
//! Improvements over `runitback`:
//! - Skips rendering completely while hidden (returns empty `div()`, never calls `cx.notify()`).
//! - Overlay window is lazily created on first `Alt+Z` / tray click when launched with `--minimized`/`--startup`.
//! - No 4 Hz `FindWindowExW` `hide_strays()` polling loop.
//! - Tray icon is owned at app level with cached icon instances.
//! - `Esc` bound ONLY while the overlay is open.
//! - Trims cold working-set pages on hide when neither recording nor replay is running.

use std::cell::RefCell;
use std::rc::Rc;
use std::sync::Arc;
use std::time::Duration;

use amberplay_core::config::Config;
use amberplay_core::hotkey::Hotkey;
use amberplay_core::{APP_NAME, EngineCommand, EngineStatus};
use amberplay_engine::win::detector::{MonitorInfo, WindowEntry};
use amberplay_engine::win::engine::Engine;
use amberplay_engine::win::{audio, detector};
use gpui_kit::*;
use parking_lot::RwLock;

use crate::hotkeys::Hotkeys;
use crate::settings::{SettingsTab, mods_from_gpui, vk_from_key_name};
use crate::theme::{self, Colors, FONT, Scale, rgba8};

#[derive(Clone, Copy)]
pub struct Ui {
    pub s: Scale,
    pub c: Colors,
}

#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub enum Page {
    Front,
    Settings,
}

pub struct Overlay {
    pub cfg: Arc<RwLock<Config>>,
    pub st: EngineStatus,
    engine: Rc<RefCell<Option<Engine>>>,
    hotkeys: Arc<Hotkeys>,
    pub page: Page,
    pub settings_tab: SettingsTab,
    pub open_tile: Option<usize>,
    pub open_combo: Option<SharedString>,
    pub editing_hotkey: Option<&'static str>,
    pub shortcut_error: Option<String>,
    pub gallery_count: usize,
    pub monitors: Vec<MonitorInfo>,
    pub windows: Vec<WindowEntry>,
    pub audio_apps: Vec<String>,
    pub scroll: ScrollHandle,
    pub startup_enabled: bool,
    focus: FocusHandle,
    hwnd: isize,
    pub visible: bool,
    /// Shown while cloaked: uncloak once GPUI has drawn a frame matching the monitor size.
    reveal: Option<((i32, i32), std::time::Instant)>,
    focus_back: isize,
}

impl Overlay {
    #[allow(clippy::too_many_arguments)]
    pub fn new(
        cfg: Arc<RwLock<Config>>,
        engine: Rc<RefCell<Option<Engine>>>,
        hotkeys: Arc<Hotkeys>,
        show: bool,
        window: &mut Window,
        cx: &mut Context<Self>,
    ) -> Self {
        let hwnd = crate::window_handle(window);
        crate::prepare_overlay_window(hwnd);
        // Start cloaked so GPUI's initial default-size frame never flashes on screen.
        crate::set_cloak(hwnd, true);
        crate::set_capture_hidden(hwnd, cfg.read().general.hide_ui_from_capture);
        crate::apply_theme(window, cx);

        let st = engine
            .borrow()
            .as_ref()
            .map(|e| e.status())
            .unwrap_or_default();
        let mut me = Self {
            cfg,
            st,
            engine,
            hotkeys,
            page: Page::Front,
            settings_tab: SettingsTab::Video,
            open_tile: None,
            open_combo: None,
            editing_hotkey: None,
            shortcut_error: None,
            gallery_count: 0,
            monitors: Vec::new(),
            windows: Vec::new(),
            audio_apps: Vec::new(),
            scroll: ScrollHandle::new(),
            startup_enabled: crate::startup::enabled(),
            focus: cx.focus_handle(),
            hwnd,
            visible: false,
            reveal: None,
            focus_back: 0,
        };
        if show {
            me.show(window, cx);
        } else {
            crate::show_window(hwnd, false);
        }
        me
    }

    pub fn ui(&self, window: &Window) -> Ui {
        Ui {
            s: Scale::new(window),
            c: theme::colors(theme::amberplay_red()),
        }
    }

    pub fn send(&self, cmd: EngineCommand) {
        if let Some(ref e) = *self.engine.borrow() {
            e.send(cmd);
        }
    }

    /// Saves config atomically, pushes it to the running engine, updates capture visibility & hotkeys.
    pub fn edit(&mut self, cx: &mut Context<Self>, f: impl FnOnce(&mut Config)) {
        let (snapshot, hide_changed, hk_changed) = {
            let mut c = self.cfg.write();
            let old_hide = c.general.hide_ui_from_capture;
            let old_hk = c.shortcuts.clone();
            f(&mut c);
            c.sanitize();
            let _ = c.save();
            (
                c.clone(),
                c.general.hide_ui_from_capture != old_hide,
                c.shortcuts != old_hk,
            )
        };
        if hide_changed {
            crate::set_capture_hidden(self.hwnd, snapshot.general.hide_ui_from_capture);
        }
        if hk_changed && self.editing_hotkey.is_none() {
            self.hotkeys.apply(&snapshot.shortcuts, self.visible);
        }
        self.send(EngineCommand::UpdateConfig(Box::new(snapshot)));
        cx.notify();
    }

    pub fn open_settings(&mut self, cx: &mut Context<Self>) {
        self.page = Page::Settings;
        self.open_tile = None;
        self.open_combo = None;
        self.editing_hotkey = None;
        self.shortcut_error = None;
        self.startup_enabled = crate::startup::enabled();
        self.scroll = ScrollHandle::new();
        self.refresh_sources(cx);
        cx.notify();
    }

    /// Enumerates monitors, windows, and audio apps on a background thread so COM
    /// never pumps window messages inside a GPUI render/update pass.
    pub fn refresh_sources(&mut self, cx: &mut Context<Self>) {
        let task = cx.background_executor().spawn(async {
            let monitors = detector::monitors();
            let windows = detector::visible_windows();
            let audio_apps: Vec<String> = audio::list_audio_apps()
                .into_iter()
                .map(|(_, exe)| exe)
                .collect();
            (monitors, windows, audio_apps)
        });
        cx.spawn(async move |this, cx| {
            let (monitors, windows, audio_apps) = task.await;
            let _ = this.update(cx, |this, cx| {
                this.monitors = monitors;
                this.windows = windows;
                this.audio_apps = audio_apps;
                if this.visible {
                    cx.notify();
                }
            });
        })
        .detach();
    }

    pub fn begin_hotkey_capture(&mut self, slot: &'static str, cx: &mut Context<Self>) {
        self.editing_hotkey = Some(slot);
        self.shortcut_error = None;
        // Disable all global hooks while capturing a key combination.
        let mut empty = self.cfg.read().shortcuts.clone();
        empty.toggle_overlay = None;
        empty.toggle_recording = None;
        empty.pause_recording = None;
        empty.toggle_replay = None;
        empty.save_replay = None;
        empty.save_replay_1min = None;
        empty.save_replay_10min = None;
        empty.screenshot_monitor = None;
        empty.screenshot_window = None;
        empty.toggle_mic_mute = None;
        empty.push_to_talk = None;
        self.hotkeys.apply(&empty, false);
        crate::activate(self.hwnd);
        cx.notify();
    }

    fn end_hotkey_capture(&mut self) {
        self.editing_hotkey = None;
        self.hotkeys.apply(&self.cfg.read().shortcuts, self.visible);
    }

    fn on_key(&mut self, ev: &KeyDownEvent, cx: &mut Context<Self>) {
        let k = &ev.keystroke;
        if let Some(slot) = self.editing_hotkey {
            cx.stop_propagation();
            match k.key.as_str() {
                "escape" => self.end_hotkey_capture(),
                "backspace" => {
                    let res = {
                        let mut c = self.cfg.write();
                        let r = c.shortcuts.try_set(slot, None);
                        if r.is_ok() {
                            let _ = c.save();
                        }
                        r
                    };
                    if let Err(e) = res {
                        self.shortcut_error = Some(e);
                    }
                    self.end_hotkey_capture();
                }
                name => {
                    if let Some(vk) = vk_from_key_name(name) {
                        let mods = mods_from_gpui(&k.modifiers);
                        let alnum = (0x30..=0x39).contains(&vk) || (0x41..=0x5A).contains(&vk);
                        if !(alnum && mods == 0) {
                            let hk = Hotkey::key(mods, vk);
                            let res = {
                                let mut c = self.cfg.write();
                                let r = c.shortcuts.try_set(slot, Some(hk));
                                if r.is_ok() {
                                    let _ = c.save();
                                }
                                r
                            };
                            match res {
                                Ok(()) => {
                                    self.shortcut_error = None;
                                    self.end_hotkey_capture();
                                }
                                Err(e) => {
                                    self.shortcut_error = Some(e);
                                    self.end_hotkey_capture();
                                }
                            }
                        }
                    }
                }
            }
            cx.notify();
            return;
        }
        if k.key == "escape" {
            self.back(cx);
        }
    }

    pub fn show(&mut self, window: &mut Window, cx: &mut Context<Self>) {
        let take_focus = !crate::exclusive_fullscreen();
        self.focus_back = if take_focus { crate::foreground() } else { 0 };
        if self.focus_back == self.hwnd {
            self.focus_back = 0;
        }
        let (x, y, w, h) = crate::focused_monitor_rect();
        self.reveal = Some(((w, h), std::time::Instant::now() + Duration::from_secs(1)));
        crate::cover_monitor(self.hwnd, x, y, w, h, take_focus);

        self.page = Page::Front;
        self.open_tile = None;
        self.open_combo = None;
        self.editing_hotkey = None;
        self.shortcut_error = None;
        self.gallery_count = count_media_items();
        self.visible = true;
        if let Some(ref e) = *self.engine.borrow() {
            self.st = e.status();
        }
        self.hotkeys.apply(&self.cfg.read().shortcuts, true);
        window.focus(&self.focus, cx);
        cx.notify();
    }

    pub fn hide(&mut self, cx: &mut Context<Self>) {
        self.open_tile = None;
        self.open_combo = None;
        self.editing_hotkey = None;
        self.shortcut_error = None;
        self.reveal = None;
        crate::set_cloak(self.hwnd, true);
        crate::show_window(self.hwnd, false);
        crate::give_focus_back(std::mem::take(&mut self.focus_back));
        self.visible = false;
        self.hotkeys.apply(&self.cfg.read().shortcuts, false);
        if !self.st.recording && !self.st.replay_running {
            crate::trim_working_set();
        }
        cx.notify();
    }

    pub fn toggle(&mut self, window: &mut Window, cx: &mut Context<Self>) {
        if self.visible {
            self.hide(cx);
        } else {
            self.show(window, cx);
        }
    }

    pub fn back(&mut self, cx: &mut Context<Self>) {
        if !self.visible {
            return;
        }
        if self.editing_hotkey.is_some() {
            self.end_hotkey_capture();
            cx.notify();
        } else if self.open_combo.take().is_some() || self.open_tile.take().is_some() {
            cx.notify();
        } else if self.page == Page::Settings {
            self.page = Page::Front;
            self.gallery_count = count_media_items();
            cx.notify();
        } else {
            self.hide(cx);
        }
    }

    /// Called by the app-scoped timer only when the overlay window exists.
    pub fn sync_status(&mut self, st: EngineStatus, window: &Window, cx: &mut Context<Self>) {
        self.st = st;
        if !self.visible {
            return;
        }
        self.try_reveal(window, cx);
        cx.notify();
    }

    /// Uncloaks the overlay once GPUI draws a frame at the monitor's exact size
    /// (or after the 1 s safety deadline).
    fn try_reveal(&mut self, window: &Window, cx: &mut Context<Self>) {
        let Some((size, deadline)) = self.reveal else { return };
        let (s, f) = (window.viewport_size(), window.scale_factor());
        let drawn = (
            (f32::from(s.width) * f).round() as i32,
            (f32::from(s.height) * f).round() as i32,
        );
        let late = std::time::Instant::now() >= deadline;
        if drawn != size && !late {
            return;
        }
        self.reveal = None;
        cx.spawn(async move |this, cx| {
            cx.background_executor().timer(Duration::from_millis(20)).await;
            let _ = this.update(cx, |this, _| {
                if this.visible && this.reveal.is_none() {
                    crate::set_cloak(this.hwnd, false);
                }
            });
        })
        .detach();
    }

    fn top_bar(&self, ui: Ui, window: &Window, cx: &mut Context<Self>) -> Div {
        use crate::front::{Geo, svg_at, text};
        let g = Geo::new(ui, window);
        let pad = g.l(6.0);
        let title = if self.page == Page::Settings {
            "Settings"
        } else {
            APP_NAME
        };
        let close = div()
            .id("close")
            .absolute()
            .left(g.x(1872.0) - pad)
            .top(g.y(32.0) - pad)
            .size(g.l(16.0) + pad * 2.0)
            .border(g.l(2.0))
            .border_color(transparent_black())
            .hover(move |s| s.border_color(ui.c.tint))
            .on_mouse_down(MouseButton::Left, |_, _, cx| cx.stop_propagation())
            .on_click(cx.listener(|this, _, _, cx| this.hide(cx)));
        let mut bar = div()
            .absolute()
            .top_0()
            .left_0()
            .w_full()
            .h(g.l(80.0))
            .bg(rgba8(0, 0, 0, 235))
            .child(text(g, title, 960.0, 30.0, 31.9, true, ui.c.text, true))
            .child(svg_at(g, "menu/close.svg", 1872.0, 32.0, 1887.0, 47.0))
            .child(close);
        if self.page == Page::Settings {
            let back = div()
                .id("top-back")
                .absolute()
                .left(g.x(420.0))
                .top(g.y(22.0))
                .h(g.l(36.0))
                .px(g.l(14.0))
                .flex()
                .items_center()
                .cursor_pointer()
                .text_size(g.font(15.0))
                .text_color(ui.c.text)
                .border(px(1.0))
                .border_color(rgba8(55, 60, 68, 255))
                .hover(move |s| s.border_color(ui.c.tint))
                .on_mouse_down(MouseButton::Left, |_, _, cx| cx.stop_propagation())
                .on_click(cx.listener(|this, _, _, cx| this.back(cx)))
                .child("← Back");
            bar = bar.child(back);
        }
        bar
    }
}

impl Render for Overlay {
    fn render(&mut self, window: &mut Window, cx: &mut Context<Self>) -> impl IntoElement {
        // Skip rendering completely when hidden.
        if !self.visible {
            return div().into_any_element();
        }
        self.try_reveal(window, cx);
        let ui = self.ui(window);
        let page = match self.page {
            Page::Front => self.front_page(ui, window, cx).into_any_element(),
            Page::Settings => self.settings_page(ui, window, cx).into_any_element(),
        };
        div()
            .id("overlay")
            .size_full()
            .relative()
            .track_focus(&self.focus)
            .on_key_down(cx.listener(|this, ev: &KeyDownEvent, _, cx| this.on_key(ev, cx)))
            .bg(rgba8(0, 0, 0, 128))
            .font_family(FONT)
            .text_color(ui.c.text)
            .on_mouse_down(
                MouseButton::Left,
                cx.listener(|this, _, _, cx| {
                    this.open_tile = None;
                    this.open_combo = None;
                    cx.notify();
                }),
            )
            .child(self.top_bar(ui, window, cx))
            .child(page)
            .into_any_element()
    }
}

fn count_media_items() -> usize {
    fn count_dir(dir: &std::path::Path, depth: u8) -> usize {
        let Ok(entries) = std::fs::read_dir(dir) else {
            return 0;
        };
        let mut total = 0usize;
        for entry in entries.flatten() {
            let path = entry.path();
            if path.is_dir() {
                if depth > 0 {
                    total += count_dir(&path, depth - 1);
                }
                continue;
            }
            let Some(ext) = path.extension().and_then(|e| e.to_str()) else {
                continue;
            };
            if matches!(
                ext.to_ascii_lowercase().as_str(),
                "mp4" | "mkv" | "mov" | "avi" | "webm" | "png" | "jpg" | "jpeg" | "webp"
            ) {
                total += 1;
            }
        }
        total
    }
    count_dir(&amberplay_core::paths::videos_root(), 2)
        + count_dir(&amberplay_core::paths::screenshots_dir(), 2)
}
