//! Main full-screen overlay menu using 1920x1080 reference coordinates scaled dynamically
//! by `height / 1080` and centered horizontally so layout stays proportional on 720p, 1080p,
//! 1440p, 4K, and ultrawide displays.
//!
//! Layout:
//! - Centre 3-tile panel (460..1180, y 160..400): Instant Replay, Record, Screenshot.
//! - Right panel (1220..1460, y 160..400): Gallery (160..320) + Mic / Camera / Settings (320..400).
//! - Open tiles display a 3 px accent bar on top with 44 px action rows directly below (y = 400).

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

/// Dropdown owners: tiles 0..=2, microphone button 3, camera button 4.
const MIC: usize = 3;
const CAM: usize = 4;

fn fmt_hms(d: std::time::Duration) -> String {
    let total = d.as_secs();
    format!("{:02}:{:02}:{:02}", total / 3600, (total % 3600) / 60, total % 60)
}

/// Smooth cubic ease-in-out rotation angle (in radians) for tile `0` (180°), `1` (360°), `2` (90°).
fn tile_rotation(start: Option<std::time::Instant>, dir: f32, tile: usize) -> f32 {
    let Some(t0) = start else {
        return 0.0;
    };
    let (dur, target_rad) = match tile {
        0 => (0.55f32, std::f32::consts::PI),           // Replay: arrows swap top <-> bottom (180°)
        1 => (0.70f32, std::f32::consts::TAU),          // Record: full 360° ring spin
        _ => (0.45f32, std::f32::consts::FRAC_PI_2),    // Screenshot: 4 arcs advance 90°
    };
    let t = (t0.elapsed().as_secs_f32() / dur).clamp(0.0, 1.0);
    let eased = if t < 0.5 {
        4.0 * t * t * t
    } else {
        1.0 - (-2.0 * t + 2.0).powi(3) / 2.0
    };
    eased * target_rad * dir
}

fn fmt_replay_status(secs: u32) -> String {
    if secs % 60 == 0 {
        format!("On • {} min", secs / 60)
    } else if secs >= 60 {
        format!("On • {}m {}s", secs / 60, secs % 60)
    } else {
        format!("On • {secs} sec")
    }
}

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
    label: String,
    glyph: Option<Icon>,
    hotkey: String,
}

fn fmt_replay_len(secs: u32) -> String {
    if secs % 60 == 0 {
        format!("{}m", secs / 60)
    } else if secs >= 60 {
        format!("{}m {}s", secs / 60, secs % 60)
    } else {
        format!("{secs}s")
    }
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
        let replay_secs = self.cfg.read().video.replay_seconds;
        let recording = st.recording;
        let paused = recording && st.recording_paused;
        let elapsed_str = fmt_hms(st.recording_elapsed);
        let replay_status = if replay_on {
            fmt_replay_status(replay_secs)
        } else {
            "Off".into()
        };
        let record_status = if !recording {
            "Not recording".into()
        } else if paused {
            format!("Paused • {elapsed_str}")
        } else {
            format!("Recording • {elapsed_str}")
        };
        let tiles = [
            ("Instant Replay", replay_on, replay_status),
            ("Record", recording, record_status),
            ("Screenshot", false, "Capture".into()),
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
                            let opening = this.open_tile != Some(i);
                            this.open_tile = if opening { Some(i) } else { None };
                            if i == 2 && opening {
                                this.trigger_tile_anim(2, 1.0, cx);
                            }
                            cx.notify();
                        })),
                )
                .child(text(g, title, tile_cx, 185.0, BOLD, true, white, true))
                .child({
                    let rot = tile_rotation(self.tile_anim[i], self.tile_dir[i], i);
                    let icon = match i {
                        0 => svg_at(g, "menu/replay.svg", 536.0, 225.0, 624.0, 333.0),
                        1 => svg_at(g, "menu/record_spin.svg", 773.0, 230.0, 876.0, 333.0),
                        _ => svg_at(g, "menu/screenshot_tile.svg", 1014.0, 236.0, 1105.0, 327.0),
                    };
                    icon.text_color(color)
                        .with_transformation(Transformation::rotate(radians(rot)))
                        .into_any_element()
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

        // Right column: taller Gallery (240x160) on top; Mic, Camera, Settings (3x 80x80) below.
        let videos = paths::videos_root();
        let mic_on = !mic_muted;
        let cam_on = self.camera.is_on();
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
            .child(
                self.cell(g, ui, "r-cam", 1300.0, 320.0, 80.0, 80.0, self.open_tile == Some(CAM))
                    .on_click(cx.listener(|this, _, _, cx| {
                        this.open_tile = if this.open_tile == Some(CAM) { None } else { Some(CAM) };
                        cx.notify();
                    })),
            )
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
                svg_at(
                    g,
                    if cam_on { "menu/camera.svg" } else { "menu/camera-off.svg" },
                    1320.0,
                    345.0,
                    1359.0,
                    374.0,
                )
                .text_color(if cam_on { white } else { grey(STATUS_GREY) }),
            )
            .child(svg_at(g, "menu/gear.svg", 1400.0, 340.0, 1439.0, 379.0));

        // Open dropdown menu directly beneath the tile or mic button.
        if let Some(open) = self.open_tile {
            let replay_secs = self.cfg.read().video.replay_seconds;
            let (x0, items): (f32, Vec<Item>) = match open {
                0 if replay_on => {
                    let mut rows = vec![Item {
                        id: "replay_toggle",
                        label: "Turn off".into(),
                        glyph: Some(Icon::stop),
                        hotkey: hk(sc.toggle_replay),
                    }];
                    // Offer "Save 1m" separately only when the configured replay length is longer than 1 min.
                    if replay_secs > 60 {
                        rows.push(Item {
                            id: "replay_save_1m",
                            label: "Save 1m".into(),
                            glyph: Some(Icon::save),
                            hotkey: hk(sc.save_replay_1min),
                        });
                    }
                    rows.push(Item {
                        id: "replay_save",
                        label: format!("Save {}", fmt_replay_len(replay_secs)),
                        glyph: Some(Icon::save),
                        hotkey: hk(sc.save_replay),
                    });
                    rows.push(Item {
                        id: "replay_settings",
                        label: "Settings".into(),
                        glyph: None,
                        hotkey: String::new(),
                    });
                    (460.0, rows)
                }
                0 => (
                    460.0,
                    vec![
                        Item {
                            id: "replay_toggle",
                            label: "Turn on".into(),
                            glyph: Some(Icon::play),
                            hotkey: hk(sc.toggle_replay),
                        },
                        Item {
                            id: "replay_settings",
                            label: "Settings".into(),
                            glyph: None,
                            hotkey: String::new(),
                        },
                    ],
                ),
                1 if recording => (
                    700.0,
                    vec![
                        Item {
                            id: "rec_toggle",
                            label: "Stop and save".into(),
                            glyph: Some(Icon::stop),
                            hotkey: hk(sc.toggle_recording),
                        },
                        Item {
                            id: "rec_pause",
                            label: if paused { "Resume".into() } else { "Pause".into() },
                            glyph: Some(if paused { Icon::play } else { Icon::pause }),
                            hotkey: hk(sc.pause_recording),
                        },
                        Item {
                            id: "rec_settings",
                            label: "Settings".into(),
                            glyph: None,
                            hotkey: String::new(),
                        },
                    ],
                ),
                1 => (
                    700.0,
                    vec![
                        Item {
                            id: "rec_toggle",
                            label: "Start".into(),
                            glyph: Some(Icon::play),
                            hotkey: hk(sc.toggle_recording),
                        },
                        Item {
                            id: "rec_settings",
                            label: "Settings".into(),
                            glyph: None,
                            hotkey: String::new(),
                        },
                    ],
                ),
                2 => (
                    940.0,
                    vec![
                        Item {
                            id: "shot_monitor",
                            label: "Full Screen".into(),
                            glyph: None,
                            hotkey: hk(sc.screenshot_monitor),
                        },
                        Item {
                            id: "shot_region",
                            label: "Select Region".into(),
                            glyph: None,
                            hotkey: hk(sc.screenshot_window),
                        },
                        Item {
                            id: "shot_settings",
                            label: "Settings".into(),
                            glyph: None,
                            hotkey: String::new(),
                        },
                    ],
                ),
                CAM => (
                    1220.0,
                    vec![
                        Item {
                            id: "cam_on",
                            label: "On".into(),
                            glyph: cam_on.then_some(Icon::play),
                            hotkey: String::new(),
                        },
                        Item {
                            id: "cam_off",
                            label: "Off".into(),
                            glyph: (!cam_on).then_some(Icon::play),
                            hotkey: String::new(),
                        },
                    ],
                ),
                _ => (
                    1220.0,
                    vec![
                        Item {
                            id: "mic_on",
                            label: "Always on".into(),
                            glyph: mic_on.then_some(Icon::play),
                            hotkey: String::new(),
                        },
                        Item {
                            id: "mic_off",
                            label: "Off".into(),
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
                    self.trigger_tile_anim(0, -1.0, cx);
                    self.send(EngineCommand::StopReplay);
                } else {
                    self.trigger_tile_anim(0, 1.0, cx);
                    self.send(EngineCommand::StartReplay);
                }
            }
            "replay_save_1m" => self.send(EngineCommand::SaveReplay { seconds: Some(60) }),
            "replay_save" => self.send(EngineCommand::SaveReplay { seconds: None }),
            "replay_settings" => {
                self.open_settings_at(crate::settings::SettingsSection::VideoCapture, cx);
                return;
            }
            "rec_toggle" => {
                if self.st.recording {
                    self.trigger_tile_anim(1, -1.0, cx);
                    self.send(EngineCommand::StopRecording);
                } else {
                    self.trigger_tile_anim(1, 1.0, cx);
                    self.send(EngineCommand::StartRecording { output: None });
                }
            }
            "rec_pause" => self.send(EngineCommand::TogglePause),
            "rec_settings" => {
                self.open_settings_at(crate::settings::SettingsSection::Recordings, cx);
                return;
            }
            "shot_monitor" => {
                self.hide(cx);
                self.send(EngineCommand::TakeScreenshot {
                    mode: ScreenshotMode::Monitor,
                    output: None,
                });
                return;
            }
            "shot_region" => {
                self.hide(cx);
                self.take_region_screenshot();
                return;
            }
            "shot_settings" => {
                self.open_settings_at(crate::settings::SettingsSection::Screenshots, cx);
                return;
            }
            "cam_on" | "cam_off" => {
                let on = id == "cam_on";
                let (hide, cam_w, cam_corner, cam_accent) = {
                    let c = self.cfg.read();
                    (
                        c.general.hide_ui_from_capture,
                        c.general.camera_size_px.round() as u32,
                        c.general.camera_corner,
                        theme::parse_hex_rgb(&c.general.accent_color),
                    )
                };
                self.camera.set_capture_hidden(hide);
                self.camera.set_size(cam_w);
                self.camera.set_corner(cam_corner);
                self.camera.set_accent(cam_accent);
                self.camera.set_on(on, self.notifier.clone());
                self.sync_hud();
            }
            "mic_on" | "mic_off" => {
                let muted = id == "mic_off";
                let show_n = {
                    let mut c = self.cfg.write();
                    c.audio.mic_muted = muted;
                    let _ = c.save();
                    c.general.show_notifications && c.general.notify_mic_toggled
                };
                self.send(EngineCommand::SetMicMuted(muted));
                if show_n {
                    self.notifier.show(
                        if muted {
                            crate::notifications::Notice::MicMuted
                        } else {
                            crate::notifications::Notice::MicUnmuted
                        },
                        0,
                    );
                }
                self.sync_hud();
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
