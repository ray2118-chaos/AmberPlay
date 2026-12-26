//! Modular Settings UI shell using 1920x1080 reference coordinates scaled via `Geo`.
//!
//! Each category lives in its own submodule under `settings/`. The left floating card mirrors
//! the active submenu's icon and title, while the right button shows `Done` on Home or `Back`
//! inside any submenu.

mod audio;
mod general;
mod hud;
mod notifications;
mod recordings;
mod screenshots;
mod shortcuts;
mod video;
pub mod widgets;

pub use shortcuts::{mods_from_gpui, vk_from_key_name};

use gpui_kit::*;

use crate::app::{Overlay, Ui};
use crate::front::Geo;
use crate::theme::{self, FONT, rgba8};

#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub enum SettingsSection {
    HudLayout,
    Shortcuts,
    Recordings,
    VideoCapture,
    Audio,
    Screenshots,
    Notifications,
    General,
}

impl SettingsSection {
    pub fn meta(self) -> (&'static str, &'static str, f32, f32) {
        match self {
            SettingsSection::HudLayout => ("HUD layout", "menu/hud.svg", 96.0, 78.0),
            SettingsSection::Shortcuts => ("Keyboard shortcuts", "menu/keyboard.svg", 104.0, 64.0),
            SettingsSection::Recordings => ("Recordings", "menu/record.svg", 92.0, 88.0),
            SettingsSection::VideoCapture => ("Video capture", "menu/replay.svg", 82.0, 100.0),
            SettingsSection::Audio => ("Audio", "menu/audio.svg", 88.0, 88.0),
            SettingsSection::Screenshots => ("Screenshots", "menu/screenshot.svg", 88.0, 88.0),
            SettingsSection::Notifications => ("Notifications", "menu/bell.svg", 82.0, 94.0),
            SettingsSection::General => ("General", "menu/gear.svg", 96.0, 96.0),
        }
    }
}

struct Row {
    section: SettingsSection,
    label: &'static str,
    icon: &'static str,
    icon_w: f32,
    icon_h: f32,
}

const ROWS: &[Row] = &[
    Row { section: SettingsSection::HudLayout, label: "HUD layout", icon: "menu/hud.svg", icon_w: 28.0, icon_h: 23.0 },
    Row { section: SettingsSection::Shortcuts, label: "Keyboard shortcuts", icon: "menu/keyboard.svg", icon_w: 30.0, icon_h: 19.0 },
    Row { section: SettingsSection::Recordings, label: "Recordings", icon: "menu/record.svg", icon_w: 26.0, icon_h: 25.0 },
    Row { section: SettingsSection::VideoCapture, label: "Video capture", icon: "menu/replay.svg", icon_w: 22.0, icon_h: 27.0 },
    Row { section: SettingsSection::Audio, label: "Audio", icon: "menu/audio.svg", icon_w: 25.0, icon_h: 25.0 },
    Row { section: SettingsSection::Screenshots, label: "Screenshots", icon: "menu/screenshot.svg", icon_w: 25.0, icon_h: 25.0 },
    Row { section: SettingsSection::Notifications, label: "Notifications", icon: "menu/bell.svg", icon_w: 23.0, icon_h: 27.0 },
    Row { section: SettingsSection::General, label: "General", icon: "menu/gear.svg", icon_w: 26.0, icon_h: 26.0 },
];

impl Overlay {
    /// Applies a normalized slider fraction (`0.0..=1.0`) in memory for smooth dragging.
    pub fn apply_slider(&mut self, key: &'static str, t: f32, cx: &mut Context<Self>) {
        if matches!(key, "rp-len" | "vid-br" | "cqp-br") && (self.st.recording || self.st.replay_running) {
            return;
        }
        let t = t.clamp(0.0, 1.0);
        {
            let mut c = self.cfg.write();
            match key {
                "hud-x" => c.general.hud_x = t,
                "hud-y" => c.general.hud_y = t,
                "hud-size" => c.general.hud_size_px = (12.0 + t * (96.0 - 12.0)).round(),
                "cam-size" => {
                    let w = (120.0 + t * (520.0 - 120.0)).round();
                    c.general.camera_size_px = w;
                    self.camera.set_size(w as u32);
                }
                "rp-len" => c.video.replay_seconds = (5.0 + t * (1200.0 - 5.0)).round() as u32,
                "vid-br" => {
                    let mbps = (1.0 + t * (130.0 - 1.0)).round() as u32;
                    c.video.bitrate_kbps = mbps * 1000;
                    self.video_quality_custom = true;
                }
                "cqp-br" => {
                    c.video.cqp_quality = (1.0 + t * 99.0).round() as u32;
                    self.video_quality_custom = true;
                }
                "img-q" => c.image.quality = (1.0 + t * 99.0).round() as u8,
                "theme-r" | "theme-g" | "theme-b" => {
                    let mut rgb = theme::parse_hex_rgb(&c.general.accent_color);
                    let v = (t * 255.0).round() as u8;
                    match key {
                        "theme-r" => rgb[0] = v,
                        "theme-g" => rgb[1] = v,
                        _ => rgb[2] = v,
                    }
                    c.general.accent_color = format!("#{:02X}{:02X}{:02X}", rgb[0], rgb[1], rgb[2]);
                    self.camera.set_accent(rgb);
                    self.theme_custom = true;
                }
                _ => return,
            }
        }
        self.sync_hud();
        cx.notify();
    }

    pub fn settings_home_page(&mut self, ui: Ui, window: &mut Window, cx: &mut Context<Self>) -> Div {
        let g = Geo::new(ui, window);
        let accent = ui.c.tint;
        let white = theme::white();
        let active_section = self.selected_section;

        // Dynamic left floating card: shows "Settings" + gear on Home, or the active section's icon & title.
        let (card_title, card_icon, card_iw, card_ih) = match active_section {
            None => ("Settings", "menu/gear.svg", 96.0, 96.0),
            Some(sec) => sec.meta(),
        };
        let left_card = div()
            .absolute()
            .left(g.x(340.0))
            .top(g.y(160.0))
            .w(g.l(240.0))
            .h(g.l(240.0))
            .bg(rgba8(0, 0, 0, 255))
            .flex()
            .flex_col()
            .items_center()
            .pt(g.l(24.0))
            .on_mouse_down(MouseButton::Left, |_, _, cx| cx.stop_propagation())
            .child(
                div()
                    .px(g.l(10.0))
                    .text_size(g.font(17.9))
                    .font_weight(FontWeight::BOLD)
                    .text_color(white)
                    .whitespace_nowrap()
                    .child(card_title),
            )
            .child(
                div()
                    .flex_1()
                    .w_full()
                    .flex()
                    .items_center()
                    .justify_center()
                    .child(svg().path(card_icon).w(g.l(card_iw)).h(g.l(card_ih)).text_color(white)),
            );

        // Right button: red "Done" on Home, dark "Back" on any submenu.
        let right_btn = div()
            .id("settings-done")
            .absolute()
            .left(g.x(1340.0))
            .top(g.y(160.0))
            .w(g.l(240.0))
            .h(g.l(76.0))
            .bg(if active_section.is_some() { widgets::back_bg() } else { accent })
            .hover(move |s| {
                s.bg(if active_section.is_some() {
                    widgets::back_hover()
                } else {
                    theme::brighten(accent, 0.06)
                })
            })
            .flex()
            .items_center()
            .justify_center()
            .cursor_pointer()
            .text_size(g.font(18.0))
            .font_weight(FontWeight::BOLD)
            .text_color(white)
            .on_mouse_down(MouseButton::Left, |_, _, cx| cx.stop_propagation())
            .on_click(cx.listener(|this, _, _, cx| this.back(cx)))
            .child(if active_section.is_some() { "Back" } else { "Done" });

        let (heading, content_body) = match active_section {
            None => ("Home", self.home_list(g, ui, cx)),
            Some(SettingsSection::HudLayout) => ("HUD layout", self.sub_hud(g, ui, cx)),
            Some(SettingsSection::Shortcuts) => ("Keyboard shortcuts", self.sub_shortcuts(g, ui, cx)),
            Some(SettingsSection::Recordings) => ("Recordings", self.sub_recordings(g, ui, cx)),
            Some(SettingsSection::VideoCapture) => ("Video capture", self.sub_video(g, ui, cx)),
            Some(SettingsSection::Audio) => ("Audio", self.sub_audio(g, ui, cx)),
            Some(SettingsSection::Screenshots) => ("Screenshots", self.sub_screenshots(g, ui, cx)),
            Some(SettingsSection::Notifications) => ("Notifications", self.sub_notifications(g, ui, cx)),
            Some(SettingsSection::General) => ("General", self.sub_general(g, ui, cx)),
        };

        let locked = (self.st.recording || self.st.replay_running)
            && matches!(
                active_section,
                Some(SettingsSection::VideoCapture | SettingsSection::Recordings | SettingsSection::Audio)
            );
        let content_body = if locked {
            div()
                .w_full()
                .flex()
                .flex_col()
                .gap(g.l(14.0))
                .child(
                    div()
                        .w_full()
                        .px(g.l(14.0))
                        .py(g.l(10.0))
                        .bg(theme::with_alpha(accent, 38))
                        .border(px(1.0))
                        .border_color(accent)
                        .text_size(g.font(13.5))
                        .font_weight(FontWeight::BOLD)
                        .text_color(white)
                        .child("Turn off Instant Replay and Recording to change settings."),
                )
                .child(
                    div()
                        .relative()
                        .w_full()
                        .opacity(0.42)
                        .child(content_body)
                        .child(
                            div()
                                .id("settings-lock-blocker")
                                .absolute()
                                .inset_0()
                                .on_mouse_down(MouseButton::Left, |_, _, cx| cx.stop_propagation())
                                .on_click(|_, _, cx| cx.stop_propagation()),
                        ),
                )
        } else {
            content_body
        };

        let center_panel = div()
            .id("settings-home")
            .absolute()
            .left(g.x(620.0))
            .top(g.y(160.0))
            .w(g.l(680.0))
            .h(g.l(782.0))
            .bg(widgets::panel_bg())
            .font_family(FONT)
            .flex()
            .flex_col()
            .on_mouse_down(MouseButton::Left, cx.listener(|this, _, _, cx| {
                this.open_combo = None;
                cx.stop_propagation();
                cx.notify();
            }))
            .child(div().w_full().h(g.l(4.0)).flex_none().bg(accent))
            .child(
                div()
                    .w_full()
                    .flex_none()
                    .px(g.l(40.0))
                    .pt(g.l(28.0))
                    .pb(g.l(18.0))
                    .flex()
                    .items_center()
                    .justify_between()
                    .child(div().text_size(g.font(18.5)).font_weight(FontWeight::BOLD).text_color(white).child(heading)),
            )
            .child(
                div()
                    .id("settings-home-scroll")
                    .flex_1()
                    .min_h_0()
                    .overflow_y_scroll()
                    .track_scroll(&self.scroll)
                    .pl(g.l(40.0))
                    .pr(g.l(36.0))
                    .pb(g.l(28.0))
                    .child(content_body),
            );

        let mut root = div()
            .absolute()
            .size_full()
            .child(left_card)
            .child(center_panel)
            .child(right_btn);

        if let Some(slot) = self.editing_hotkey {
            root = root.child(self.hotkey_prompt(g, ui, slot));
        }
        root
    }

    fn home_list(&self, g: Geo, ui: Ui, cx: &mut Context<Self>) -> Div {
        let accent = ui.c.tint;
        let white = theme::white();
        let hover_b = g.l(3.0);
        let mut col = div().w_full().flex().flex_col().gap(g.l(10.0));
        for (i, row) in ROWS.iter().enumerate() {
            let sec = row.section;
            col = col.child(
                div()
                    .relative()
                    .w_full()
                    .h(g.l(60.0))
                    .flex_none()
                    .child(div().absolute().top_0().left_0().w_full().h_full().border(px(1.0)).border_color(widgets::row_border()))
                    .child(
                        div()
                            .id(("settings-row", i))
                            .relative()
                            .w_full()
                            .h_full()
                            .px(g.l(22.0))
                            .flex()
                            .items_center()
                            .gap(g.l(18.0))
                            .cursor_pointer()
                            .border(hover_b)
                            .border_color(rgba8(0, 0, 0, 0))
                            .hover(move |s| s.bg(widgets::row_hover_bg()).border_color(accent))
                            .on_mouse_down(MouseButton::Left, |_, _, cx| cx.stop_propagation())
                            .on_click(cx.listener(move |this, _, _, cx| this.open_settings_section(sec, cx)))
                            .child(
                                div()
                                    .w(g.l(32.0))
                                    .flex_none()
                                    .flex()
                                    .items_center()
                                    .justify_center()
                                    .child(svg().path(row.icon).w(g.l(row.icon_w)).h(g.l(row.icon_h)).text_color(white)),
                            )
                            .child(div().text_size(g.font(16.0)).text_color(white).whitespace_nowrap().child(row.label)),
                    ),
            );
        }
        col
    }
}
