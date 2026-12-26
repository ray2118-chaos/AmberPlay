//! Notifications submenu with individual toggles and speed selector.

use gpui_kit::*;

use crate::app::{Overlay, Ui};
use crate::front::Geo;

impl Overlay {
    pub(super) fn sub_notifications(&self, g: Geo, ui: Ui, cx: &mut Context<Self>) -> Div {
        let gen = self.cfg.read().general.clone();
        let sw_on = self.cfg.read().video.auto_switch.notify_on_switch;
        let speed = gen.notification_speed.as_str();
        div()
            .w_full()
            .flex()
            .flex_col()
            .gap(g.l(6.0))
            .child(self.toggle_row(g, ui, "n-all", "Show notifications", gen.show_notifications, |this, cx| {
                this.edit(cx, |c| c.general.show_notifications = !c.general.show_notifications);
            }, cx))
            .child(
                div()
                    .w_full()
                    .py(g.l(10.0))
                    .flex()
                    .flex_col()
                    .child(self.field_label(g, "Duration:"))
                    .child(
                        div()
                            .w_full()
                            .flex()
                            .gap(g.l(4.0))
                            .child(self.seg_btn(g, ui, ElementId::Name("ns-fast".into()), "Fast (2s)", speed == "fast", |this, cx| {
                                this.edit(cx, |c| c.general.notification_speed = "fast".into());
                            }, cx))
                            .child(self.seg_btn(g, ui, ElementId::Name("ns-norm".into()), "Normal (4s)", speed != "fast" && speed != "slow", |this, cx| {
                                this.edit(cx, |c| c.general.notification_speed = "normal".into());
                            }, cx))
                            .child(self.seg_btn(g, ui, ElementId::Name("ns-slow".into()), "Slow (6s)", speed == "slow", |this, cx| {
                                this.edit(cx, |c| c.general.notification_speed = "slow".into());
                            }, cx)),
                    ),
            )
            .child(div().pt(g.l(6.0)).child(self.field_label(g, "Events:")))
            .child(self.toggle_row(g, ui, "n-rec-start", "Recording started / paused", gen.notify_recording_started, |this, cx| {
                this.edit(cx, |c| c.general.notify_recording_started = !c.general.notify_recording_started);
            }, cx))
            .child(self.toggle_row(g, ui, "n-rec-save", "Recording saved", gen.notify_recording_saved, |this, cx| {
                this.edit(cx, |c| c.general.notify_recording_saved = !c.general.notify_recording_saved);
            }, cx))
            .child(self.toggle_row(g, ui, "n-rp-tog", "Instant Replay on / off", gen.notify_replay_toggled, |this, cx| {
                this.edit(cx, |c| c.general.notify_replay_toggled = !c.general.notify_replay_toggled);
            }, cx))
            .child(self.toggle_row(g, ui, "n-rp-save", "Instant Replay saved", gen.notify_replay_saved, |this, cx| {
                this.edit(cx, |c| c.general.notify_replay_saved = !c.general.notify_replay_saved);
            }, cx))
            .child(self.toggle_row(g, ui, "n-shot", "Screenshot saved", gen.notify_screenshot_saved, |this, cx| {
                this.edit(cx, |c| c.general.notify_screenshot_saved = !c.general.notify_screenshot_saved);
            }, cx))
            .child(self.toggle_row(g, ui, "n-mic", "Microphone muted / unmuted", gen.notify_mic_toggled, |this, cx| {
                this.edit(cx, |c| c.general.notify_mic_toggled = !c.general.notify_mic_toggled);
            }, cx))
            .child(self.toggle_row(g, ui, "n-sw", "Capture mode switched", sw_on, |this, cx| {
                this.edit(cx, |c| c.video.auto_switch.notify_on_switch = !c.video.auto_switch.notify_on_switch);
            }, cx))
            .child(self.toggle_row(g, ui, "n-err", "Errors", gen.notify_errors, |this, cx| {
                this.edit(cx, |c| c.general.notify_errors = !c.general.notify_errors);
            }, cx))
    }
}
