//! HUD layout submenu: draggable X/Y/Size sliders, Vertical/Horizontal alignment,
//! individual indicator toggles, and a live monitor preview with real icon badges.

use amberplay_core::config::CameraCorner;
use gpui_kit::prelude::FluentBuilder as _;
use gpui_kit::*;

use crate::app::{Overlay, Ui};
use crate::front::Geo;
use crate::theme::{self, rgba8};

impl Overlay {
    pub(super) fn sub_hud(&self, g: Geo, ui: Ui, cx: &mut Context<Self>) -> Div {
        let gen = self.cfg.read().general.clone();
        let mic_muted = self.cfg.read().audio.mic_muted;

        // Visible indicator badges in exact display order.
        let mut badges: Vec<(&'static str, Rgba)> = Vec::new();
        if gen.hud_show_record {
            badges.push(("menu/record.svg", theme::white()));
        }
        if gen.hud_show_replay {
            badges.push(("menu/replay.svg", theme::white()));
        }
        if gen.hud_show_mic {
            if mic_muted {
                badges.push(("menu/mic-off.svg", rgba8(135, 140, 148, 255)));
            } else {
                badges.push(("menu/mic.svg", theme::white()));
            }
        }
        let cam_on = self.camera.is_on();
        if gen.hud_show_camera {
            if cam_on {
                badges.push(("menu/camera.svg", theme::white()));
            } else {
                badges.push(("menu/camera-off.svg", rgba8(135, 140, 148, 255)));
            }
        }

        // Monitor preview dimensions (16:9).
        let mon_w = 272.0f32;
        let mon_h = 153.0f32;
        let mon_pad = 4.0f32;
        let inner_w = mon_w - mon_pad * 2.0;
        let inner_h = mon_h - mon_pad * 2.0;

        // Scale preview badge proportionally to `hud_size_px` (12..=96 -> 10..=26 ref px).
        let badge_sz = 10.0 + ((gen.hud_size_px - 12.0).clamp(0.0, 84.0) / 84.0) * 16.0;
        let icon_sz = (badge_sz * 0.62).round();
        let gap = 3.0f32;
        let count = badges.len() as f32;
        let (group_w, group_h) = if badges.is_empty() {
            (0.0, 0.0)
        } else if gen.hud_horizontal {
            (count * badge_sz + (count - 1.0) * gap, badge_sz)
        } else {
            (badge_sz, count * badge_sz + (count - 1.0) * gap)
        };

        // Clamp cleanly inside monitor edges so 0% kisses left/top and 100% kisses right/bottom.
        let pos_x = (inner_w - group_w).max(0.0) * gen.hud_x.clamp(0.0, 1.0);
        let pos_y = (inner_h - group_h).max(0.0) * gen.hud_y.clamp(0.0, 1.0);

        // Camera PiP preview footprint with sharp corners and theme-accent border.
        let cam_preview_w = (gen.camera_size_px / 1920.0 * inner_w).clamp(16.0, inner_w * 0.45);
        let cam_preview_h = cam_preview_w * 9.0 / 16.0;
        let cam_margin = 4.0f32;
        let cam_preview = div()
            .absolute()
            .when(matches!(gen.camera_corner, CameraCorner::TopLeft | CameraCorner::BottomLeft), |d| {
                d.left(g.l(cam_margin))
            })
            .when(matches!(gen.camera_corner, CameraCorner::TopRight | CameraCorner::BottomRight), |d| {
                d.right(g.l(cam_margin))
            })
            .when(matches!(gen.camera_corner, CameraCorner::TopLeft | CameraCorner::TopRight), |d| {
                d.top(g.l(cam_margin))
            })
            .when(matches!(gen.camera_corner, CameraCorner::BottomLeft | CameraCorner::BottomRight), |d| {
                d.bottom(g.l(cam_margin))
            })
            .w(g.l(cam_preview_w))
            .h(g.l(cam_preview_h))
            .bg(rgba8(8, 10, 14, 210))
            .border(px(2.0))
            .border_color(ui.c.tint)
            .flex()
            .items_center()
            .justify_center()
            .child(
                svg()
                    .path("menu/camera.svg")
                    .w(g.l((cam_preview_h * 0.42).clamp(8.0, 18.0)))
                    .h(g.l((cam_preview_h * 0.42).clamp(8.0, 18.0)))
                    .text_color(if cam_on { theme::white() } else { rgba8(135, 140, 148, 255) }),
            );

        let badge_group = div()
            .absolute()
            .left(g.l(pos_x))
            .top(g.l(pos_y))
            .flex()
            .when(gen.hud_horizontal, |d| d.flex_row())
            .when(!gen.hud_horizontal, |d| d.flex_col())
            .gap(g.l(gap))
            .children(badges.into_iter().map(|(path, color)| {
                div()
                    .w(g.l(badge_sz))
                    .h(g.l(badge_sz))
                    .rounded(g.l(3.0))
                    .bg(rgba8(5, 6, 8, 240))
                    .flex()
                    .items_center()
                    .justify_center()
                    .child(svg().path(path).w(g.l(icon_sz)).h(g.l(icon_sz)).text_color(color))
            }));

        div()
            .w_full()
            .flex()
            .flex_col()
            .gap(g.l(18.0))
            .child(self.toggle_row(
                g,
                ui,
                "hud-on",
                "Status indicator",
                gen.hud_enabled,
                |this, cx| this.edit(cx, |c| c.general.hud_enabled = !c.general.hud_enabled),
                cx,
            ))
            // Two-column layout: sliders on left, live monitor preview on right.
            .child(
                div()
                    .w_full()
                    .flex()
                    .gap(g.l(24.0))
                    .items_start()
                    .child(
                        div()
                            .flex_1()
                            .flex()
                            .flex_col()
                            .gap(g.l(12.0))
                            .child(
                                div()
                                    .flex()
                                    .flex_col()
                                    .child(self.field_label(g, "Horizontal position:"))
                                    .child(self.slider(
                                        g,
                                        ui,
                                        "hud-x",
                                        gen.hud_x,
                                        format!("{}%", (gen.hud_x * 100.0).round() as i32),
                                        cx,
                                    )),
                            )
                            .child(
                                div()
                                    .flex()
                                    .flex_col()
                                    .child(self.field_label(g, "Vertical position:"))
                                    .child(self.slider(
                                        g,
                                        ui,
                                        "hud-y",
                                        gen.hud_y,
                                        format!("{}%", (gen.hud_y * 100.0).round() as i32),
                                        cx,
                                    )),
                            )
                            .child(
                                div()
                                    .flex()
                                    .flex_col()
                                    .child(self.field_label(g, "HUD size (12–96 px):"))
                                    .child(self.slider(
                                        g,
                                        ui,
                                        "hud-size",
                                        (gen.hud_size_px - 12.0) / (96.0 - 12.0),
                                        format!("{} px", gen.hud_size_px.round() as i32),
                                        cx,
                                    )),
                            )
                            .child(
                                div()
                                    .flex()
                                    .flex_col()
                                    .child(self.field_label(g, "Camera size (120–520 px):"))
                                    .child(self.slider(
                                        g,
                                        ui,
                                        "cam-size",
                                        (gen.camera_size_px - 120.0) / (520.0 - 120.0),
                                        format!("{} px", gen.camera_size_px.round() as i32),
                                        cx,
                                    )),
                            ),
                    )
                    // Monitor preview with real HUD icon badges.
                    .child(
                        div()
                            .w(g.l(mon_w))
                            .flex_none()
                            .flex()
                            .flex_col()
                            .items_center()
                            .pt(g.l(16.0))
                            .child(
                                div()
                                    .relative()
                                    .w(g.l(mon_w))
                                    .h(g.l(mon_h))
                                    .bg(rgba8(24, 30, 44, 255))
                                    .border(g.l(mon_pad))
                                    .border_color(rgba8(10, 12, 16, 255))
                                    .overflow_hidden()
                                    .child(cam_preview)
                                    .when(gen.hud_enabled, |d| d.child(badge_group)),
                            )
                            .child(div().w(g.l(18.0)).h(g.l(18.0)).bg(rgba8(14, 16, 20, 255)))
                            .child(div().w(g.l(88.0)).h(g.l(6.0)).bg(rgba8(14, 16, 20, 255))),
                    ),
            )
            // Camera corner selector (any of the 4 screen corners).
            .child(
                div()
                    .w_full()
                    .flex()
                    .flex_col()
                    .child(self.field_label(g, "Camera corner:"))
                    .child(
                        div()
                            .w_full()
                            .flex()
                            .gap(g.l(6.0))
                            .child(self.seg_btn(
                                g,
                                ui,
                                ElementId::Name("cam-tl".into()),
                                "Top-Left",
                                gen.camera_corner == CameraCorner::TopLeft,
                                |this, cx| this.edit(cx, |c| c.general.camera_corner = CameraCorner::TopLeft),
                                cx,
                            ))
                            .child(self.seg_btn(
                                g,
                                ui,
                                ElementId::Name("cam-tr".into()),
                                "Top-Right",
                                gen.camera_corner == CameraCorner::TopRight,
                                |this, cx| this.edit(cx, |c| c.general.camera_corner = CameraCorner::TopRight),
                                cx,
                            ))
                            .child(self.seg_btn(
                                g,
                                ui,
                                ElementId::Name("cam-bl".into()),
                                "Bottom-Left",
                                gen.camera_corner == CameraCorner::BottomLeft,
                                |this, cx| this.edit(cx, |c| c.general.camera_corner = CameraCorner::BottomLeft),
                                cx,
                            ))
                            .child(self.seg_btn(
                                g,
                                ui,
                                ElementId::Name("cam-br".into()),
                                "Bottom-Right",
                                gen.camera_corner == CameraCorner::BottomRight,
                                |this, cx| this.edit(cx, |c| c.general.camera_corner = CameraCorner::BottomRight),
                                cx,
                            )),
                    ),
            )
            // Alignment selector (Vertical / Horizontal).
            .child(
                div()
                    .w_full()
                    .flex()
                    .flex_col()
                    .child(self.field_label(g, "Alignment:"))
                    .child(
                        div()
                            .w_full()
                            .flex()
                            .gap(g.l(6.0))
                            .child(self.seg_btn(
                                g,
                                ui,
                                ElementId::Name("hud-vert".into()),
                                "Vertical",
                                !gen.hud_horizontal,
                                |this, cx| this.edit(cx, |c| c.general.hud_horizontal = false),
                                cx,
                            ))
                            .child(self.seg_btn(
                                g,
                                ui,
                                ElementId::Name("hud-horiz".into()),
                                "Horizontal",
                                gen.hud_horizontal,
                                |this, cx| this.edit(cx, |c| c.general.hud_horizontal = true),
                                cx,
                            )),
                    ),
            )
            // Individual indicator toggles.
            .child(
                div()
                    .w_full()
                    .flex()
                    .flex_col()
                    .gap(g.l(2.0))
                    .child(self.field_label(g, "Indicators:"))
                    .child(self.toggle_row(
                        g,
                        ui,
                        "hud-i-rec",
                        "Record",
                        gen.hud_show_record,
                        |this, cx| this.edit(cx, |c| c.general.hud_show_record = !c.general.hud_show_record),
                        cx,
                    ))
                    .child(self.toggle_row(
                        g,
                        ui,
                        "hud-i-rp",
                        "Instant Replay",
                        gen.hud_show_replay,
                        |this, cx| this.edit(cx, |c| c.general.hud_show_replay = !c.general.hud_show_replay),
                        cx,
                    ))
                    .child(self.toggle_row(
                        g,
                        ui,
                        "hud-i-mic",
                        "Microphone",
                        gen.hud_show_mic,
                        |this, cx| this.edit(cx, |c| c.general.hud_show_mic = !c.general.hud_show_mic),
                        cx,
                    ))
                    .child(self.toggle_row(
                        g,
                        ui,
                        "hud-i-cam",
                        "Camera",
                        gen.hud_show_camera,
                        |this, cx| this.edit(cx, |c| c.general.hud_show_camera = !c.general.hud_show_camera),
                        cx,
                    )),
            )
    }
}
