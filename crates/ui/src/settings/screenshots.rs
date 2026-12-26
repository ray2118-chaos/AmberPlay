//! Screenshots submenu (format, quality slider, clipboard/disk options, folder).

use amberplay_core::config::ImageFormat;
use gpui_kit::prelude::FluentBuilder as _;
use gpui_kit::*;

use crate::app::{Overlay, Ui};
use crate::front::Geo;

impl Overlay {
    pub(super) fn sub_screenshots(&self, g: Geo, ui: Ui, cx: &mut Context<Self>) -> Div {
        let im = self.cfg.read().image.clone();
        div()
            .w_full()
            .flex()
            .flex_col()
            .gap(g.l(14.0))
            .child(
                div()
                    .w_full()
                    .flex()
                    .flex_col()
                    .child(self.field_label(g, "Format:"))
                    .child(
                        div()
                            .w_full()
                            .flex()
                            .gap(g.l(4.0))
                            .child(self.seg_btn(g, ui, ElementId::Name("if-png".into()), "PNG", im.format == ImageFormat::Png, |this, cx| this.edit(cx, |c| c.image.format = ImageFormat::Png), cx))
                            .child(self.seg_btn(g, ui, ElementId::Name("if-jpg".into()), "JPG", im.format == ImageFormat::Jpg, |this, cx| this.edit(cx, |c| c.image.format = ImageFormat::Jpg), cx))
                            .child(self.seg_btn(g, ui, ElementId::Name("if-webp".into()), "WebP", im.format == ImageFormat::Webp, |this, cx| this.edit(cx, |c| c.image.format = ImageFormat::Webp), cx)),
                    ),
            )
            .when(im.format != ImageFormat::Png, |d| {
                d.child(
                    div()
                        .flex()
                        .flex_col()
                        .child(self.field_label(g, "Quality:"))
                        .child(self.slider(
                            g,
                            ui,
                            "img-q",
                            (im.quality.saturating_sub(1) as f32) / 99.0,
                            format!("{}%", im.quality),
                            cx,
                        )),
                )
            })
            .child(self.toggle_row(g, ui, "im-cur", "Capture cursor", im.capture_cursor, |this, cx| this.edit(cx, |c| c.image.capture_cursor = !c.image.capture_cursor), cx))
            .child(self.toggle_row(g, ui, "im-clip", "Copy to clipboard", im.copy_to_clipboard, |this, cx| this.edit(cx, |c| c.image.copy_to_clipboard = !c.image.copy_to_clipboard), cx))
            .child(self.toggle_row(g, ui, "im-disk", "Save to disk", im.save_to_disk, |this, cx| this.edit(cx, |c| c.image.save_to_disk = !c.image.save_to_disk), cx))
            .child(self.toggle_row(g, ui, "im-sub", "Game subfolders", im.game_subfolders, |this, cx| this.edit(cx, |c| c.image.game_subfolders = !c.image.game_subfolders), cx))
            .child(self.path_pick_row(
                g,
                ui,
                "im-dir",
                "Screenshots:",
                "Select Screenshots Folder",
                &im.screenshots_dir,
                |c, p| c.image.screenshots_dir = p,
                cx,
            ))
    }
}
