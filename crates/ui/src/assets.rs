//! Embedded MIT SVG icon assets for GPUI.

use std::borrow::Cow;

use gpui_kit::{AssetSource, Result, SharedString};

pub struct Assets;

impl AssetSource for Assets {
    fn load(&self, path: &str) -> Result<Option<Cow<'static, [u8]>>> {
        let bytes: Option<&'static [u8]> = match path {
            "icons/screenshot.svg" => Some(include_bytes!("../../../assets/icons/screenshot.svg")),
            "icons/replay.svg" => Some(include_bytes!("../../../assets/icons/replay.svg")),
            "icons/record.svg" => Some(include_bytes!("../../../assets/icons/record.svg")),
            "icons/mic.svg" => Some(include_bytes!("../../../assets/icons/mic.svg")),
            "icons/mic_off.svg" => Some(include_bytes!("../../../assets/icons/mic_off.svg")),
            "icons/cam_off.svg" => Some(include_bytes!("../../../assets/icons/cam_off.svg")),
            "icons/gallery.svg" => Some(include_bytes!("../../../assets/icons/gallery.svg")),
            "icons/gear.svg" => Some(include_bytes!("../../../assets/icons/gear.svg")),
            "icons/close.svg" => Some(include_bytes!("../../../assets/icons/close.svg")),
            "icons/window.svg" => Some(include_bytes!("../../../assets/icons/window.svg")),
            "icons/region.svg" => Some(include_bytes!("../../../assets/icons/region.svg")),
            _ => None,
        };
        Ok(bytes.map(Cow::Borrowed))
    }

    fn list(&self, path: &str) -> Result<Vec<SharedString>> {
        if path == "icons" || path.is_empty() {
            Ok(vec![
                "icons/screenshot.svg".into(),
                "icons/replay.svg".into(),
                "icons/record.svg".into(),
                "icons/mic.svg".into(),
                "icons/mic_off.svg".into(),
                "icons/cam_off.svg".into(),
                "icons/gallery.svg".into(),
                "icons/gear.svg".into(),
                "icons/close.svg".into(),
                "icons/window.svg".into(),
                "icons/region.svg".into(),
            ])
        } else {
            Ok(Vec::new())
        }
    }
}
