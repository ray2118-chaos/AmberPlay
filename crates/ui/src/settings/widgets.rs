//! Reusable Settings UI widgets: pill toggles, segmented buttons, draggable sliders, dropdowns,
//! and folder/path rows shared across all Settings submenus.

use std::path::Path;
use std::rc::Rc;

use gpui_kit::prelude::FluentBuilder as _;
use gpui_kit::*;

use crate::app::{Overlay, Ui};
use crate::front::Geo;
use crate::theme::{self, rgba8};

pub type PickFn = Rc<dyn Fn(&mut Overlay, String, &mut Context<Overlay>)>;

pub fn panel_bg() -> Rgba { rgba8(35, 39, 43, 250) }
pub fn ctrl_bg() -> Rgba { rgba8(24, 28, 32, 255) }
pub fn row_border() -> Rgba { rgba8(76, 82, 88, 255) }
pub fn row_hover_bg() -> Rgba { rgba8(28, 32, 36, 255) }
pub fn back_bg() -> Rgba { rgba8(58, 63, 69, 255) }
pub fn back_hover() -> Rgba { rgba8(72, 78, 86, 255) }
pub fn muted() -> Rgba { rgba8(160, 166, 174, 255) }

pub fn open_dir(path: &Path) {
    let _ = std::fs::create_dir_all(path);
    let _ = std::process::Command::new("explorer").arg(path).spawn();
}

impl Overlay {
    pub(super) fn field_label(&self, g: Geo, s: &'static str) -> Div {
        div().mb(g.l(8.0)).text_size(g.font(14.5)).text_color(theme::white()).child(s)
    }

    pub(super) fn pill_toggle(
        &self,
        g: Geo,
        ui: Ui,
        id: &'static str,
        on: bool,
        on_click: impl Fn(&mut Overlay, &mut Context<Overlay>) + 'static,
        cx: &mut Context<Self>,
    ) -> AnyElement {
        let track_col = if on { theme::with_alpha(ui.c.tint, 120) } else { rgba8(70, 76, 84, 255) };
        let knob_col = if on { ui.c.tint } else { rgba8(170, 176, 184, 255) };
        div()
            .id(id)
            .relative()
            .w(g.l(46.0))
            .h(g.l(22.0))
            .flex()
            .items_center()
            .cursor_pointer()
            .on_mouse_down(MouseButton::Left, |_, _, cx| cx.stop_propagation())
            .on_click(cx.listener(move |this, _, _, cx| on_click(this, cx)))
            .child(div().w_full().h(g.l(14.0)).rounded_full().bg(track_col))
            .child(
                div()
                    .absolute()
                    .when(on, |d| d.right_0())
                    .when(!on, |d| d.left_0())
                    .w(g.l(22.0))
                    .h(g.l(22.0))
                    .rounded_full()
                    .bg(knob_col),
            )
            .into_any_element()
    }

    pub(super) fn toggle_row(
        &self,
        g: Geo,
        ui: Ui,
        id: &'static str,
        label: &'static str,
        on: bool,
        on_click: impl Fn(&mut Overlay, &mut Context<Overlay>) + 'static,
        cx: &mut Context<Self>,
    ) -> Div {
        div()
            .w_full()
            .h(g.l(40.0))
            .flex()
            .items_center()
            .justify_between()
            .child(div().text_size(g.font(14.5)).text_color(rgba8(228, 232, 238, 255)).child(label))
            .child(self.pill_toggle(g, ui, id, on, on_click, cx))
    }

    pub(super) fn path_row(
        &self,
        g: Geo,
        ui: Ui,
        id: &'static str,
        label: &'static str,
        path: &Path,
        cx: &mut Context<Self>,
    ) -> Div {
        let p_open = path.to_path_buf();
        self.path_row_inner(g, ui, id, label, path, move |_, _| open_dir(&p_open), cx)
    }

    pub(super) fn path_pick_row(
        &self,
        g: Geo,
        ui: Ui,
        id: &'static str,
        label: &'static str,
        title: &'static str,
        path: &Path,
        apply: impl Fn(&mut amberplay_core::config::Config, std::path::PathBuf) + Send + Clone + 'static,
        cx: &mut Context<Self>,
    ) -> Div {
        let init = path.to_path_buf();
        self.path_row_inner(
            g,
            ui,
            id,
            label,
            path,
            move |this, cx| {
                let apply_c = apply.clone();
                this.pick_folder(title, init.clone(), move |c, p| apply_c(c, p), cx);
            },
            cx,
        )
    }

    #[allow(clippy::too_many_arguments)]
    fn path_row_inner(
        &self,
        g: Geo,
        ui: Ui,
        id: &'static str,
        label: &'static str,
        path: &Path,
        on_click: impl Fn(&mut Overlay, &mut Context<Overlay>) + 'static,
        cx: &mut Context<Self>,
    ) -> Div {
        let accent = ui.c.tint;
        div()
            .w_full()
            .mb(g.l(18.0))
            .flex()
            .flex_col()
            .child(self.field_label(g, label))
            .child(
                div()
                    .w_full()
                    .flex()
                    .gap(g.l(8.0))
                    .child(
                        div()
                            .flex_1()
                            .min_w_0()
                            .h(g.l(44.0))
                            .px(g.l(14.0))
                            .bg(ctrl_bg())
                            .border(px(1.0))
                            .border_color(rgba8(54, 60, 68, 255))
                            .flex()
                            .items_center()
                            .text_size(g.font(14.0))
                            .text_color(theme::white())
                            .child(div().truncate().child(path.to_string_lossy().into_owned())),
                    )
                    .child(
                        div()
                            .id(id)
                            .w(g.l(48.0))
                            .h(g.l(44.0))
                            .bg(ctrl_bg())
                            .border(px(1.0))
                            .border_color(rgba8(64, 70, 78, 255))
                            .hover(move |s| s.border_color(accent))
                            .flex()
                            .items_center()
                            .justify_center()
                            .cursor_pointer()
                            .text_size(g.font(15.0))
                            .text_color(theme::white())
                            .on_mouse_down(MouseButton::Left, |_, _, cx| cx.stop_propagation())
                            .on_click(cx.listener(move |this, _, _, cx| on_click(this, cx)))
                            .child("..."),
                    ),
            )
    }

    pub(super) fn seg_btn(
        &self,
        g: Geo,
        ui: Ui,
        id: ElementId,
        label: impl Into<SharedString>,
        active: bool,
        on_click: impl Fn(&mut Overlay, &mut Context<Overlay>) + 'static,
        cx: &mut Context<Self>,
    ) -> AnyElement {
        let accent = ui.c.tint;
        div()
            .id(id)
            .flex_1()
            .h(g.l(38.0))
            .bg(if active { accent } else { ctrl_bg() })
            .border(px(1.0))
            .border_color(if active { accent } else { rgba8(56, 62, 70, 255) })
            .hover(move |s| s.border_color(accent))
            .flex()
            .items_center()
            .justify_center()
            .cursor_pointer()
            .text_size(g.font(14.0))
            .when(active, |d| d.font_weight(FontWeight::BOLD))
            .text_color(theme::white())
            .on_mouse_down(MouseButton::Left, |_, _, cx| cx.stop_propagation())
            .on_click(cx.listener(move |this, _, _, cx| on_click(this, cx)))
            .child(label.into())
            .into_any_element()
    }

    /// Click-anywhere and drag slider (continuous line + red active segment + sharp thumb).
    pub(super) fn slider(
        &self,
        g: Geo,
        ui: Ui,
        key: &'static str,
        frac: f32,
        caption: String,
        cx: &mut Context<Self>,
    ) -> Div {
        let accent = ui.c.tint;
        let t = frac.clamp(0.0, 1.0);
        let bounds_map = self.slider_bounds.clone();
        let bounds_map_down = self.slider_bounds.clone();
        let thumb_w = g.l(10.0);
        let thumb_h = g.l(18.0);
        div()
            .w_full()
            .flex()
            .flex_col()
            .gap(g.l(4.0))
            .child(
                div()
                    .id(ElementId::Name(SharedString::from(key)))
                    .relative()
                    .w_full()
                    .h(g.l(28.0))
                    .flex()
                    .items_center()
                    .cursor_pointer()
                    // Record the track's exact logical bounds on every layout pass.
                    .child(
                        canvas(
                            move |bounds, _, _| {
                                bounds_map.borrow_mut().insert(
                                    key,
                                    (f32::from(bounds.origin.x), f32::from(bounds.size.width)),
                                );
                            },
                            |_, _, _, _| {},
                        )
                        .absolute()
                        .size_full(),
                    )
                    // Base continuous track line.
                    .child(div().w_full().h(px(2.0)).bg(rgba8(140, 146, 152, 255)))
                    // Active filled track segment.
                    .child(div().absolute().left_0().w(relative(t)).h(px(2.0)).bg(accent))
                    // Sharp thumb centered on `t`.
                    .child(
                        div()
                            .absolute()
                            .left(relative(t))
                            .ml(-thumb_w * 0.5)
                            .w(thumb_w)
                            .h(thumb_h)
                            .bg(accent)
                            .border(px(1.0))
                            .border_color(rgba8(0, 0, 0, 220)),
                    )
                    .on_mouse_down(
                        MouseButton::Left,
                        cx.listener(move |this, ev: &MouseDownEvent, _, cx| {
                            cx.stop_propagation();
                            this.active_slider = Some(key);
                            if let Some(&(left, width)) = bounds_map_down.borrow().get(key) {
                                let frac = (f32::from(ev.position.x) - left) / width.max(1.0);
                                this.apply_slider(key, frac, cx);
                            }
                        }),
                    ),
            )
            .child(
                div()
                    .w_full()
                    .flex()
                    .justify_center()
                    .text_size(g.font(12.5))
                    .text_color(muted())
                    .child(caption),
            )
    }

    pub(super) fn combo(
        &self,
        g: Geo,
        ui: Ui,
        key: &'static str,
        opts: Vec<(String, String)>,
        selected: &str,
        pick: PickFn,
        cx: &mut Context<Self>,
    ) -> AnyElement {
        let key_s = SharedString::from(key);
        let open = self.open_combo.as_ref() == Some(&key_s);
        let label = opts
            .iter()
            .find(|(id, _)| id == selected)
            .map(|(_, l)| l.clone())
            .unwrap_or_else(|| selected.to_string());
        let accent = ui.c.tint;
        let k_toggle = key_s.clone();

        let face = div()
            .id(ElementId::Name(key_s.clone()))
            .w_full()
            .h(g.l(42.0))
            .px(g.l(14.0))
            .bg(ctrl_bg())
            .border(px(1.0))
            .border_color(if open { accent } else { rgba8(56, 62, 70, 255) })
            .hover(move |s| s.border_color(accent))
            .flex()
            .items_center()
            .justify_between()
            .cursor_pointer()
            .text_size(g.font(14.0))
            .text_color(theme::white())
            .on_mouse_down(MouseButton::Left, |_, _, cx| cx.stop_propagation())
            .on_click(cx.listener(move |this, _, _, cx| {
                this.open_combo = if this.open_combo.as_ref() == Some(&k_toggle) {
                    None
                } else {
                    Some(k_toggle.clone())
                };
                cx.notify();
            }))
            .child(div().flex_1().truncate().child(label))
            .child(div().text_size(g.font(11.0)).text_color(muted()).child("▾"));

        let mut wrap = div().relative().w_full().child(face);
        if open {
            let mut list = div()
                .id((key, 999usize))
                .w(g.l(260.0))
                .max_h(g.l(220.0))
                .overflow_y_scroll()
                .bg(rgba8(16, 19, 22, 255))
                .border(px(1.0))
                .border_color(accent)
                .flex()
                .flex_col()
                .on_mouse_down(MouseButton::Left, |_, _, cx| cx.stop_propagation());
            for (i, (id, text)) in opts.into_iter().enumerate() {
                let pick = pick.clone();
                let is_sel = id == selected;
                list = list.child(
                    div()
                        .id((key, i))
                        .w_full()
                        .h(g.l(34.0))
                        .px(g.l(12.0))
                        .flex()
                        .items_center()
                        .cursor_pointer()
                        .text_size(g.font(13.5))
                        .when(is_sel, |d| {
                            d.bg(theme::with_alpha(accent, 55))
                                .text_color(theme::white())
                                .font_weight(FontWeight::BOLD)
                        })
                        .when(!is_sel, |d| {
                            d.text_color(rgba8(220, 224, 230, 255))
                                .hover(|s| s.bg(rgba8(255, 255, 255, 18)))
                        })
                        .on_click(cx.listener(move |this, _, _, cx| {
                            this.open_combo = None;
                            pick(this, id.clone(), cx);
                            cx.notify();
                        }))
                        .child(div().truncate().child(text)),
                );
            }
            wrap = wrap.child(deferred(anchored().snap_to_window().child(list)).with_priority(3));
        }
        wrap.into_any_element()
    }
}
