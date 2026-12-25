//! Main Settings menu matched to GeForce Experience / ShadowPlay overlay layout
//! (1920x1080 reference coordinates, AmberPlay red `#E53935` accent).
//!
//! Layout (symmetric around x = 960, matching the overlay's y = 160 top line & 40 px gaps):
//! - Left card (`x = 340..580`, `y = 160..400`, `240x240`, solid `#000000`): "Settings" + gear.
//! - Centre panel (`x = 620..1300`, `y = 160..880`, `680x720`, `#23272B`, `4 px` red top bar):
//!   "Home" header + scrollable list of category buttons (no submenus yet).
//! - Right button (`x = 1340..1580`, `y = 160..236`, `240x76`, solid `#E53935`): "Done".

use gpui_kit::prelude::FluentBuilder as _;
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

fn panel_bg() -> Rgba {
    rgba8(35, 39, 43, 250)
}
fn row_border() -> Rgba {
    rgba8(76, 82, 88, 255)
}
fn row_hover_bg() -> Rgba {
    rgba8(28, 32, 36, 255)
}
fn done_hover() -> Rgba {
    rgba8(242, 72, 68, 255)
}

impl Overlay {
    pub fn settings_home_page(&mut self, ui: Ui, window: &mut Window, cx: &mut Context<Self>) -> Div {
        let g = Geo::new(ui, window);
        let accent = ui.c.tint;
        let white = theme::white();

        // Left floating "Settings" tile (240x240, solid black) with local coordinates.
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
            .gap(g.l(28.0))
            .on_mouse_down(MouseButton::Left, |_, _, cx| cx.stop_propagation())
            .child(
                div()
                    .text_size(g.font(17.9))
                    .font_weight(FontWeight::BOLD)
                    .text_color(white)
                    .child("Settings"),
            )
            .child(
                svg()
                    .path("menu/gear.svg")
                    .w(g.l(96.0))
                    .h(g.l(96.0))
                    .text_color(white),
            );

        // Right "Done" button (240x76, solid AmberPlay red).
        let done_btn = div()
            .id("settings-done")
            .absolute()
            .left(g.x(1340.0))
            .top(g.y(160.0))
            .w(g.l(240.0))
            .h(g.l(76.0))
            .bg(accent)
            .hover(|s| s.bg(done_hover()))
            .flex()
            .items_center()
            .justify_center()
            .cursor_pointer()
            .text_size(g.font(18.0))
            .font_weight(FontWeight::BOLD)
            .text_color(white)
            .on_mouse_down(MouseButton::Left, |_, _, cx| cx.stop_propagation())
            .on_click(cx.listener(|this, _, _, cx| this.back(cx)))
            .child("Done");

        // Scrollable list of category rows inside the centre "Home" panel.
        let mut rows_col = div()
            .w_full()
            .flex()
            .flex_col()
            .gap(g.l(10.0))
            .pb(g.l(24.0));

        let hover_b = g.l(3.0);
        for (i, row) in ROWS.iter().enumerate() {
            let sec = row.section;
            let selected = self.selected_section == Some(sec);
            // Outer wrapper owns the subtle 1 px idle border; inner clickable row ALWAYS
            // reserves a constant 3 px border width so hover/selection NEVER shifts icon or text.
            let item = div()
                .relative()
                .w_full()
                .h(g.l(60.0))
                .flex_none()
                .when(!selected, |d| d.child(
                    div()
                        .absolute()
                        .top_0()
                        .left_0()
                        .w_full()
                        .h_full()
                        .border(px(1.0))
                        .border_color(row_border()),
                ))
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
                        .bg(if selected { row_hover_bg() } else { rgba8(0, 0, 0, 0) })
                        .border(hover_b)
                        .border_color(if selected { accent } else { rgba8(0, 0, 0, 0) })
                        .hover(move |s| s.bg(row_hover_bg()).border_color(accent))
                        .on_mouse_down(MouseButton::Left, |_, _, cx| cx.stop_propagation())
                        .on_click(cx.listener(move |this, _, _, cx| this.open_settings_section(sec, cx)))
                        .child(
                            div()
                                .w(g.l(32.0))
                                .flex_none()
                                .flex()
                                .items_center()
                                .justify_center()
                                .child(
                                    svg()
                                        .path(row.icon)
                                        .w(g.l(row.icon_w))
                                        .h(g.l(row.icon_h))
                                        .text_color(white),
                                ),
                        )
                        .child(
                            div()
                                .text_size(g.font(16.0))
                                .text_color(white)
                                .whitespace_nowrap()
                                .child(row.label),
                        ),
                );
            rows_col = rows_col.child(item);
        }

        // Centre panel (680x720, floating above the taskbar just like GeForce Experience).
        let center_panel = div()
            .id("settings-home")
            .absolute()
            .left(g.x(620.0))
            .top(g.y(160.0))
            .w(g.l(680.0))
            .h(g.l(700.0))
            .bg(panel_bg())
            .font_family(FONT)
            .flex()
            .flex_col()
            .on_mouse_down(MouseButton::Left, |_, _, cx| cx.stop_propagation())
            // 4 px red accent bar along the top edge.
            .child(div().w_full().h(g.l(4.0)).flex_none().bg(accent))
            // "Home" heading.
            .child(
                div()
                    .w_full()
                    .flex_none()
                    .px(g.l(40.0))
                    .pt(g.l(28.0))
                    .pb(g.l(18.0))
                    .text_size(g.font(18.5))
                    .font_weight(FontWeight::BOLD)
                    .text_color(white)
                    .child("Home"),
            )
            // Scrollable rows container.
            .child(
                div()
                    .id("settings-home-scroll")
                    .flex_1()
                    .min_h_0()
                    .overflow_y_scroll()
                    .track_scroll(&self.scroll)
                    .pl(g.l(40.0))
                    .pr(g.l(36.0))
                    .child(rows_col),
            );

        div()
            .absolute()
            .size_full()
            .child(left_card)
            .child(center_panel)
            .child(done_btn)
    }
}
