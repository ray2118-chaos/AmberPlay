//! Main Settings menu matched to GeForce Experience / ShadowPlay overlay layout
//! (1920x1080 reference coordinates, AmberPlay red `#E53935` accent).
//!
//! Layout:
//! - Left card (`x = 236..516`, `y = 198..478`, `280x280`, solid `#000000`): "Settings" + large gear.
//! - Centre panel (`x = 516..1356`, `y = 198..1080`, `840 px` wide, `#23272B`, `4 px` red top bar):
//!   "Home" header + scrollable list of full-width category buttons (no submenus yet).
//! - Right button (`x = 1404..1684`, `y = 198..292`, `280x94`, solid `#E53935`): "Done".

use gpui_kit::*;

use crate::app::{Overlay, Ui};
use crate::front::{Geo, svg_at, text};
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
    Row { section: SettingsSection::HudLayout, label: "HUD layout", icon: "menu/hud.svg", icon_w: 32.0, icon_h: 26.0 },
    Row { section: SettingsSection::Shortcuts, label: "Keyboard shortcuts", icon: "menu/keyboard.svg", icon_w: 34.0, icon_h: 21.0 },
    Row { section: SettingsSection::Recordings, label: "Recordings", icon: "menu/record.svg", icon_w: 30.0, icon_h: 29.0 },
    Row { section: SettingsSection::VideoCapture, label: "Video capture", icon: "menu/replay.svg", icon_w: 25.0, icon_h: 31.0 },
    Row { section: SettingsSection::Audio, label: "Audio", icon: "menu/audio.svg", icon_w: 28.0, icon_h: 28.0 },
    Row { section: SettingsSection::Screenshots, label: "Screenshots", icon: "menu/screenshot.svg", icon_w: 28.0, icon_h: 28.0 },
    Row { section: SettingsSection::Notifications, label: "Notifications", icon: "menu/bell.svg", icon_w: 26.0, icon_h: 30.0 },
    Row { section: SettingsSection::General, label: "General", icon: "menu/gear.svg", icon_w: 30.0, icon_h: 30.0 },
];

const PANEL_BG: fn() -> Rgba = || rgba8(35, 39, 43, 250);
const ROW_BORDER: fn() -> Rgba = || rgba8(76, 82, 88, 255);
const ROW_HOVER_BG: fn() -> Rgba = || rgba8(28, 32, 36, 255);
const DONE_HOVER: fn() -> Rgba = || rgba8(242, 72, 68, 255);

impl Overlay {
    pub fn settings_home_page(&mut self, ui: Ui, window: &mut Window, cx: &mut Context<Self>) -> Div {
        let g = Geo::new(ui, window);
        let accent = ui.c.tint;
        let white = theme::white();

        // Left floating "Settings" tile (280x280, solid black).
        let left_card = div()
            .absolute()
            .left(g.x(236.0))
            .top(g.y(198.0))
            .w(g.l(280.0))
            .h(g.l(280.0))
            .bg(rgba8(0, 0, 0, 255))
            .on_mouse_down(MouseButton::Left, |_, _, cx| cx.stop_propagation())
            .child(text(g, "Settings", 376.0, 224.0, 19.0, true, white, true))
            .child(svg_at(g, "menu/gear.svg", 320.0, 294.0, 431.0, 405.0));

        // Right "Done" button (280x94, solid AmberPlay red).
        let done_btn = div()
            .id("settings-done")
            .absolute()
            .left(g.x(1404.0))
            .top(g.y(198.0))
            .w(g.l(280.0))
            .h(g.l(94.0))
            .bg(accent)
            .hover(|s| s.bg(DONE_HOVER()))
            .flex()
            .items_center()
            .justify_center()
            .cursor_pointer()
            .text_size(g.font(21.0))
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
            .gap(g.l(12.0))
            .pb(g.l(32.0));

        for (i, row) in ROWS.iter().enumerate() {
            let sec = row.section;
            let selected = self.selected_section == Some(sec);
            let item = div()
                .id(("settings-row", i))
                .w_full()
                .h(g.l(76.0))
                .flex_none()
                .px(g.l(26.0))
                .flex()
                .items_center()
                .gap(g.l(22.0))
                .cursor_pointer()
                .bg(if selected { ROW_HOVER_BG() } else { rgba8(0, 0, 0, 0) })
                .border(if selected { g.l(3.0) } else { px(1.0) })
                .border_color(if selected { accent } else { ROW_BORDER() })
                .hover(move |s| s.bg(ROW_HOVER_BG()).border(g.l(3.0)).border_color(accent))
                .on_mouse_down(MouseButton::Left, |_, _, cx| cx.stop_propagation())
                .on_click(cx.listener(move |this, _, _, cx| this.open_settings_section(sec, cx)))
                .child(
                    div()
                        .w(g.l(36.0))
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
                        .text_size(g.font(18.5))
                        .text_color(white)
                        .whitespace_nowrap()
                        .child(row.label),
                );
            rows_col = rows_col.child(item);
        }

        // Centre panel (840 px wide, from y = 198 down to the bottom of the screen).
        let panel_h = (ui.s.h / ui.s.sf) - f32::from(g.y(198.0));
        let center_panel = div()
            .id("settings-home")
            .absolute()
            .left(g.x(516.0))
            .top(g.y(198.0))
            .w(g.l(840.0))
            .h(px(panel_h.max(400.0)))
            .bg(PANEL_BG())
            .font_family(FONT)
            .flex()
            .flex_col()
            .on_mouse_down(MouseButton::Left, |_, _, cx| cx.stop_propagation())
            // 4 px red accent bar along the very top edge.
            .child(div().w_full().h(g.l(4.0)).flex_none().bg(accent))
            // "Home" heading.
            .child(
                div()
                    .w_full()
                    .flex_none()
                    .px(g.l(52.0))
                    .pt(g.l(36.0))
                    .pb(g.l(26.0))
                    .text_size(g.font(22.0))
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
                    .pl(g.l(52.0))
                    .pr(g.l(48.0))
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
