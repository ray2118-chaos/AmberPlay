//! General submenu (startup, capture exclusion, replay behavior, config folder, reset).

use amberplay_core::config::Config;
use amberplay_core::paths;
use gpui_kit::*;

use crate::app::{Overlay, Ui};
use crate::front::Geo;
use crate::settings::widgets;

impl Overlay {
    pub(super) fn sub_general(&self, g: Geo, ui: Ui, cx: &mut Context<Self>) -> Div {
        let gen = self.cfg.read().general.clone();
        let vid = self.cfg.read().video.clone();
        div()
            .w_full()
            .flex()
            .flex_col()
            .gap(g.l(6.0))
            .child(self.toggle_row(g, ui, "g-win", "Start with Windows", self.startup_enabled, |this, cx| {
                let target = !this.startup_enabled;
                if crate::startup::set_enabled(target).is_ok() {
                    this.startup_enabled = target;
                    this.edit(cx, |c| c.general.start_with_windows = target);
                }
            }, cx))
            .child(self.toggle_row(g, ui, "g-hide", "Hide overlay from capture", gen.hide_ui_from_capture, |this, cx| this.edit(cx, |c| c.general.hide_ui_from_capture = !c.general.hide_ui_from_capture), cx))
            .child(self.toggle_row(g, ui, "g-rpauto", "Auto-start replay", vid.auto_start_replay_on_launch, |this, cx| this.edit(cx, |c| c.video.auto_start_replay_on_launch = !c.video.auto_start_replay_on_launch), cx))
            .child(self.toggle_row(g, ui, "g-ac", "Replay only on AC power", vid.replay_only_on_ac_power, |this, cx| this.edit(cx, |c| c.video.replay_only_on_ac_power = !c.video.replay_only_on_ac_power), cx))
            .child(self.toggle_row(g, ui, "g-rpr", "Restart replay after save", vid.restart_replay_on_save, |this, cx| this.edit(cx, |c| c.video.restart_replay_on_save = !c.video.restart_replay_on_save), cx))
            .child(div().h(g.l(12.0)))
            .child(self.path_row(g, ui, "g-cfg", "Config folder:", &paths::data_dir(), cx))
            .child(div().w(g.l(160.0)).child(self.seg_btn(g, ui, ElementId::Name("g-reset".into()), "Reset defaults", false, |this, cx| this.edit(cx, |c| *c = Config::default()), cx)))
            .child(
                div()
                    .pt(g.l(14.0))
                    .text_size(g.font(12.5))
                    .text_color(widgets::muted())
                    .child(format!("{} v{} · {} · GPL-3.0-only", amberplay_core::APP_NAME, amberplay_core::APP_VERSION, amberplay_core::APP_PUBLISHER)),
            )
    }
}
