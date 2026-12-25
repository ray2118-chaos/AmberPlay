//! AmberPlay dark translucent theme and red accent palette (#E53935).

use gpui_kit::{rgba, Rgba};

pub const FONT: &str = "Segoe UI";

pub fn accent() -> Rgba {
    rgba(0xE539_35FF) // AmberPlay red
}

pub fn accent_soft() -> Rgba {
    rgba(0xE539_3533)
}

pub fn bg_dim() -> Rgba {
    rgba(0x0000_0088)
}

pub fn panel() -> Rgba {
    rgba(0x0C0D_10EA)
}

pub fn panel_solid() -> Rgba {
    rgba(0x1113_17FF)
}

pub fn card() -> Rgba {
    rgba(0x1A1D_24FF)
}

pub fn border() -> Rgba {
    rgba(0x2B30_3AFF)
}

pub fn text() -> Rgba {
    rgba(0xF3F4_F6FF)
}

pub fn text_muted() -> Rgba {
    rgba(0x9AA0_ACFF)
}

pub fn ok_green() -> Rgba {
    rgba(0x43A0_47FF)
}
