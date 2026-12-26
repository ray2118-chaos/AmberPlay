//! Recordings submenu (folders & container options).

use gpui_kit::*;

use crate::app::{Overlay, Ui};
use crate::front::Geo;

impl Overlay {
    pub(super) fn sub_recordings(&self, g: Geo, ui: Ui, cx: &mut Context<Self>) -> Div {
        let v = self.cfg.read().video.clone();
        div()
            .w_full()
            .flex()
            .flex_col()
            .child(self.path_pick_row(
                g,
                ui,
                "rec-dir",
                "Recordings:",
                "Select Recordings Folder",
                &v.recordings_dir,
                |c, p| c.video.recordings_dir = p,
                cx,
            ))
            .child(self.path_pick_row(
                g,
                ui,
                "rp-dir",
                "Replays:",
                "Select Replays Folder",
                &v.replays_dir,
                |c, p| c.video.replays_dir = p,
                cx,
            ))
            .child(self.toggle_row(g, ui, "rec-sub", "Game subfolders", v.game_subfolders, |this, cx| this.edit(cx, |c| c.video.game_subfolders = !c.video.game_subfolders), cx))
            .child(self.toggle_row(g, ui, "rec-name", "Name after app", v.name_after_app, |this, cx| this.edit(cx, |c| c.video.name_after_app = !c.video.name_after_app), cx))
            .child(self.toggle_row(g, ui, "rec-fmp4", "Crash-safe MP4", v.fragmented_mp4, |this, cx| this.edit(cx, |c| c.video.fragmented_mp4 = !c.video.fragmented_mp4), cx))
    }
}
