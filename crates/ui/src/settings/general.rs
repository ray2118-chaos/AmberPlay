//! General submenu (startup, capture exclusion, theme color, replay behavior, config folder, reset).

use std::rc::Rc;

use amberplay_core::config::Config;
use amberplay_core::paths;
use gpui_kit::prelude::FluentBuilder as _;
use gpui_kit::*;

use crate::app::{Overlay, Ui};
use crate::front::Geo;
use crate::settings::widgets;
use crate::theme::{self, rgba8};

impl Overlay {
    pub(super) fn sub_general(&self, g: Geo, ui: Ui, cx: &mut Context<Self>) -> Div {
        let gen = self.cfg.read().general.clone();
        let vid = self.cfg.read().video.clone();
        let hex = gen.accent_color.to_ascii_uppercase();
        let rgb = theme::parse_hex_rgb(&hex);
        let theme_id = if self.theme_custom {
            "custom"
        } else {
            match hex.as_str() {
                "#E53935" => "red",
                "#76B900" => "green",
                "#2196F3" => "blue",
                _ => "custom",
            }
        };

        div()
            .w_full()
            .flex()
            .flex_col()
            .gap(g.l(8.0))
            .child(self.toggle_row(g, ui, "g-win", "Start with Windows", self.startup_enabled, |this, cx| {
                let target = !this.startup_enabled;
                if crate::startup::set_enabled(target).is_ok() {
                    this.startup_enabled = target;
                    this.edit(cx, |c| c.general.start_with_windows = target);
                }
            }, cx))
            .child(self.toggle_row(g, ui, "g-hide", "Hide overlay from capture", gen.hide_ui_from_capture, |this, cx| {
                this.edit(cx, |c| c.general.hide_ui_from_capture = !c.general.hide_ui_from_capture);
            }, cx))
            .child(self.toggle_row(g, ui, "g-rpauto", "Auto-start replay", vid.auto_start_replay_on_launch, |this, cx| {
                this.edit(cx, |c| c.video.auto_start_replay_on_launch = !c.video.auto_start_replay_on_launch);
            }, cx))
            .child(self.toggle_row(g, ui, "g-ac", "Replay only on AC power", vid.replay_only_on_ac_power, |this, cx| {
                this.edit(cx, |c| c.video.replay_only_on_ac_power = !c.video.replay_only_on_ac_power);
            }, cx))
            .child(self.toggle_row(g, ui, "g-rpr", "Restart replay after save", vid.restart_replay_on_save, |this, cx| {
                this.edit(cx, |c| c.video.restart_replay_on_save = !c.video.restart_replay_on_save);
            }, cx))
            // Theme color dropdown + optional live RGB custom picker.
            .child(
                div()
                    .w_full()
                    .pt(g.l(8.0))
                    .flex()
                    .flex_col()
                    .child(self.field_label(g, "Theme color:"))
                    .child(
                        div()
                            .w_full()
                            .flex()
                            .items_center()
                            .gap(g.l(10.0))
                            .child(
                                div()
                                    .w(g.l(32.0))
                                    .h(g.l(32.0))
                                    .flex_none()
                                    .bg(ui.c.tint)
                                    .border(px(1.0))
                                    .border_color(rgba8(255, 255, 255, 90)),
                            )
                            .child(div().flex_1().child(self.combo(
                                g,
                                ui,
                                "theme_color",
                                vec![
                                    ("red".into(), "Red (AmberPlay)".into()),
                                    ("green".into(), "Green".into()),
                                    ("blue".into(), "Blue".into()),
                                    ("custom".into(), "Custom".into()),
                                ],
                                theme_id,
                                Rc::new(|this, id, cx| match id.as_str() {
                                    "red" => {
                                        this.theme_custom = false;
                                        this.edit(cx, |c| c.general.accent_color = "#E53935".into());
                                    }
                                    "green" => {
                                        this.theme_custom = false;
                                        this.edit(cx, |c| c.general.accent_color = "#76B900".into());
                                    }
                                    "blue" => {
                                        this.theme_custom = false;
                                        this.edit(cx, |c| c.general.accent_color = "#2196F3".into());
                                    }
                                    _ => {
                                        this.theme_custom = true;
                                        cx.notify();
                                    }
                                }),
                                cx,
                            ))),
                    ),
            )
            .when(theme_id == "custom", |d| {
                d.child(
                    div()
                        .w_full()
                        .p(g.l(12.0))
                        .bg(widgets::ctrl_bg())
                        .border(px(1.0))
                        .border_color(widgets::row_border())
                        .flex()
                        .flex_col()
                        .gap(g.l(6.0))
                        .child(self.slider(g, ui, "theme-r", rgb[0] as f32 / 255.0, format!("R: {}", rgb[0]), cx))
                        .child(self.slider(g, ui, "theme-g", rgb[1] as f32 / 255.0, format!("G: {}", rgb[1]), cx))
                        .child(self.slider(g, ui, "theme-b", rgb[2] as f32 / 255.0, format!("B: {}", rgb[2]), cx))
                        .child(
                            div()
                                .w_full()
                                .flex()
                                .justify_center()
                                .text_size(g.font(12.5))
                                .text_color(widgets::muted())
                                .child(hex),
                        ),
                )
            })
            .child(div().h(g.l(8.0)))
            .child(self.path_row(g, ui, "g-cfg", "Config folder:", &paths::data_dir(), cx))
            .child(div().w(g.l(160.0)).child(self.seg_btn(g, ui, ElementId::Name("g-reset".into()), "Reset defaults", false, |this, cx| {
                this.theme_custom = false;
                this.edit(cx, |c| *c = Config::default());
            }, cx)))
            .child(
                div()
                    .pt(g.l(14.0))
                    .text_size(g.font(12.5))
                    .text_color(widgets::muted())
                    .child(format!("{} v{} · {} · GPL-3.0-only", amberplay_core::APP_NAME, amberplay_core::APP_VERSION, amberplay_core::APP_PUBLISHER)),
            )
    }
}
