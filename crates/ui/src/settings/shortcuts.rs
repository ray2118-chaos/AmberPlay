//! Keyboard shortcuts submenu + key capture helpers.

use amberplay_core::config::Config;
use amberplay_core::hotkey::{Hotkey, MOD_ALT, MOD_CTRL, MOD_SHIFT, MOD_WIN};
use gpui_kit::*;

use crate::app::{Overlay, Ui};
use crate::front::Geo;
use crate::settings::widgets;
use crate::theme::{self, rgba8};

pub const SHORTCUT_SLOTS: [(&str, &str); 11] = [
    ("toggle_overlay", "Show / Hide overlay"),
    ("toggle_recording", "Start / Stop recording"),
    ("pause_recording", "Pause / Resume"),
    ("toggle_replay", "Instant Replay on / off"),
    ("save_replay", "Save Instant Replay"),
    ("save_replay_1min", "Save last 1 min"),
    ("save_replay_10min", "Save last 10 min"),
    ("screenshot_monitor", "Screenshot"),
    ("screenshot_window", "Screenshot window"),
    ("toggle_mic_mute", "Mute microphone"),
    ("push_to_talk", "Push-to-talk"),
];

pub fn vk_from_key_name(name: &str) -> Option<u32> {
    let lower = name.to_ascii_lowercase();
    if lower.len() == 1 {
        let b = lower.as_bytes()[0];
        if b.is_ascii_lowercase() {
            return Some((b - b'a' + b'A') as u32);
        }
        if b.is_ascii_digit() {
            return Some(b as u32);
        }
    }
    if let Some(n) = lower.strip_prefix('f').and_then(|r| r.parse::<u32>().ok()) {
        if (1..=24).contains(&n) {
            return Some(0x70 + n - 1);
        }
    }
    match lower.as_str() {
        "printscreen" | "prtsc" => Some(0x2C),
        "space" => Some(0x20),
        "enter" | "return" => Some(0x0D),
        "tab" => Some(0x09),
        "insert" => Some(0x2D),
        "delete" => Some(0x2E),
        "home" => Some(0x24),
        "end" => Some(0x23),
        "pageup" => Some(0x21),
        "pagedown" => Some(0x22),
        _ => None,
    }
}

pub fn mods_from_gpui(m: &Modifiers) -> u32 {
    (if m.alt { MOD_ALT } else { 0 })
        | (if m.control { MOD_CTRL } else { 0 })
        | (if m.shift { MOD_SHIFT } else { 0 })
        | (if m.platform { MOD_WIN } else { 0 })
}

fn get_shortcut(c: &Config, slot: &str) -> Option<Hotkey> {
    match slot {
        "toggle_overlay" => c.shortcuts.toggle_overlay,
        "toggle_recording" => c.shortcuts.toggle_recording,
        "pause_recording" => c.shortcuts.pause_recording,
        "toggle_replay" => c.shortcuts.toggle_replay,
        "save_replay" => c.shortcuts.save_replay,
        "save_replay_1min" => c.shortcuts.save_replay_1min,
        "save_replay_10min" => c.shortcuts.save_replay_10min,
        "screenshot_monitor" => c.shortcuts.screenshot_monitor,
        "screenshot_window" => c.shortcuts.screenshot_window,
        "toggle_mic_mute" => c.shortcuts.toggle_mic_mute,
        "push_to_talk" => c.shortcuts.push_to_talk,
        _ => None,
    }
}

impl Overlay {
    pub(super) fn sub_shortcuts(&self, g: Geo, ui: Ui, cx: &mut Context<Self>) -> Div {
        let cfg = self.cfg.read().clone();
        let accent = ui.c.tint;
        let mut col = div().w_full().flex().flex_col().gap(g.l(6.0));
        if let Some(ref err) = self.shortcut_error {
            col = col.child(
                div()
                    .px(g.l(12.0))
                    .py(g.l(8.0))
                    .mb(g.l(6.0))
                    .bg(theme::with_alpha(accent, 40))
                    .border(px(1.0))
                    .border_color(accent)
                    .text_size(g.font(13.0))
                    .text_color(theme::white())
                    .child(err.clone()),
            );
        }
        for (i, (slot, label)) in SHORTCUT_SLOTS.into_iter().enumerate() {
            let hk = get_shortcut(&cfg, slot).map(|h| h.to_string()).unwrap_or_else(|| "None".into());
            let editing = self.editing_hotkey == Some(slot);
            col = col.child(
                div()
                    .w_full()
                    .h(g.l(42.0))
                    .flex()
                    .items_center()
                    .justify_between()
                    .child(div().text_size(g.font(14.5)).text_color(rgba8(228, 232, 238, 255)).child(label))
                    .child(
                        div()
                            .id(("hk-btn", i))
                            .min_w(g.l(148.0))
                            .h(g.l(34.0))
                            .px(g.l(12.0))
                            .bg(widgets::ctrl_bg())
                            .border(px(1.0))
                            .border_color(if editing { accent } else { rgba8(60, 66, 74, 255) })
                            .hover(move |s| s.border_color(accent))
                            .flex()
                            .items_center()
                            .justify_center()
                            .cursor_pointer()
                            .text_size(g.font(13.5))
                            .text_color(if editing { accent } else if hk == "None" { widgets::muted() } else { theme::white() })
                            .on_mouse_down(MouseButton::Left, |_, _, cx| cx.stop_propagation())
                            .on_click(cx.listener(move |this, _, _, cx| this.begin_hotkey_capture(slot, cx)))
                            .child(if editing { "Press keys...".into() } else { hk }),
                    ),
            );
        }
        col
    }

    pub(super) fn hotkey_prompt(&self, g: Geo, ui: Ui, slot: &'static str) -> Div {
        let name = SHORTCUT_SLOTS.iter().find(|(s, _)| *s == slot).map(|(_, n)| *n).unwrap_or(slot);
        let cur = get_shortcut(&self.cfg.read(), slot).map(|h| h.to_string()).unwrap_or_else(|| "None".into());
        div()
            .absolute()
            .size_full()
            .bg(rgba8(0, 0, 0, 165))
            .flex()
            .items_center()
            .justify_center()
            .on_mouse_down(MouseButton::Left, |_, _, cx| cx.stop_propagation())
            .child(
                div()
                    .w(g.l(420.0))
                    .p(g.l(24.0))
                    .bg(widgets::panel_bg())
                    .border(px(2.0))
                    .border_color(ui.c.tint)
                    .flex()
                    .flex_col()
                    .items_center()
                    .gap(g.l(12.0))
                    .child(div().text_size(g.font(16.0)).font_weight(FontWeight::BOLD).text_color(theme::white()).child(name))
                    .child(
                        div()
                            .px(g.l(18.0))
                            .py(g.l(8.0))
                            .bg(widgets::ctrl_bg())
                            .border(px(1.0))
                            .border_color(widgets::row_border())
                            .text_size(g.font(18.0))
                            .font_weight(FontWeight::BOLD)
                            .text_color(ui.c.tint)
                            .child(cur),
                    )
                    .child(div().text_size(g.font(12.0)).text_color(widgets::muted()).child("Esc to cancel · Backspace to clear")),
            )
    }
}
