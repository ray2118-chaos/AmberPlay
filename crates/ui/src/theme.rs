//! AmberPlay transparent overlay theme (sharp corners, translucent black panels, #E53935 red accent).

use gpui_kit::{rgba, Rgba};

pub const FONT: &str = "Segoe UI";

pub fn accent() -> Rgba {
    rgba(0xE539_35FF) // AmberPlay red
}

pub fn accent_soft() -> Rgba {
    rgba(0xE539_3533)
}

pub fn bg_dim() -> Rgba {
    rgba(0x0000_0080) // 50% dimmed transparent backdrop
}

pub fn top_bar() -> Rgba {
    rgba(0x0000_00EB) // 92% black top bar
}

pub fn panel() -> Rgba {
    rgba(0x0000_00DE) // 87% translucent black panel
}

pub fn panel_solid() -> Rgba {
    rgba(0x0000_00FF) // Solid black on hover/open
}

pub fn hairline() -> Rgba {
    rgba(0x2828_28FF)
}

pub fn card() -> Rgba {
    rgba(0x1618_1DFF)
}

pub fn border() -> Rgba {
    rgba(0x2B30_3AFF)
}

pub fn text() -> Rgba {
    rgba(0xFFFF_FFFF)
}

pub fn text_status() -> Rgba {
    rgba(0x9191_91FF)
}

pub fn text_hotkey() -> Rgba {
    rgba(0x8080_80FF)
}

pub fn text_muted() -> Rgba {
    rgba(0x9AA0_ACFF)
}

pub fn ok_green() -> Rgba {
    rgba(0x43A0_47FF)
}
