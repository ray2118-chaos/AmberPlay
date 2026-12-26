//! Main full-screen overlay state, page navigation, hotkey capture, and show/hide lifecycle.
//!
//! When hidden, `render()` returns an empty element and the window is cloaked & hidden so idle
//! rendering costs 0% GPU. Cold pages are trimmed after hiding when no capture or replay is active.

use std::cell::RefCell;
use std::collections::HashMap;
use std::rc::Rc;
use std::sync::Arc;
use std::time::Duration;

use amberplay_core::config::Config;
use amberplay_core::hotkey::Hotkey;
use amberplay_core::{APP_NAME, EngineCommand, EngineStatus};
use amberplay_engine::win::audio;
use amberplay_engine::win::engine::Engine;
use gpui_kit::*;
use parking_lot::RwLock;

use crate::camera::Camera;
use crate::hotkeys::Hotkeys;
use crate::hud::{Hud, HudState};
use crate::notifications::Notifier;
use crate::settings::{SettingsSection, mods_from_gpui, vk_from_key_name};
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
    hud: Arc<Hud>,
    pub camera: Arc<Camera>,
    pub notifier: Notifier,
    pub page: Page,
    pub open_tile: Option<usize>,
    pub selected_section: Option<SettingsSection>,
    pub open_combo: Option<SharedString>,
    pub editing_hotkey: Option<&'static str>,
    pub shortcut_error: Option<String>,
    pub audio_apps: Vec<String>,
    pub startup_enabled: bool,
    pub video_quality_custom: bool,
    pub theme_custom: bool,
    pub active_slider: Option<&'static str>,
    pub slider_bounds: Rc<RefCell<HashMap<&'static str, (f32, f32)>>>,
    pub gallery_count: usize,
    /// Start timestamps and rotation direction (`+1.0` on, `-1.0` off) for `[Replay, Record, Screenshot]`.
    pub tile_anim: [Option<std::time::Instant>; 3],
    pub tile_dir: [f32; 3],
    pub anim_running: bool,
    pub scroll: ScrollHandle,
    focus: FocusHandle,
    hwnd: isize,
    pub visible: bool,
    reveal: Option<((i32, i32), std::time::Instant)>,
    focus_back: isize,
}

impl Overlay {
    #[allow(clippy::too_many_arguments)]
    pub fn new(
        cfg: Arc<RwLock<Config>>,
        engine: Rc<RefCell<Option<Engine>>>,
        hotkeys: Arc<Hotkeys>,
        hud: Arc<Hud>,
        camera: Arc<Camera>,
        notifier: Notifier,
        show: bool,
        window: &mut Window,
        cx: &mut Context<Self>,
    ) -> Self {
        let hwnd = crate::window_handle(window);
        crate::prepare_overlay_window(hwnd);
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
            hud,
            camera,
            notifier,
            page: Page::Front,
            open_tile: None,
            selected_section: None,
            open_combo: None,
            editing_hotkey: None,
            shortcut_error: None,
            audio_apps: Vec::new(),
            startup_enabled: crate::startup::enabled(),
            video_quality_custom: false,
            theme_custom: false,
            active_slider: None,
            slider_bounds: Rc::new(RefCell::new(HashMap::new())),
            gallery_count: 0,
            tile_anim: [None; 3],
            tile_dir: [1.0; 3],
            anim_running: false,
            scroll: ScrollHandle::new(),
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
        let accent = theme::accent_from_hex(&self.cfg.read().general.accent_color);
        Ui {
            s: Scale::new(window),
            c: theme::colors(accent),
        }
    }

    pub fn send(&self, cmd: EngineCommand) {
        if let Some(ref e) = *self.engine.borrow() {
            e.send(cmd);
        }
    }

    /// Applies a config mutation atomically, saves `config.json`, updates hotkeys/HUD/capture
    /// exclusion flags, and pushes the new snapshot to the background engine.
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
            let rect = self.visible.then(crate::focused_monitor_rect);
            self.camera.set_capture_hidden(snapshot.general.hide_ui_from_capture);
            crate::set_capture_hidden_and_realign(self.hwnd, snapshot.general.hide_ui_from_capture, rect);
        }
        if hk_changed && self.editing_hotkey.is_none() {
            self.hotkeys.apply(&snapshot.shortcuts, self.visible);
        }
        self.camera.set_corner(snapshot.general.camera_corner);
        self.camera.set_accent(theme::parse_hex_rgb(&snapshot.general.accent_color));
        self.hud.sync(HudState::from_cfg_status(&snapshot, &self.st, self.camera.is_on()));
        self.send(EngineCommand::UpdateConfig(Box::new(snapshot)));
        cx.notify();
    }

    pub fn sync_hud(&self) {
        self.hud.sync(HudState::from_cfg_status(&self.cfg.read(), &self.st, self.camera.is_on()));
    }

    pub fn take_region_screenshot(&self) {
        let rgb = crate::theme::parse_hex_rgb(&self.cfg.read().general.accent_color);
        let engine = self.engine.clone();
        // Send through a lightweight channel? Engine::send is cheap, capture the sender via main thread
        // by storing a copy of `cmd` inside the picker thread? Engine is Rc, so trigger via global sender.
        let _ = engine;
        crate::trigger_region_screenshot(rgb);
    }

    /// Opens a native Windows folder dialog on a background thread and applies the chosen path.
    pub fn pick_folder(
        &mut self,
        title: &'static str,
        initial: std::path::PathBuf,
        apply: impl FnOnce(&mut Config, std::path::PathBuf) + Send + 'static,
        cx: &mut Context<Self>,
    ) {
        let owner = self.hwnd;
        let task = cx
            .background_executor()
            .spawn(async move { crate::folder_picker::pick_folder_blocking(owner, Some(&initial), title) });
        cx.spawn(async move |this, cx| {
            let Some(picked) = task.await else {
                return;
            };
            let _ = this.update(cx, |this, cx| {
                this.edit(cx, |c| apply(c, picked));
            });
        })
        .detach();
    }

    pub fn commit_config(&mut self) {
        let snapshot = {
            let mut c = self.cfg.write();
            c.sanitize();
            let _ = c.save();
            c.clone()
        };
        self.send(EngineCommand::UpdateConfig(Box::new(snapshot)));
    }

    pub fn open_settings(&mut self, cx: &mut Context<Self>) {
        self.page = Page::Settings;
        self.open_tile = None;
        self.selected_section = None;
        self.open_combo = None;
        self.active_slider = None;
        self.editing_hotkey = None;
        self.shortcut_error = None;
        self.startup_enabled = crate::startup::enabled();
        self.scroll = ScrollHandle::new();
        cx.notify();
    }

    /// Opens Settings directly into a specific submenu (used by tile dropdown "Settings" entries).
    pub fn open_settings_at(&mut self, section: SettingsSection, cx: &mut Context<Self>) {
        self.page = Page::Settings;
        self.open_tile = None;
        self.active_slider = None;
        self.open_settings_section(section, cx);
    }

    pub fn open_settings_section(&mut self, section: SettingsSection, cx: &mut Context<Self>) {
        self.selected_section = Some(section);
        self.open_combo = None;
        self.active_slider = None;
        self.editing_hotkey = None;
        self.shortcut_error = None;
        self.scroll = ScrollHandle::new();
        if section == SettingsSection::Audio {
            self.refresh_audio(cx);
        } else if section == SettingsSection::General {
            self.startup_enabled = crate::startup::enabled();
        }
        cx.notify();
    }

    pub fn refresh_audio(&mut self, cx: &mut Context<Self>) {
        let task = cx.background_executor().spawn(async {
            audio::list_audio_apps()
                .into_iter()
                .map(|(_, exe)| exe)
                .collect::<Vec<_>>()
        });
        cx.spawn(async move |this, cx| {
            let apps = task.await;
            let _ = this.update(cx, |this, cx| {
                this.audio_apps = apps;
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
                            self.shortcut_error = res.err();
                            self.end_hotkey_capture();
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

    /// Reveals the borderless overlay across the focused monitor and activates overlay hotkeys.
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
        self.selected_section = None;
        self.open_combo = None;
        self.active_slider = None;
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

    /// Cloaks and hides the overlay, restores previous foreground focus, and trims idle RAM.
    pub fn hide(&mut self, cx: &mut Context<Self>) {
        self.open_tile = None;
        self.selected_section = None;
        self.open_combo = None;
        self.active_slider = None;
        self.editing_hotkey = None;
        self.shortcut_error = None;
        self.reveal = None;
        // Stop any running tile icon animations immediately when the overlay closes.
        self.tile_anim = [None; 3];
        self.anim_running = false;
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

    /// Closes the innermost open prompt, dropdown, submenu, or overlay page in order.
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
            if self.selected_section.is_some() {
                self.selected_section = None;
                self.scroll = ScrollHandle::new();
            } else {
                self.page = Page::Front;
                self.gallery_count = count_media_items();
            }
            cx.notify();
        } else {
            self.hide(cx);
        }
    }

    /// Starts a one-shot rotation animation on tile `0` (Replay 180°), `1` (Record 360°),
    /// or `2` (Screenshot 90°). `dir` is `1.0` (clockwise / on) or `-1.0` (counter-clockwise / off).
    /// Stops automatically when finished or when the overlay closes.
    pub fn trigger_tile_anim(&mut self, tile: usize, dir: f32, cx: &mut Context<Self>) {
        if !self.visible || tile >= 3 {
            return;
        }
        self.tile_anim[tile] = Some(std::time::Instant::now());
        self.tile_dir[tile] = dir;
        if self.anim_running {
            cx.notify();
            return;
        }
        self.anim_running = true;
        cx.spawn(async move |this, cx| {
            loop {
                cx.background_executor().timer(Duration::from_millis(16)).await;
                let keep_going = this
                    .update(cx, |this, cx| {
                        if !this.visible {
                            this.tile_anim = [None; 3];
                            this.anim_running = false;
                            return false;
                        }
                        let durations = [0.55f32, 0.70f32, 0.45f32];
                        let mut any_active = false;
                        for (slot, dur) in this.tile_anim.iter_mut().zip(durations) {
                            if let Some(t0) = *slot {
                                if t0.elapsed().as_secs_f32() >= dur {
                                    *slot = None;
                                } else {
                                    any_active = true;
                                }
                            }
                        }
                        cx.notify();
                        if !any_active {
                            this.anim_running = false;
                        }
                        any_active
                    })
                    .unwrap_or(false);
                if !keep_going {
                    break;
                }
            }
        })
        .detach();
    }

    pub fn sync_status(&mut self, st: EngineStatus, window: &Window, cx: &mut Context<Self>) {
        let replay_changed = self.st.replay_running != st.replay_running;
        let rec_changed = self.st.recording != st.recording;
        let replay_on = st.replay_running;
        let rec_on = st.recording;
        self.st = st;
        if !self.visible {
            return;
        }
        if replay_changed && self.tile_anim[0].is_none() {
            self.trigger_tile_anim(0, if replay_on { 1.0 } else { -1.0 }, cx);
        }
        if rec_changed && self.tile_anim[1].is_none() {
            self.trigger_tile_anim(1, if rec_on { 1.0 } else { -1.0 }, cx);
        }
        self.try_reveal(window, cx);
        cx.notify();
    }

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
        div()
            .absolute()
            .top_0()
            .left_0()
            .w_full()
            .h(g.l(80.0))
            .bg(rgba8(0, 0, 0, 235))
            .child(text(g, APP_NAME, 960.0, 30.0, 31.9, true, ui.c.text, true))
            .child(svg_at(g, "menu/close.svg", 1872.0, 32.0, 1887.0, 47.0))
            .child(close)
    }
}

impl Render for Overlay {
    fn render(&mut self, window: &mut Window, cx: &mut Context<Self>) -> impl IntoElement {
        if !self.visible {
            return div().into_any_element();
        }
        self.try_reveal(window, cx);
        let ui = self.ui(window);
        let page = match self.page {
            Page::Front => self.front_page(ui, window, cx).into_any_element(),
            Page::Settings => self.settings_home_page(ui, window, cx).into_any_element(),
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
            .on_mouse_move(cx.listener(|this, ev: &MouseMoveEvent, _, cx| {
                if let Some(key) = this.active_slider {
                    let bounds = this.slider_bounds.borrow().get(key).copied();
                    if let Some((left, width)) = bounds {
                        let frac = (f32::from(ev.position.x) - left) / width.max(1.0);
                        this.apply_slider(key, frac, cx);
                    }
                }
            }))
            .on_mouse_up(
                MouseButton::Left,
                cx.listener(|this, _, _, cx| {
                    if this.active_slider.take().is_some() {
                        this.commit_config();
                        cx.notify();
                    }
                }),
            )
            .on_mouse_up_out(
                MouseButton::Left,
                cx.listener(|this, _, _, cx| {
                    if this.active_slider.take().is_some() {
                        this.commit_config();
                        cx.notify();
                    }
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
    // Avoid double-counting Screenshots when it sits inside Videos\AmberPlay (the default layout).
    let root = amberplay_core::paths::videos_root();
    let shots = amberplay_core::paths::screenshots_dir();
    let mut total = count_dir(&root, 2);
    if !shots.starts_with(&root) {
        total += count_dir(&shots, 2);
    }
    total
}
