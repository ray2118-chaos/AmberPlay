//! Notifications submenu.

use gpui_kit::*;

use crate::app::{Overlay, Ui};
use crate::front::Geo;

impl Overlay {
    pub(super) fn sub_notifications(&self, g: Geo, ui: Ui, cx: &mut Context<Self>) -> Div {
        let on = self.cfg.read().general.show_notifications;
        let sw_on = self.cfg.read().video.auto_switch.notify_on_switch;
        div()
            .w_full()
            .flex()
            .flex_col()
            .gap(g.l(6.0))
            .child(self.toggle_row(g, ui, "n-all", "Show notifications", on, |this, cx| this.edit(cx, |c| c.general.show_notifications = !c.general.show_notifications), cx))
            .child(self.toggle_row(g, ui, "n-sw", "Capture mode switched", sw_on, |this, cx| this.edit(cx, |c| c.video.auto_switch.notify_on_switch = !c.video.auto_switch.notify_on_switch), cx))
    }
}
