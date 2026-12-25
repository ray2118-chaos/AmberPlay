//! Hotkey representation supporting keyboard virtual keys and Mouse3/4/5.

use std::fmt;

use serde::{Deserialize, Serialize};

pub const MOD_ALT: u32 = 0x0001;
pub const MOD_CTRL: u32 = 0x0002;
pub const MOD_SHIFT: u32 = 0x0004;
pub const MOD_WIN: u32 = 0x0008;

/// Pseudo virtual-key codes for extra mouse buttons.
pub const VK_MOUSE3: u32 = 0x04; // VK_MBUTTON
pub const VK_MOUSE4: u32 = 0x05; // VK_XBUTTON1
pub const VK_MOUSE5: u32 = 0x06; // VK_XBUTTON2

#[derive(Clone, Copy, Debug, PartialEq, Eq, Hash, Serialize, Deserialize)]
pub struct Hotkey {
    pub mods: u32,
    pub vk: u32,
    pub is_mouse: bool,
}

impl Hotkey {
    pub const fn key(mods: u32, vk: u32) -> Self {
        Self { mods, vk, is_mouse: false }
    }

    pub const fn mouse(mods: u32, vk: u32) -> Self {
        Self { mods, vk, is_mouse: true }
    }

    pub fn parse(spec: &str) -> Result<Self, String> {
        let mut mods = 0u32;
        let mut vk = None;
        let mut is_mouse = false;
        for part in spec.split('+').map(|p| p.trim().to_ascii_lowercase()) {
            match part.as_str() {
                "alt" => mods |= MOD_ALT,
                "ctrl" | "control" => mods |= MOD_CTRL,
                "shift" => mods |= MOD_SHIFT,
                "win" | "super" => mods |= MOD_WIN,
                "mouse3" | "mbutton" => {
                    vk = Some(VK_MOUSE3);
                    is_mouse = true;
                }
                "mouse4" | "xbutton1" => {
                    vk = Some(VK_MOUSE4);
                    is_mouse = true;
                }
                "mouse5" | "xbutton2" => {
                    vk = Some(VK_MOUSE5);
                    is_mouse = true;
                }
                other => {
                    if let Some(code) = vk_from_str(other) {
                        vk = Some(code);
                    } else {
                        return Err(format!("Unknown key token '{other}' in '{spec}'"));
                    }
                }
            }
        }
        let vk = vk.ok_or_else(|| format!("No key specified in '{spec}'"))?;
        Ok(Self { mods, vk, is_mouse })
    }
}

pub fn vk_from_str(s: &str) -> Option<u32> {
    if s.len() == 1 {
        let b = s.as_bytes()[0];
        if b.is_ascii_lowercase() {
            return Some((b - b'a' + b'A') as u32);
        }
        if b.is_ascii_digit() {
            return Some(b as u32);
        }
    }
    if let Some(n) = s.strip_prefix('f').and_then(|r| r.parse::<u32>().ok()) {
        if (1..=24).contains(&n) {
            return Some(0x70 + n - 1);
        }
    }
    match s {
        "printscreen" | "prtsc" => Some(0x2C),
        "space" => Some(0x20),
        "enter" | "return" => Some(0x0D),
        "tab" => Some(0x09),
        "esc" | "escape" => Some(0x1B),
        "insert" => Some(0x2D),
        "delete" => Some(0x2E),
        "home" => Some(0x24),
        "end" => Some(0x23),
        "pageup" => Some(0x21),
        "pagedown" => Some(0x22),
        _ => None,
    }
}

fn vk_name(vk: u32, is_mouse: bool) -> String {
    if is_mouse {
        return match vk {
            VK_MOUSE3 => "Mouse3".into(),
            VK_MOUSE4 => "Mouse4".into(),
            VK_MOUSE5 => "Mouse5".into(),
            _ => format!("Mouse(0x{vk:02X})"),
        };
    }
    match vk {
        0x70..=0x87 => format!("F{}", vk - 0x70 + 1),
        0x41..=0x5A | 0x30..=0x39 => (vk as u8 as char).to_string(),
        0x2C => "PrtSc".into(),
        0x20 => "Space".into(),
        0x0D => "Enter".into(),
        0x09 => "Tab".into(),
        0x1B => "Esc".into(),
        _ => format!("0x{vk:02X}"),
    }
}

impl fmt::Display for Hotkey {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        let mut parts = Vec::new();
        if self.mods & MOD_CTRL != 0 {
            parts.push("Ctrl".to_string());
        }
        if self.mods & MOD_ALT != 0 {
            parts.push("Alt".to_string());
        }
        if self.mods & MOD_SHIFT != 0 {
            parts.push("Shift".to_string());
        }
        if self.mods & MOD_WIN != 0 {
            parts.push("Win".to_string());
        }
        parts.push(vk_name(self.vk, self.is_mouse));
        write!(f, "{}", parts.join("+"))
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn parses_keyboard_and_mouse_hotkeys() {
        let k = Hotkey::parse("ctrl+alt+f10").unwrap();
        assert_eq!(k.to_string(), "Ctrl+Alt+F10");
        assert!(!k.is_mouse);

        let m = Hotkey::parse("mouse4").unwrap();
        assert_eq!(m.to_string(), "Mouse4");
        assert!(m.is_mouse);
    }
}
