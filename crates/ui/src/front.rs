//! The main overlay menu, matched 1:1 to `runitback` / `gpu-screen-recorder-ui`
//! (1920x1080 reference coordinates, scaled by height / 1080, centred on x = 960).
//!
//! Includes ONLY AmberPlay's requested controls (no Broadcast LIVE / stream, no Performance):
//! - Centre 3-tile panel (460..1180, y 160..400): Instant Replay, Record, Screenshot
//! - Right panel (1220..1460, y 240..400): Gallery, Mic, Camera, Settings
//!
//! - **Panels:** black at 87 % (`alpha = 222`).
//! - **Hover:** solid black with a 3 px AmberPlay red (`#E53935`) outline.
//! - **Open tile:** solid black with a 3 px red bar on top, dropdown below as 44 px rows.
//! - **Text:** Segoe UI Bold 17.9 px titles/labels, regular 15.6 px statuses (grey 145),
//!   11.4 px hotkeys (grey 128).

use std::path::Path;

use amberplay_core::{EngineCommand, ScreenshotMode, paths};
use gpui_kit::prelude::FluentBuilder as _;
use gpui_kit::*;

use crate::app::{Overlay, Ui};
use crate::theme::{self, Icon, rgba8};

/// Where a text's cap height starts below its box top, as a fraction of the
/// font size, for Segoe UI with line height = font size.
const CAP_OFFSET: f32 = 0.214;

const PANEL_ALPHA: u8 = 222;
const STATUS_GREY: u8 = 145;
const HOTKEY_GREY: u8 = 128;
const BOLD: f32 = 17.9;
const STATUS: f32 = 15.6;
const HOTKEY: f32 = 11.4;
const MENU_TEXT: f32 = 15.6;

/// Dropdown owners: tiles 0..=2, microphone button 3.
const MIC: usize = 3;

/// Reference pixels -> logical pixels.
#[derive(Clone, Copy)]
pub struct Geo {
    k: f32,
    sf: f32,
    mid: f32,
}

impl Geo {
    pub fn new(ui: Ui, window: &Window) -> Self {
        let vp = window.viewport_size();
        let sf = ui.s.sf;
        Self { k: ui.s.h / 1080.0, sf, mid: f32::from(vp.width) * sf / 2.0 }
    }
    /// A length.
    pub fn l(&self, v: f32) -> Pixels {
        px((v * self.k).round() / self.sf)
    }
    /// An x coordinate of the reference (screen centre at 960).
    pub fn x(&self, v: f32) -> Pixels {
        px((self.mid + (v - 960.0) * self.k).round() / self.sf)
    }
    /// A y coordinate.
    pub fn y(&self, v: f32) -> Pixels {
        self.l(v)
    }
    pub fn font(&self, v: f32) -> Pixels {
        px(v * self.k / self.sf)
    }
}

/// Text whose cap height starts at `cap_top`; `x` is its left edge, or its
/// centre with `centred`.
#[allow(clippy::too_many_arguments)]
pub fn text(
    g: Geo,
    s: impl Into<SharedString>,
    x: f32,
    cap_top: f32,
    size: f32,
    bold: bool,
    color: Rgba,
    centred: bool,
) -> Div {
    // Segoe UI's cap sits slightly lower than the em-based estimate.
    let nudge = if size >= 17.0 {
        2.0
    } else if size >= 13.0 {
        1.0
    } else {
        0.0
    };
    let top = g.y(cap_top - CAP_OFFSET * size + nudge);
    let d = div()
        .absolute()
        .top(top)
        .h(g.font(size))
        .line_height(g.font(size))
        .text_size(g.font(size))
        .text_color(color)
        .whitespace_nowrap()
        .when(bold, |d| d.font_weight(FontWeight::BOLD));
    if centred {
        let shift = if bold { 1.0 } else { 0.0 };
        d.left(g.x(x + shift) - g.l(200.0))
            .w(g.l(400.0))
            .flex()
            .justify_center()
            .child(s.into())
    } else {
        d.left(g.x(x)).child(s.into())
    }
}

/// An SVG icon filling the reference box `(x0, y0)-(x1, y1)`.
pub fn svg_at(g: Geo, path: &'static str, x0: f32, y0: f32, x1: f32, y1: f32) -> Svg {
    svg()
        .path(path)
        .absolute()
        .left(g.x(x0))
        .top(g.y(y0))
        .w(g.l(x1 - x0 + 1.0))
        .h(g.l(y1 - y0 + 1.0))
        .text_color(gpui_kit::white())
}

fn grey(v: u8) -> Rgba {
    rgba8(v, v, v, 255)
}

struct Item {
    id: &'static str,
    label: &'static str,
    glyph: Option<Icon>,
    hotkey: String,
}

impl Overlay {
    pub fn front_page(&mut self, ui: Ui, window: &mut Window, cx: &mut Context<Self>) -> Div {
        let g = Geo::new(ui, window);
        let sc = self.cfg.read().shortcuts.clone();
        let mic_muted = self.cfg.read().audio.mic_muted || self.st.mic_muted;
        let st = self.st.clone();
        let hk = |h: Option<amberplay_core::hotkey::Hotkey>| {
            h.map(|k| k.to_string()).unwrap_or_default()
        };
        let white = theme::white();

        // Centred composition: 720 (3 tiles) + 40 (gap) + 240 (right panel) = 1000 px
        // Left edge = 960 - 500 = 460.
        let mut page = div()
            .absolute()
            .size_full()
            // Centre 3-tile panel backdrop.
            .child(
                div()
                    .absolute()
                    .left(g.x(460.0))
                    .top(g.y(160.0))
                    .w(g.l(720.0))
                    .h(g.l(240.0))
                    .bg(rgba8(0, 0, 0, PANEL_ALPHA)),
            )
            // Right panel backdrop (same y = 160..400 height as the 3 centre tiles).
            .child(
                div()
                    .absolute()
                    .left(g.x(1220.0))
                    .top(g.y(160.0))
                    .w(g.l(240.0))
                    .h(g.l(240.0))
                    .bg(rgba8(0, 0, 0, PANEL_ALPHA)),
            );

        // Centre: Instant Replay, Record, Screenshot.
        let replay_on = st.replay_running;
        let recording = st.recording;
        let paused = recording && st.recording_paused;
        let record_status = if !recording {
            "Not recording"
        } else if paused {
            "Paused"
        } else {
            "Recording"
        };
        let tiles = [
            ("Instant Replay", replay_on, if replay_on { "On" } else { "Off" }),
            ("Record", recording, record_status),
            ("Screenshot", false, "Capture"),
        ];
        for (i, (title, active, status)) in tiles.into_iter().enumerate() {
            let x0 = 460.0 + 240.0 * i as f32;
            let tile_cx = x0 + 120.0;
            let open = self.open_tile == Some(i);
            let color = if active { ui.c.tint } else { white };
            page = page
                .child(
                    self.cell(g, ui, ["t-replay", "t-record", "t-shot"][i], x0, 160.0, 240.0, 240.0, open)
                        .on_click(cx.listener(move |this, _, _, cx| {
                            this.open_tile = if this.open_tile == Some(i) { None } else { Some(i) };
                            cx.notify();
                        })),
                )
                .child(text(g, title, tile_cx, 185.0, BOLD, true, white, true))
                .child(match i {
                    0 => svg_at(g, "menu/replay.svg", 536.0, 225.0, 624.0, 333.0)
                        .text_color(color)
                        .into_any_element(),
                    1 => svg_at(g, "menu/record.svg", 777.0, 236.0, 874.0, 328.0)
                        .text_color(color)
                        .into_any_element(),
                    _ => svg_at(g, "menu/screenshot_tile.svg", 1014.0, 236.0, 1105.0, 327.0)
                        .text_color(color)
                        .into_any_element(),
                })
                .child(text(
                    g,
                    status,
                    tile_cx,
                    363.0,
                    STATUS,
                    active,
                    if active { ui.c.tint } else { grey(STATUS_GREY) },
                    true,
                ));
        }

        // Right column: taller Gallery (240x160) on top; Mic, Camera (off), Settings (3x 80x80) below.
        let videos = paths::videos_root();
        let mic_on = !mic_muted;
        let items_label = if self.gallery_count == 1 {
            "1 item".to_string()
        } else {
            format!("{} items", self.gallery_count)
        };
        page = page
            .child(
                self.cell(g, ui, "r-gallery", 1220.0, 160.0, 240.0, 160.0, false).on_click(
                    cx.listener(move |this, _, _, cx| {
                        open_folder(&videos);
                        this.hide(cx);
                    }),
                ),
            )
            .child(
                div()
                    .absolute()
                    .left(g.x(1220.0))
                    .top(g.y(320.0))
                    .w(g.l(240.0))
                    .h(px(1.0))
                    .bg(rgba8(40, 40, 40, 255)),
            )
            .child(
                self.cell(g, ui, "r-mic", 1220.0, 320.0, 80.0, 80.0, self.open_tile == Some(MIC))
                    .on_click(cx.listener(|this, _, _, cx| {
                        this.open_tile = if this.open_tile == Some(MIC) { None } else { Some(MIC) };
                        cx.notify();
                    })),
            )
            .child(self.cell(g, ui, "r-cam", 1300.0, 320.0, 80.0, 80.0, false))
            .child(
                self.cell(g, ui, "r-settings", 1380.0, 320.0, 80.0, 80.0, false).on_click(
                    cx.listener(|this, _, _, cx| this.open_settings(cx)),
                ),
            )
            .child(svg_at(g, "menu/gallery.svg", 1252.0, 212.0, 1307.0, 267.0))
            .child(text(g, "Gallery", 1324.0, 222.0, 22.0, true, white, false))
            .child(text(g, items_label, 1324.0, 249.0, 13.0, false, grey(STATUS_GREY), false))
            .child(
                svg_at(
                    g,
                    if mic_on { "menu/mic.svg" } else { "menu/mic-off.svg" },
                    1245.0,
                    340.0,
                    1274.0,
                    379.0,
                )
                .text_color(if mic_on { white } else { grey(STATUS_GREY) }),
            )
            .child(
                svg_at(g, "menu/camera-off.svg", 1320.0, 345.0, 1359.0, 374.0)
                    .text_color(grey(STATUS_GREY)),
            )
            .child(svg_at(g, "menu/gear.svg", 1400.0, 340.0, 1439.0, 379.0));

        // Open dropdown menu directly beneath the tile or mic button.
        if let Some(open) = self.open_tile {
            let (x0, items): (f32, Vec<Item>) = match open {
                0 if replay_on => (
                    460.0,
                    vec![
                        Item {
                            id: "replay_toggle",
                            label: "Turn off",
                            glyph: Some(Icon::stop),
                            hotkey: hk(sc.toggle_replay),
                        },
                        Item {
                            id: "replay_save",
                            label: "Save",
                            glyph: Some(Icon::save),
                            hotkey: hk(sc.save_replay),
                        },
                    ],
                ),
                0 => (
                    460.0,
                    vec![Item {
                        id: "replay_toggle",
                        label: "Turn on",
                        glyph: Some(Icon::play),
                        hotkey: hk(sc.toggle_replay),
                    }],
                ),
                1 if recording => (
                    700.0,
                    vec![
                        Item {
                            id: "rec_toggle",
                            label: "Stop and save",
                            glyph: Some(Icon::stop),
                            hotkey: hk(sc.toggle_recording),
                        },
                        Item {
                            id: "rec_pause",
                            label: if paused { "Resume" } else { "Pause" },
                            glyph: Some(if paused { Icon::play } else { Icon::pause }),
                            hotkey: hk(sc.pause_recording),
                        },
                    ],
                ),
                1 => (
                    700.0,
                    vec![Item {
                        id: "rec_toggle",
                        label: "Start",
                        glyph: Some(Icon::play),
                        hotkey: hk(sc.toggle_recording),
                    }],
                ),
                2 => (
                    940.0,
                    vec![
                        Item {
                            id: "shot_monitor",
                            label: "Full Screen",
                            glyph: None,
                            hotkey: hk(sc.screenshot_monitor),
                        },
                        Item {
                            id: "shot_window",
                            label: "Focused Window",
                            glyph: None,
                            hotkey: hk(sc.screenshot_window),
                        },
                    ],
                ),
                _ => (
                    1220.0,
                    vec![
                        Item {
                            id: "mic_on",
                            label: "Always on",
                            glyph: mic_on.then_some(Icon::play),
                            hotkey: String::new(),
                        },
                        Item {
                            id: "mic_off",
                            label: "Off",
                            glyph: (!mic_on).then_some(Icon::play),
                            hotkey: String::new(),
                        },
                    ],
                ),
            };
            page = page.child(self.menu(g, ui, open, x0, items, cx));
        }

        page
    }

    /// A cell that turns solid black with a 3 px red outline on hover (or
    /// top bar only when `held` on a 240 px tile).
    #[allow(clippy::too_many_arguments)]
    fn cell(
        &self,
        g: Geo,
        ui: Ui,
        id: &'static str,
        x0: f32,
        y0: f32,
        w: f32,
        h: f32,
        held: bool,
    ) -> Stateful<Div> {
        let tint = ui.c.tint;
        let tile = h == 240.0;
        div()
            .id(id)
            .absolute()
            .left(g.x(x0))
            .top(g.y(y0))
            .w(g.l(w))
            .h(g.l(h))
            .border(g.l(3.0))
            .border_color(transparent_black())
            .when(held && tile, |d| {
                d.bg(rgba8(0, 0, 0, 255)).child(
                    div()
                        .absolute()
                        .top(-g.l(3.0))
                        .left(-g.l(3.0))
                        .w(g.l(w))
                        .h(g.l(3.0))
                        .bg(tint),
                )
            })
            .when(held && !tile, |d| d.bg(rgba8(0, 0, 0, 255)).border_color(tint))
            .when(!held, |d| d.hover(move |s| s.bg(rgba8(0, 0, 0, 255)).border_color(tint)))
            .on_mouse_down(MouseButton::Left, |_, _, cx| cx.stop_propagation())
    }

    /// The dropdown menu under a tile: 44 px rows, glyph at 15 px, label at 41 px,
    /// hotkey ending 14 px from the right, hairline between rows.
    fn menu(
        &self,
        g: Geo,
        ui: Ui,
        owner: usize,
        x0: f32,
        items: Vec<Item>,
        cx: &mut Context<Self>,
    ) -> Div {
        let tint = ui.c.tint;
        let mut list = div()
            .absolute()
            .left(g.x(x0))
            .top(g.y(400.0))
            .w(g.l(240.0))
            .flex()
            .flex_col()
            .bg(rgba8(0, 0, 0, 255));
        for (i, item) in items.into_iter().enumerate() {
            let id = item.id;
            let b = g.l(3.0);
            let row = div()
                .id(("menu", owner * 10 + i))
                .relative()
                .w_full()
                .h(g.l(44.0))
                .border(b)
                .border_color(transparent_black())
                .hover(move |s| s.border_color(tint))
                .when(i > 0, |d| {
                    d.child(
                        div()
                            .absolute()
                            .top(-b)
                            .left(-b)
                            .w(g.l(240.0))
                            .h(px(1.0))
                            .bg(rgba8(40, 40, 40, 255)),
                    )
                })
                .when_some(item.glyph, |d, glyph| {
                    d.child(
                        div()
                            .absolute()
                            .left(g.l(15.0) - b)
                            .top_0()
                            .h_full()
                            .flex()
                            .items_center()
                            .child(theme::icon(glyph, g.l(14.0), theme::white())),
                    )
                })
                .child(
                    div()
                        .absolute()
                        .left(g.l(41.0) - b)
                        .top_0()
                        .h_full()
                        .flex()
                        .items_center()
                        .text_size(g.font(MENU_TEXT))
                        .text_color(ui.c.text)
                        .whitespace_nowrap()
                        .child(item.label),
                )
                .child(
                    div()
                        .absolute()
                        .right(g.l(14.0) - b)
                        .top_0()
                        .h_full()
                        .flex()
                        .items_center()
                        .text_size(g.font(HOTKEY))
                        .text_color(grey(HOTKEY_GREY + 32))
                        .child(item.hotkey),
                )
                .on_mouse_down(MouseButton::Left, |_, _, cx| cx.stop_propagation())
                .on_click(cx.listener(move |this, _, _, cx| this.menu_action(id, cx)));
            list = list.child(row);
        }
        list
    }

    pub(crate) fn menu_action(&mut self, id: &str, cx: &mut Context<Self>) {
        self.open_tile = None;
        match id {
            "replay_toggle" => {
                if self.st.replay_running {
                    self.send(EngineCommand::StopReplay);
                } else {
                    self.send(EngineCommand::StartReplay);
                }
            }
            "replay_save" => self.send(EngineCommand::SaveReplay { seconds: None }),
            "rec_toggle" => {
                if self.st.recording {
                    self.send(EngineCommand::StopRecording);
                } else {
                    self.send(EngineCommand::StartRecording { output: None });
                }
            }
            "rec_pause" => self.send(EngineCommand::TogglePause),
            "shot_monitor" => {
                self.hide(cx);
                self.send(EngineCommand::TakeScreenshot {
                    mode: ScreenshotMode::Monitor,
                    output: None,
                });
                return;
            }
            "shot_window" => {
                self.hide(cx);
                self.send(EngineCommand::TakeScreenshot {
                    mode: ScreenshotMode::FocusedWindow,
                    output: None,
                });
                return;
            }
            "mic_on" | "mic_off" => {
                let muted = id == "mic_off";
                {
                    let mut c = self.cfg.write();
                    c.audio.mic_muted = muted;
                    let _ = c.save();
                }
                self.send(EngineCommand::SetMicMuted(muted));
            }
            _ => {}
        }
        cx.notify();
    }
}

fn open_folder(dir: &Path) {
    let _ = std::fs::create_dir_all(dir);
    let _ = std::process::Command::new("explorer").arg(dir).spawn();
}
