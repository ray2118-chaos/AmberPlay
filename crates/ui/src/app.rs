//! AmberPlay overlay window shell (adapted from `runitback/crates/ui/src/app.rs`, GPL-3.0-only).
//!
//! Improvements over `runitback`:
//! - Skips rendering completely while hidden (returns empty `div()`, never calls `cx.notify()`).
//! - No 4 Hz `FindWindowExW` `hide_strays()` polling loop.
//! - Cached tray icon instances.
//! - `Esc` bound ONLY while the overlay is open.

use std::sync::Arc;
use std::time::Duration;

use amberplay_core::config::Config;
use amberplay_core::{APP_NAME, EngineCommand, EngineStatus};
use amberplay_engine::win::engine::Engine;
use gpui_kit::*;
use parking_lot::RwLock;

use crate::hotkeys::Hotkeys;
use crate::theme::{self, Colors, FONT, Scale, rgba8};
use crate::tray::{Tray, TrayAction};

#[derive(Clone, Copy)]
pub struct Ui {
    pub s: Scale,
    pub c: Colors,
}

pub struct Overlay {
    pub cfg: Arc<RwLock<Config>>,
    pub st: EngineStatus,
    engine: Option<Engine>,
    hotkeys: Arc<Hotkeys>,
    pub open_tile: Option<usize>,
    pub gallery_count: usize,
    focus: FocusHandle,
    hwnd: isize,
    pub visible: bool,
    /// Shown while cloaked: uncloak once GPUI has drawn a frame matching the monitor size.
    reveal: Option<((i32, i32), std::time::Instant)>,
    focus_back: isize,
    tray: Option<Tray>,
}

impl Overlay {
    #[allow(clippy::too_many_arguments)]
    pub fn new(
        cfg: Arc<RwLock<Config>>,
        engine: Engine,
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
        let tray = Tray::new().ok();
        crate::apply_theme(window, cx);

        // Lightweight event/tray loop: NEVER calls cx.notify() while hidden.
        cx.spawn_in(window, async move |this, cx| {
            loop {
                cx.background_executor().timer(Duration::from_millis(250)).await;
                if this.update_in(cx, |this, window, cx| this.tick(window, cx)).is_err() {
                    break;
                }
            }
        })
        .detach();

        let st = engine.status();
        let mut me = Self {
            cfg,
            st,
            engine: Some(engine),
            hotkeys,
            open_tile: None,
            gallery_count: 0,
            focus: cx.focus_handle(),
            hwnd,
            visible: false,
            reveal: None,
            focus_back: 0,
            tray,
        };
        if let Some(t) = me.tray.as_mut() {
            t.sync(&me.st, false);
        }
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
        if let Some(ref e) = self.engine {
            e.send(cmd);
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

        self.open_tile = None;
        self.gallery_count = count_media_items();
        self.visible = true;
        if let Some(ref e) = self.engine {
            self.st = e.status();
        }
        if let Some(t) = self.tray.as_mut() {
            t.sync(&self.st, true);
        }
        self.hotkeys.apply(&self.cfg.read().shortcuts, true);
        window.focus(&self.focus, cx);
        cx.notify();
    }

    pub fn hide(&mut self, cx: &mut Context<Self>) {
        self.open_tile = None;
        self.reveal = None;
        crate::set_cloak(self.hwnd, true);
        crate::show_window(self.hwnd, false);
        crate::give_focus_back(std::mem::take(&mut self.focus_back));
        self.visible = false;
        if let Some(t) = self.tray.as_mut() {
            t.sync(&self.st, false);
        }
        self.hotkeys.apply(&self.cfg.read().shortcuts, false);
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
        if self.open_tile.take().is_some() {
            cx.notify();
        } else {
            self.hide(cx);
        }
    }

    /// Uncloaks the overlay once GPUI draws a frame at the monitor's exact size
    /// (or after the 1 s safety deadline).
    fn try_reveal(&mut self, window: &Window, cx: &mut Context<Self>) {
        let Some((size, deadline)) = self.reveal else { return };
        let (s, f) = (window.viewport_size(), window.scale_factor());
        let drawn = ((f32::from(s.width) * f).round() as i32, (f32::from(s.height) * f).round() as i32);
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

    fn tick(&mut self, window: &mut Window, cx: &mut Context<Self>) {
        let actions = self.tray.as_ref().map(|t| t.actions()).unwrap_or_default();
        for a in actions {
            match a {
                TrayAction::ShowHide => self.toggle(window, cx),
                TrayAction::Quit => {
                    if let Some(e) = self.engine.take() {
                        e.shutdown();
                    }
                    cx.quit();
                    return;
                }
            }
        }
        if let Some(ref e) = self.engine {
            while e.events.try_recv().is_ok() {}
            self.st = e.status();
        }
        if let Some(t) = self.tray.as_mut() {
            t.sync(&self.st, self.visible);
        }
        if !self.visible {
            return;
        }
        self.try_reveal(window, cx);
        cx.notify();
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
        // Skip rendering completely when hidden.
        if !self.visible {
            return div().into_any_element();
        }
        self.try_reveal(window, cx);
        let ui = self.ui(window);
        let page = self.front_page(ui, window, cx);
        div()
            .id("overlay")
            .size_full()
            .relative()
            .track_focus(&self.focus)
            .on_key_down(cx.listener(|this, ev: &KeyDownEvent, _, cx| {
                if ev.keystroke.key == "escape" {
                    this.back(cx);
                }
            }))
            .bg(rgba8(0, 0, 0, 128))
            .font_family(FONT)
            .text_color(ui.c.text)
            .on_mouse_down(
                MouseButton::Left,
                cx.listener(|this, _, _, cx| {
                    this.open_tile = None;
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
