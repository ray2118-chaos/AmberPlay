//! Settings Home menu + 8 submenus matched to the GeForce Experience overlay layout
//! (1920x1080 reference coordinates, AmberPlay red `#E53935` accent, minimal labels).

use std::path::Path;
use std::rc::Rc;

use amberplay_core::config::{
    AudioSourceKind, AudioTrackConfig, CaptureMode, ColorMatrix, ColorRange, Config,
    ImageFormat, NvencPreset, RateControlMode, VideoCodec,
};
use amberplay_core::hotkey::{Hotkey, MOD_ALT, MOD_CTRL, MOD_SHIFT, MOD_WIN};
use amberplay_core::paths;
use gpui_kit::prelude::FluentBuilder as _;
use gpui_kit::*;

use crate::app::{Overlay, Ui};
use crate::front::Geo;
use crate::theme::{self, FONT, rgba8};

#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub enum SettingsSection {
    HudLayout,
    Shortcuts,
    Recordings,
    VideoCapture,
    Audio,
    Screenshots,
    Notifications,
    General,
}

struct Row {
    section: SettingsSection,
    label: &'static str,
    icon: &'static str,
    icon_w: f32,
    icon_h: f32,
}

const ROWS: &[Row] = &[
    Row { section: SettingsSection::HudLayout, label: "HUD layout", icon: "menu/hud.svg", icon_w: 28.0, icon_h: 23.0 },
    Row { section: SettingsSection::Shortcuts, label: "Keyboard shortcuts", icon: "menu/keyboard.svg", icon_w: 30.0, icon_h: 19.0 },
    Row { section: SettingsSection::Recordings, label: "Recordings", icon: "menu/record.svg", icon_w: 26.0, icon_h: 25.0 },
    Row { section: SettingsSection::VideoCapture, label: "Video capture", icon: "menu/replay.svg", icon_w: 22.0, icon_h: 27.0 },
    Row { section: SettingsSection::Audio, label: "Audio", icon: "menu/audio.svg", icon_w: 25.0, icon_h: 25.0 },
    Row { section: SettingsSection::Screenshots, label: "Screenshots", icon: "menu/screenshot.svg", icon_w: 25.0, icon_h: 25.0 },
    Row { section: SettingsSection::Notifications, label: "Notifications", icon: "menu/bell.svg", icon_w: 23.0, icon_h: 27.0 },
    Row { section: SettingsSection::General, label: "General", icon: "menu/gear.svg", icon_w: 26.0, icon_h: 26.0 },
];

const SHORTCUT_SLOTS: [(&str, &str); 11] = [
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

type PickFn = Rc<dyn Fn(&mut Overlay, String, &mut Context<Overlay>)>;

fn panel_bg() -> Rgba { rgba8(35, 39, 43, 250) }
fn ctrl_bg() -> Rgba { rgba8(24, 28, 32, 255) }
fn row_border() -> Rgba { rgba8(76, 82, 88, 255) }
fn row_hover_bg() -> Rgba { rgba8(28, 32, 36, 255) }
fn back_bg() -> Rgba { rgba8(58, 63, 69, 255) }
fn back_hover() -> Rgba { rgba8(72, 78, 86, 255) }
fn done_hover() -> Rgba { rgba8(242, 72, 68, 255) }
fn muted() -> Rgba { rgba8(160, 166, 174, 255) }

fn open_dir(path: &Path) {
    let _ = std::fs::create_dir_all(path);
    let _ = std::process::Command::new("explorer").arg(path).spawn();
}

impl Overlay {
    pub fn settings_home_page(&mut self, ui: Ui, window: &mut Window, cx: &mut Context<Self>) -> Div {
        let g = Geo::new(ui, window);
        let accent = ui.c.tint;
        let white = theme::white();
        let active_section = self.selected_section;

        // Left floating "Settings" tile (240x240, solid black).
        let left_card = div()
            .absolute()
            .left(g.x(340.0))
            .top(g.y(160.0))
            .w(g.l(240.0))
            .h(g.l(240.0))
            .bg(rgba8(0, 0, 0, 255))
            .flex()
            .flex_col()
            .items_center()
            .pt(g.l(24.0))
            .gap(g.l(28.0))
            .on_mouse_down(MouseButton::Left, |_, _, cx| cx.stop_propagation())
            .child(div().text_size(g.font(17.9)).font_weight(FontWeight::BOLD).text_color(white).child("Settings"))
            .child(svg().path("menu/gear.svg").w(g.l(96.0)).h(g.l(96.0)).text_color(white));

        // Right button: red "Done" on Home, dark "Back" on any submenu.
        let right_btn = div()
            .id("settings-done")
            .absolute()
            .left(g.x(1340.0))
            .top(g.y(160.0))
            .w(g.l(240.0))
            .h(g.l(76.0))
            .bg(if active_section.is_some() { back_bg() } else { accent })
            .hover(move |s| s.bg(if active_section.is_some() { back_hover() } else { done_hover() }))
            .flex()
            .items_center()
            .justify_center()
            .cursor_pointer()
            .text_size(g.font(18.0))
            .font_weight(FontWeight::BOLD)
            .text_color(white)
            .on_mouse_down(MouseButton::Left, |_, _, cx| cx.stop_propagation())
            .on_click(cx.listener(|this, _, _, cx| this.back(cx)))
            .child(if active_section.is_some() { "Back" } else { "Done" });

        // Centre panel heading + body.
        let (heading, content_body) = match active_section {
            None => ("Home", self.home_list(g, ui, cx)),
            Some(SettingsSection::HudLayout) => ("HUD layout", self.sub_hud(g, ui, cx)),
            Some(SettingsSection::Shortcuts) => ("Keyboard shortcuts", self.sub_shortcuts(g, ui, cx)),
            Some(SettingsSection::Recordings) => ("Recordings", self.sub_recordings(g, ui, cx)),
            Some(SettingsSection::VideoCapture) => ("Video capture", self.sub_video(g, ui, cx)),
            Some(SettingsSection::Audio) => ("Audio", self.sub_audio(g, ui, cx)),
            Some(SettingsSection::Screenshots) => ("Screenshots", self.sub_screenshots(g, ui, cx)),
            Some(SettingsSection::Notifications) => ("Notifications", self.sub_notifications(g, ui, cx)),
            Some(SettingsSection::General) => ("General", self.sub_general(g, ui, cx)),
        };

        let center_panel = div()
            .id("settings-home")
            .absolute()
            .left(g.x(620.0))
            .top(g.y(160.0))
            .w(g.l(680.0))
            .h(g.l(782.0))
            .bg(panel_bg())
            .font_family(FONT)
            .flex()
            .flex_col()
            .on_mouse_down(MouseButton::Left, cx.listener(|this, _, _, cx| {
                this.open_combo = None;
                cx.stop_propagation();
                cx.notify();
            }))
            .child(div().w_full().h(g.l(4.0)).flex_none().bg(accent))
            .child(
                div()
                    .w_full()
                    .flex_none()
                    .px(g.l(40.0))
                    .pt(g.l(28.0))
                    .pb(g.l(18.0))
                    .flex()
                    .items_center()
                    .justify_between()
                    .child(div().text_size(g.font(18.5)).font_weight(FontWeight::BOLD).text_color(white).child(heading))
                    .when(active_section == Some(SettingsSection::Notifications), |d| {
                        let on = self.cfg.read().general.show_notifications;
                        d.child(self.pill_toggle(g, ui, "notif-master", on, |this, cx| {
                            this.edit(cx, |c| c.general.show_notifications = !c.general.show_notifications);
                        }, cx))
                    }),
            )
            .child(
                div()
                    .id("settings-home-scroll")
                    .flex_1()
                    .min_h_0()
                    .overflow_y_scroll()
                    .track_scroll(&self.scroll)
                    .pl(g.l(40.0))
                    .pr(g.l(36.0))
                    .pb(g.l(28.0))
                    .child(content_body),
            );

        let mut root = div()
            .absolute()
            .size_full()
            .child(left_card)
            .child(center_panel)
            .child(right_btn);

        if let Some(slot) = self.editing_hotkey {
            root = root.child(self.hotkey_prompt(g, ui, slot));
        }
        root
    }

    // --- Home list ----------------------------------------------------------

    fn home_list(&self, g: Geo, ui: Ui, cx: &mut Context<Self>) -> Div {
        let accent = ui.c.tint;
        let white = theme::white();
        let hover_b = g.l(3.0);
        let mut col = div().w_full().flex().flex_col().gap(g.l(10.0));
        for (i, row) in ROWS.iter().enumerate() {
            let sec = row.section;
            col = col.child(
                div()
                    .relative()
                    .w_full()
                    .h(g.l(60.0))
                    .flex_none()
                    .child(div().absolute().top_0().left_0().w_full().h_full().border(px(1.0)).border_color(row_border()))
                    .child(
                        div()
                            .id(("settings-row", i))
                            .relative()
                            .w_full()
                            .h_full()
                            .px(g.l(22.0))
                            .flex()
                            .items_center()
                            .gap(g.l(18.0))
                            .cursor_pointer()
                            .border(hover_b)
                            .border_color(rgba8(0, 0, 0, 0))
                            .hover(move |s| s.bg(row_hover_bg()).border_color(accent))
                            .on_mouse_down(MouseButton::Left, |_, _, cx| cx.stop_propagation())
                            .on_click(cx.listener(move |this, _, _, cx| this.open_settings_section(sec, cx)))
                            .child(
                                div()
                                    .w(g.l(32.0))
                                    .flex_none()
                                    .flex()
                                    .items_center()
                                    .justify_center()
                                    .child(svg().path(row.icon).w(g.l(row.icon_w)).h(g.l(row.icon_h)).text_color(white)),
                            )
                            .child(div().text_size(g.font(16.0)).text_color(white).whitespace_nowrap().child(row.label)),
                    ),
            );
        }
        col
    }

    // --- Shared GeForce-style widgets ---------------------------------------

    fn field_label(&self, g: Geo, s: &'static str) -> Div {
        div().mb(g.l(8.0)).text_size(g.font(14.5)).text_color(theme::white()).child(s)
    }

    /// Pill toggle matching GeForce Experience Notifications screenshot (with red accent).
    fn pill_toggle(
        &self,
        g: Geo,
        ui: Ui,
        id: &'static str,
        on: bool,
        on_click: impl Fn(&mut Overlay, &mut Context<Overlay>) + 'static,
        cx: &mut Context<Self>,
    ) -> AnyElement {
        let track_col = if on { rgba8(229, 57, 53, 120) } else { rgba8(70, 76, 84, 255) };
        let knob_col = if on { ui.c.tint } else { rgba8(170, 176, 184, 255) };
        div()
            .id(id)
            .relative()
            .w(g.l(46.0))
            .h(g.l(22.0))
            .flex()
            .items_center()
            .cursor_pointer()
            .on_mouse_down(MouseButton::Left, |_, _, cx| cx.stop_propagation())
            .on_click(cx.listener(move |this, _, _, cx| on_click(this, cx)))
            .child(div().w_full().h(g.l(14.0)).rounded_full().bg(track_col))
            .child(
                div()
                    .absolute()
                    .when(on, |d| d.right_0())
                    .when(!on, |d| d.left_0())
                    .w(g.l(22.0))
                    .h(g.l(22.0))
                    .rounded_full()
                    .bg(knob_col),
            )
            .into_any_element()
    }

    fn toggle_row(
        &self,
        g: Geo,
        ui: Ui,
        id: &'static str,
        label: &'static str,
        on: bool,
        on_click: impl Fn(&mut Overlay, &mut Context<Overlay>) + 'static,
        cx: &mut Context<Self>,
    ) -> Div {
        div()
            .w_full()
            .h(g.l(44.0))
            .flex()
            .items_center()
            .justify_between()
            .child(div().text_size(g.font(14.5)).text_color(rgba8(228, 232, 238, 255)).child(label))
            .child(self.pill_toggle(g, ui, id, on, on_click, cx))
    }

    fn path_row(&self, g: Geo, ui: Ui, id: &'static str, label: &'static str, path: &Path, cx: &mut Context<Self>) -> Div {
        let p_open = path.to_path_buf();
        let accent = ui.c.tint;
        div()
            .w_full()
            .mb(g.l(18.0))
            .flex()
            .flex_col()
            .child(self.field_label(g, label))
            .child(
                div()
                    .w_full()
                    .flex()
                    .gap(g.l(8.0))
                    .child(
                        div()
                            .flex_1()
                            .min_w_0()
                            .h(g.l(44.0))
                            .px(g.l(14.0))
                            .bg(ctrl_bg())
                            .border(px(1.0))
                            .border_color(rgba8(54, 60, 68, 255))
                            .flex()
                            .items_center()
                            .text_size(g.font(14.0))
                            .text_color(theme::white())
                            .child(div().truncate().child(path.to_string_lossy().into_owned())),
                    )
                    .child(
                        div()
                            .id(id)
                            .w(g.l(48.0))
                            .h(g.l(44.0))
                            .bg(ctrl_bg())
                            .border(px(1.0))
                            .border_color(rgba8(64, 70, 78, 255))
                            .hover(move |s| s.border_color(accent))
                            .flex()
                            .items_center()
                            .justify_center()
                            .cursor_pointer()
                            .text_size(g.font(15.0))
                            .text_color(theme::white())
                            .on_mouse_down(MouseButton::Left, |_, _, cx| cx.stop_propagation())
                            .on_click(cx.listener(move |_, _, _, _| open_dir(&p_open)))
                            .child("..."),
                    ),
            )
    }

    fn seg_btn(
        &self,
        g: Geo,
        ui: Ui,
        id: ElementId,
        label: impl Into<SharedString>,
        active: bool,
        on_click: impl Fn(&mut Overlay, &mut Context<Overlay>) + 'static,
        cx: &mut Context<Self>,
    ) -> AnyElement {
        let accent = ui.c.tint;
        div()
            .id(id)
            .flex_1()
            .h(g.l(40.0))
            .bg(if active { accent } else { ctrl_bg() })
            .border(px(1.0))
            .border_color(if active { accent } else { rgba8(56, 62, 70, 255) })
            .hover(move |s| s.border_color(accent))
            .flex()
            .items_center()
            .justify_center()
            .cursor_pointer()
            .text_size(g.font(14.0))
            .when(active, |d| d.font_weight(FontWeight::BOLD))
            .text_color(theme::white())
            .on_mouse_down(MouseButton::Left, |_, _, cx| cx.stop_propagation())
            .on_click(cx.listener(move |this, _, _, cx| on_click(this, cx)))
            .child(label.into())
            .into_any_element()
    }

    #[allow(clippy::too_many_arguments)]
    fn track_bar(
        &self,
        g: Geo,
        ui: Ui,
        id_prefix: &'static str,
        salt: usize,
        frac: f32,
        caption: String,
        on_dec: impl Fn(&mut Overlay, &mut Context<Overlay>) + 'static,
        on_inc: impl Fn(&mut Overlay, &mut Context<Overlay>) + 'static,
        cx: &mut Context<Self>,
    ) -> Div {
        let accent = ui.c.tint;
        let pct = (frac.clamp(0.0, 1.0) * 100.0).round() as usize;
        div()
            .w_full()
            .flex()
            .flex_col()
            .gap(g.l(8.0))
            .child(
                div()
                    .w_full()
                    .flex()
                    .items_center()
                    .gap(g.l(8.0))
                    .child(
                        div()
                            .id((id_prefix, salt * 2))
                            .w(g.l(32.0))
                            .h(g.l(28.0))
                            .bg(ctrl_bg())
                            .border(px(1.0))
                            .border_color(rgba8(56, 62, 70, 255))
                            .hover(move |s| s.border_color(accent))
                            .flex()
                            .items_center()
                            .justify_center()
                            .cursor_pointer()
                            .text_color(theme::white())
                            .on_mouse_down(MouseButton::Left, |_, _, cx| cx.stop_propagation())
                            .on_click(cx.listener(move |this, _, _, cx| on_dec(this, cx)))
                            .child("−"),
                    )
                    .child(
                        div()
                            .relative()
                            .flex_1()
                            .h(g.l(16.0))
                            .flex()
                            .items_center()
                            .child(div().w_full().h(px(2.0)).bg(rgba8(140, 146, 152, 255)))
                            .child(
                                div()
                                    .absolute()
                                    .left_0()
                                    .w(relative(pct as f32 / 100.0))
                                    .h(px(2.0))
                                    .bg(accent),
                            )
                            .child(
                                div()
                                    .absolute()
                                    .left(relative((pct as f32 / 100.0).min(0.985)))
                                    .w(g.l(10.0))
                                    .h(g.l(18.0))
                                    .bg(accent)
                                    .border(px(1.0))
                                    .border_color(rgba8(0, 0, 0, 200)),
                            ),
                    )
                    .child(
                        div()
                            .id((id_prefix, salt * 2 + 1))
                            .w(g.l(32.0))
                            .h(g.l(28.0))
                            .bg(ctrl_bg())
                            .border(px(1.0))
                            .border_color(rgba8(56, 62, 70, 255))
                            .hover(move |s| s.border_color(accent))
                            .flex()
                            .items_center()
                            .justify_center()
                            .cursor_pointer()
                            .text_color(theme::white())
                            .on_mouse_down(MouseButton::Left, |_, _, cx| cx.stop_propagation())
                            .on_click(cx.listener(move |this, _, _, cx| on_inc(this, cx)))
                            .child("+"),
                    ),
            )
            .child(div().w_full().flex().justify_center().text_size(g.font(12.5)).text_color(muted()).child(caption))
    }

    #[allow(clippy::too_many_arguments)]
    fn combo(
        &self,
        g: Geo,
        ui: Ui,
        key: &'static str,
        opts: Vec<(String, String)>,
        selected: &str,
        pick: PickFn,
        cx: &mut Context<Self>,
    ) -> AnyElement {
        let key_s = SharedString::from(key);
        let open = self.open_combo.as_ref() == Some(&key_s);
        let label = opts.iter().find(|(id, _)| id == selected).map(|(_, l)| l.clone()).unwrap_or_else(|| selected.to_string());
        let accent = ui.c.tint;
        let k_toggle = key_s.clone();

        let face = div()
            .id(ElementId::Name(key_s.clone()))
            .w_full()
            .h(g.l(42.0))
            .px(g.l(14.0))
            .bg(ctrl_bg())
            .border(px(1.0))
            .border_color(if open { accent } else { rgba8(56, 62, 70, 255) })
            .hover(move |s| s.border_color(accent))
            .flex()
            .items_center()
            .justify_between()
            .cursor_pointer()
            .text_size(g.font(14.0))
            .text_color(theme::white())
            .on_mouse_down(MouseButton::Left, |_, _, cx| cx.stop_propagation())
            .on_click(cx.listener(move |this, _, _, cx| {
                this.open_combo = if this.open_combo.as_ref() == Some(&k_toggle) { None } else { Some(k_toggle.clone()) };
                cx.notify();
            }))
            .child(div().flex_1().truncate().child(label))
            .child(div().text_size(g.font(11.0)).text_color(muted()).child("▾"));

        let mut wrap = div().relative().w_full().child(face);
        if open {
            let mut list = div()
                .id((key, 999usize))
                .w(g.l(260.0))
                .max_h(g.l(220.0))
                .overflow_y_scroll()
                .bg(rgba8(16, 19, 22, 255))
                .border(px(1.0))
                .border_color(accent)
                .flex()
                .flex_col()
                .on_mouse_down(MouseButton::Left, |_, _, cx| cx.stop_propagation());
            for (i, (id, text)) in opts.into_iter().enumerate() {
                let pick = pick.clone();
                let is_sel = id == selected;
                list = list.child(
                    div()
                        .id((key, i))
                        .w_full()
                        .h(g.l(34.0))
                        .px(g.l(12.0))
                        .flex()
                        .items_center()
                        .cursor_pointer()
                        .text_size(g.font(13.5))
                        .when(is_sel, |d| d.bg(rgba8(229, 57, 53, 55)).text_color(theme::white()).font_weight(FontWeight::BOLD))
                        .when(!is_sel, |d| d.text_color(rgba8(220, 224, 230, 255)).hover(|s| s.bg(rgba8(255, 255, 255, 18))))
                        .on_click(cx.listener(move |this, _, _, cx| {
                            this.open_combo = None;
                            pick(this, id.clone(), cx);
                            cx.notify();
                        }))
                        .child(div().truncate().child(text)),
                );
            }
            wrap = wrap.child(deferred(anchored().snap_to_window().child(list)).with_priority(3));
        }
        wrap.into_any_element()
    }

    // --- 8 Submenus ---------------------------------------------------------

    fn sub_video(&self, g: Geo, ui: Ui, cx: &mut Context<Self>) -> Div {
        let v = self.cfg.read().video.clone();
        let secs = v.replay_seconds;
        let mbps = (v.bitrate_kbps / 1000).max(1);
        let q_mode = match (v.bitrate_kbps, v.fps) {
            (8000, 30) => "low",
            (16000, 60) => "med",
            (30000, 60) => "high",
            _ => "custom",
        };
        let cap_id = match v.capture_mode {
            CaptureMode::Auto => "auto",
            CaptureMode::ForceWgc => "wgc",
            CaptureMode::ForceDxgi => "dxgi",
            CaptureMode::SpecificWindow => "window",
        };
        let codec_id = match v.codec {
            VideoCodec::H264 => "h264",
            VideoCodec::Hevc => "hevc",
            VideoCodec::Av1 => "av1",
            VideoCodec::Auto => "auto",
        };
        let preset_id = match v.nvenc_preset {
            NvencPreset::P1 => "p1",
            NvencPreset::P2 => "p2",
            NvencPreset::P3 => "p3",
            NvencPreset::P4 => "p4",
            NvencPreset::P5 => "p5",
            NvencPreset::P6 => "p6",
            NvencPreset::P7 => "p7",
        };

        div()
            .w_full()
            .flex()
            .flex_col()
            .gap(g.l(18.0))
            // Instant Replay length.
            .child(
                div().w_full().flex().flex_col()
                    .child(self.field_label(g, "Instant Replay length:"))
                    .child(self.track_bar(
                        g, ui, "rp-len", 0, (secs as f32) / 600.0,
                        format!("{}m {}s", secs / 60, secs % 60),
                        |this, cx| this.edit(cx, |c| c.video.replay_seconds = c.video.replay_seconds.saturating_sub(15).max(5)),
                        |this, cx| this.edit(cx, |c| c.video.replay_seconds = (c.video.replay_seconds + 15).min(3600)),
                        cx,
                    )),
            )
            // Quality presets row.
            .child(
                div().w_full().flex().flex_col()
                    .child(self.field_label(g, "Quality:"))
                    .child(
                        div().w_full().flex().gap(g.l(4.0))
                            .child(self.seg_btn(g, ui, ElementId::Name("q-low".into()), "Low", q_mode == "low", |this, cx| this.edit(cx, |c| { c.video.bitrate_kbps = 8000; c.video.fps = 30; }), cx))
                            .child(self.seg_btn(g, ui, ElementId::Name("q-med".into()), "Medium", q_mode == "med", |this, cx| this.edit(cx, |c| { c.video.bitrate_kbps = 16000; c.video.fps = 60; }), cx))
                            .child(self.seg_btn(g, ui, ElementId::Name("q-high".into()), "High", q_mode == "high", |this, cx| this.edit(cx, |c| { c.video.bitrate_kbps = 30000; c.video.fps = 60; }), cx))
                            .child(self.seg_btn(g, ui, ElementId::Name("q-cus".into()), "Custom", q_mode == "custom", |_, _| {}, cx)),
                    ),
            )
            // Capture mode + Frame rate (2 columns).
            .child(
                div().w_full().flex().gap(g.l(16.0))
                    .child(div().flex_1().flex().flex_col().child(self.field_label(g, "Capture mode:")).child(self.combo(
                        g, ui, "cap_mode",
                        vec![("auto".into(), "Auto (DXGI ↔ WGC)".into()), ("wgc".into(), "WGC (Game / dGPU)".into()), ("dxgi".into(), "DXGI (Desktop)".into()), ("window".into(), "Specific window".into())],
                        cap_id,
                        Rc::new(|this, id, cx| this.edit(cx, |c| c.video.capture_mode = match id.as_str() { "wgc" => CaptureMode::ForceWgc, "dxgi" => CaptureMode::ForceDxgi, "window" => CaptureMode::SpecificWindow, _ => CaptureMode::Auto })),
                        cx,
                    )))
                    .child(div().flex_1().flex().flex_col().child(self.field_label(g, "Frame rate:")).child(self.combo(
                        g, ui, "fps_pick",
                        vec![("30".into(), "30 FPS".into()), ("60".into(), "60 FPS".into()), ("90".into(), "90 FPS".into()), ("120".into(), "120 FPS".into()), ("144".into(), "144 FPS".into()), ("240".into(), "240 FPS".into())],
                        &v.fps.to_string(),
                        Rc::new(|this, id, cx| if let Ok(f) = id.parse::<u32>() { this.edit(cx, |c| c.video.fps = f); }),
                        cx,
                    ))),
            )
            // Bit rate / CQP bar.
            .child(
                div().w_full().flex().flex_col()
                    .child(self.field_label(g, if v.rate_control == RateControlMode::Cqp { "CQP quality:" } else { "Bit rate:" }))
                    .child(if v.rate_control == RateControlMode::Cqp {
                        self.track_bar(g, ui, "cqp-br", 0, v.cqp_quality as f32 / 100.0, format!("{}%", v.cqp_quality),
                            |this, cx| this.edit(cx, |c| c.video.cqp_quality = c.video.cqp_quality.saturating_sub(1).max(1)),
                            |this, cx| this.edit(cx, |c| c.video.cqp_quality = (c.video.cqp_quality + 1).min(100)),
                            cx)
                    } else {
                        self.track_bar(g, ui, "vid-br", 0, mbps as f32 / 130.0, format!("{mbps} Mbps"),
                            |this, cx| this.edit(cx, |c| c.video.bitrate_kbps = c.video.bitrate_kbps.saturating_sub(1000).max(1000)),
                            |this, cx| this.edit(cx, |c| c.video.bitrate_kbps = (c.video.bitrate_kbps + 1000).min(200_000)),
                            cx)
                    }),
            )
            // Codec + Preset.
            .child(
                div().w_full().flex().gap(g.l(16.0))
                    .child(div().flex_1().flex().flex_col().child(self.field_label(g, "Codec:")).child(self.combo(
                        g, ui, "v_codec",
                        vec![("h264".into(), "H.264".into()), ("hevc".into(), "HEVC".into()), ("av1".into(), "AV1".into()), ("auto".into(), "Auto".into())],
                        codec_id,
                        Rc::new(|this, id, cx| this.edit(cx, |c| c.video.codec = match id.as_str() { "hevc" => VideoCodec::Hevc, "av1" => VideoCodec::Av1, "auto" => VideoCodec::Auto, _ => VideoCodec::H264 })),
                        cx,
                    )))
                    .child(div().flex_1().flex().flex_col().child(self.field_label(g, "NVENC preset:")).child(self.combo(
                        g, ui, "nv_preset",
                        vec![("p1".into(), "P1".into()), ("p2".into(), "P2".into()), ("p3".into(), "P3".into()), ("p4".into(), "P4".into()), ("p5".into(), "P5".into()), ("p6".into(), "P6".into()), ("p7".into(), "P7".into())],
                        preset_id,
                        Rc::new(|this, id, cx| this.edit(cx, |c| c.video.nvenc_preset = match id.as_str() { "p1" => NvencPreset::P1, "p2" => NvencPreset::P2, "p3" => NvencPreset::P3, "p5" => NvencPreset::P5, "p6" => NvencPreset::P6, "p7" => NvencPreset::P7, _ => NvencPreset::P4 })),
                        cx,
                    ))),
            )
            // Rate control.
            .child(
                div().w_full().flex().gap(g.l(4.0))
                    .child(self.seg_btn(g, ui, ElementId::Name("rc-vbr".into()), "VBR", v.rate_control == RateControlMode::Vbr, |this, cx| this.edit(cx, |c| c.video.rate_control = RateControlMode::Vbr), cx))
                    .child(self.seg_btn(g, ui, ElementId::Name("rc-cbr".into()), "CBR", v.rate_control == RateControlMode::Cbr, |this, cx| this.edit(cx, |c| c.video.rate_control = RateControlMode::Cbr), cx))
                    .child(self.seg_btn(g, ui, ElementId::Name("rc-cqp".into()), "CQP", v.rate_control == RateControlMode::Cqp, |this, cx| this.edit(cx, |c| c.video.rate_control = RateControlMode::Cqp), cx)),
            )
            // Color range & matrix.
            .child(
                div().w_full().flex().gap(g.l(4.0))
                    .child(self.seg_btn(g, ui, ElementId::Name("cr-lim".into()), "Limited", v.color_range == ColorRange::Limited, |this, cx| this.edit(cx, |c| c.video.color_range = ColorRange::Limited), cx))
                    .child(self.seg_btn(g, ui, ElementId::Name("cr-full".into()), "Full", v.color_range == ColorRange::Full, |this, cx| this.edit(cx, |c| c.video.color_range = ColorRange::Full), cx))
                    .child(self.seg_btn(g, ui, ElementId::Name("cm-709".into()), "BT.709", v.color_matrix == ColorMatrix::Bt709, |this, cx| this.edit(cx, |c| c.video.color_matrix = ColorMatrix::Bt709), cx))
                    .child(self.seg_btn(g, ui, ElementId::Name("cm-601".into()), "BT.601", v.color_matrix == ColorMatrix::Bt601, |this, cx| this.edit(cx, |c| c.video.color_matrix = ColorMatrix::Bt601), cx)),
            )
            .child(self.toggle_row(g, ui, "as-tog", "Auto-switch DXGI ↔ WGC", v.auto_switch.enabled, |this, cx| this.edit(cx, |c| c.video.auto_switch.enabled = !c.video.auto_switch.enabled), cx))
            .child(self.toggle_row(g, ui, "cur-tog", "Capture cursor", v.capture_cursor, |this, cx| this.edit(cx, |c| c.video.capture_cursor = !c.video.capture_cursor), cx))
    }

    fn sub_hud(&self, g: Geo, ui: Ui, cx: &mut Context<Self>) -> Div {
        let gen = self.cfg.read().general.clone();
        let dot_x = (gen.hud_x.clamp(0.03, 0.94) * 100.0).round() / 100.0;
        let dot_y = (gen.hud_y.clamp(0.04, 0.90) * 100.0).round() / 100.0;
        div()
            .w_full()
            .flex()
            .flex_col()
            .gap(g.l(20.0))
            .child(self.toggle_row(g, ui, "hud-on", "Status indicator", gen.hud_enabled, |this, cx| {
                this.edit(cx, |c| c.general.hud_enabled = !c.general.hud_enabled);
            }, cx))
            .child(
                div().w_full().flex().gap(g.l(24.0))
                    // Left controls.
                    .child(
                        div().flex_1().flex().flex_col().gap(g.l(16.0))
                            .child(div().flex().flex_col()
                                .child(self.field_label(g, "Position X:"))
                                .child(self.track_bar(g, ui, "hud-x", 0, gen.hud_x, format!("{}%", (gen.hud_x * 100.0).round() as i32),
                                    |this, cx| this.edit(cx, |c| c.general.hud_x = (c.general.hud_x - 0.05).max(0.0)),
                                    |this, cx| this.edit(cx, |c| c.general.hud_x = (c.general.hud_x + 0.05).min(1.0)),
                                    cx)))
                            .child(div().flex().flex_col()
                                .child(self.field_label(g, "Position Y:"))
                                .child(self.track_bar(g, ui, "hud-y", 0, gen.hud_y, format!("{}%", (gen.hud_y * 100.0).round() as i32),
                                    |this, cx| this.edit(cx, |c| c.general.hud_y = (c.general.hud_y - 0.05).max(0.0)),
                                    |this, cx| this.edit(cx, |c| c.general.hud_y = (c.general.hud_y + 0.05).min(1.0)),
                                    cx)))
                            .child(div().flex().flex_col()
                                .child(self.field_label(g, "Size:"))
                                .child(div().flex().gap(g.l(6.0))
                                    .child(self.seg_btn(g, ui, ElementId::Name("hs-s".into()), "12px", (gen.hud_size_px - 12.0).abs() < 1.0, |this, cx| this.edit(cx, |c| c.general.hud_size_px = 12.0), cx))
                                    .child(self.seg_btn(g, ui, ElementId::Name("hs-m".into()), "20px", (gen.hud_size_px - 20.0).abs() < 1.0, |this, cx| this.edit(cx, |c| c.general.hud_size_px = 20.0), cx))
                                    .child(self.seg_btn(g, ui, ElementId::Name("hs-l".into()), "32px", (gen.hud_size_px - 32.0).abs() < 1.0, |this, cx| this.edit(cx, |c| c.general.hud_size_px = 32.0), cx)))),
                    )
                    // Right monitor preview.
                    .child(
                        div().w(g.l(260.0)).flex_none().flex().flex_col().items_center().justify_center()
                            .child(
                                div().relative().w(g.l(250.0)).h(g.l(150.0)).bg(rgba8(20, 26, 40, 255)).border(g.l(4.0)).border_color(rgba8(10, 12, 16, 255))
                                    .when(gen.hud_enabled, |d| {
                                        d.child(div().absolute().left(relative(dot_x)).top(relative(dot_y)).w(g.l(12.0)).h(g.l(12.0)).rounded_full().bg(ui.c.tint))
                                    }),
                            )
                            .child(div().w(g.l(16.0)).h(g.l(18.0)).bg(rgba8(14, 16, 20, 255)))
                            .child(div().w(g.l(84.0)).h(g.l(6.0)).bg(rgba8(14, 16, 20, 255))),
                    ),
            )
    }

    fn sub_recordings(&self, g: Geo, ui: Ui, cx: &mut Context<Self>) -> Div {
        let v = self.cfg.read().video.clone();
        div()
            .w_full()
            .flex()
            .flex_col()
            .child(self.path_row(g, ui, "rec-dir", "Recordings:", &v.recordings_dir, cx))
            .child(self.path_row(g, ui, "rp-dir", "Replays:", &v.replays_dir, cx))
            .child(self.toggle_row(g, ui, "rec-sub", "Game subfolders", v.game_subfolders, |this, cx| this.edit(cx, |c| c.video.game_subfolders = !c.video.game_subfolders), cx))
            .child(self.toggle_row(g, ui, "rec-name", "Name after app", v.name_after_app, |this, cx| this.edit(cx, |c| c.video.name_after_app = !c.video.name_after_app), cx))
            .child(self.toggle_row(g, ui, "rec-fmp4", "Crash-safe MP4", v.fragmented_mp4, |this, cx| this.edit(cx, |c| c.video.fragmented_mp4 = !c.video.fragmented_mp4), cx))
    }

    fn sub_shortcuts(&self, g: Geo, ui: Ui, cx: &mut Context<Self>) -> Div {
        let cfg = self.cfg.read().clone();
        let accent = ui.c.tint;
        let mut col = div().w_full().flex().flex_col().gap(g.l(6.0));
        if let Some(ref err) = self.shortcut_error {
            col = col.child(div().px(g.l(12.0)).py(g.l(8.0)).mb(g.l(6.0)).bg(rgba8(229, 57, 53, 40)).border(px(1.0)).border_color(accent).text_size(g.font(13.0)).text_color(theme::white()).child(err.clone()));
        }
        for (i, (slot, label)) in SHORTCUT_SLOTS.into_iter().enumerate() {
            let hk = get_shortcut(&cfg, slot).map(|h| h.to_string()).unwrap_or_else(|| "None".into());
            let editing = self.editing_hotkey == Some(slot);
            col = col.child(
                div().w_full().h(g.l(42.0)).flex().items_center().justify_between()
                    .child(div().text_size(g.font(14.5)).text_color(rgba8(228, 232, 238, 255)).child(label))
                    .child(
                        div()
                            .id(("hk-btn", i))
                            .min_w(g.l(148.0))
                            .h(g.l(34.0))
                            .px(g.l(12.0))
                            .bg(ctrl_bg())
                            .border(px(1.0))
                            .border_color(if editing { accent } else { rgba8(60, 66, 74, 255) })
                            .hover(move |s| s.border_color(accent))
                            .flex()
                            .items_center()
                            .justify_center()
                            .cursor_pointer()
                            .text_size(g.font(13.5))
                            .text_color(if editing { accent } else if hk == "None" { muted() } else { theme::white() })
                            .on_mouse_down(MouseButton::Left, |_, _, cx| cx.stop_propagation())
                            .on_click(cx.listener(move |this, _, _, cx| this.begin_hotkey_capture(slot, cx)))
                            .child(if editing { "Press keys...".into() } else { hk }),
                    ),
            );
        }
        col
    }

    fn sub_audio(&self, g: Geo, ui: Ui, cx: &mut Context<Self>) -> Div {
        let a = self.cfg.read().audio.clone();
        let mut col = div().w_full().flex().flex_col().gap(g.l(10.0));
        col = col.child(self.toggle_row(g, ui, "aud-mute", "Mute microphone", a.mic_muted, |this, cx| {
            let m = { let mut c = this.cfg.write(); c.audio.mic_muted = !c.audio.mic_muted; let _ = c.save(); c.audio.mic_muted };
            this.send(amberplay_core::EngineCommand::SetMicMuted(m));
            cx.notify();
        }, cx));
        col = col.child(self.toggle_row(g, ui, "aud-mix", "Single mixed track", a.mix_single_track, |this, cx| {
            this.edit(cx, |c| c.audio.mix_single_track = !c.audio.mix_single_track);
        }, cx));

        // Add track bar.
        let mut opts = vec![
            ("desktop".into(), "Desktop audio".into()),
            ("mic".into(), "Microphone".into()),
        ];
        for app in &self.audio_apps {
            opts.push((format!("app:{app}"), app.clone()));
        }
        col = col.child(
            div().w_full().flex().gap(g.l(8.0)).mt(g.l(6.0))
                .when(a.tracks.len() < 6, |d| {
                    d.child(div().flex_1().child(self.combo(
                        g, ui, "add_track", opts, "+ Add track",
                        Rc::new(|this, id, cx| {
                            let tr = if id == "desktop" {
                                AudioTrackConfig::default()
                            } else if id == "mic" {
                                AudioTrackConfig::default_mic()
                            } else if let Some(app) = id.strip_prefix("app:") {
                                AudioTrackConfig { name: app.to_string(), source: AudioSourceKind::App, app_target: app.to_string(), volume: 1.0, muted: false, is_ptt_controlled: false }
                            } else { return };
                            this.edit(cx, |c| if c.audio.tracks.len() < 6 { c.audio.tracks.push(tr); });
                        }),
                        cx,
                    )))
                })
                .child(div().w(g.l(100.0)).child(self.seg_btn(g, ui, ElementId::Name("aud-ref".into()), "Refresh", false, |this, cx| this.refresh_audio(cx), cx))),
        );

        for (idx, t) in a.tracks.iter().enumerate() {
            let pct = (t.volume * 100.0).round() as i32;
            col = col.child(
                div().w_full().p(g.l(10.0)).bg(ctrl_bg()).border(px(1.0)).border_color(rgba8(50, 56, 64, 255)).flex().items_center().justify_between().gap(g.l(8.0))
                    .child(div().flex_1().min_w_0().text_size(g.font(13.5)).text_color(theme::white()).truncate().child(format!("T{} · {}", idx + 1, t.name)))
                    .child(div().w(g.l(58.0)).child(self.seg_btn(g, ui, ("am", idx).into(), "Mute", t.muted, move |this, cx| this.edit(cx, |c| if let Some(tr) = c.audio.tracks.get_mut(idx) { tr.muted = !tr.muted; }), cx)))
                    .child(div().w(g.l(52.0)).child(self.seg_btn(g, ui, ("ap", idx).into(), "PTT", t.is_ptt_controlled, move |this, cx| this.edit(cx, |c| if let Some(tr) = c.audio.tracks.get_mut(idx) { tr.is_ptt_controlled = !tr.is_ptt_controlled; }), cx)))
                    .child(div().w(g.l(46.0)).text_size(g.font(12.5)).text_color(muted()).child(format!("{pct}%")))
                    .child(div().w(g.l(36.0)).child(self.seg_btn(g, ui, ("ar", idx).into(), "×", false, move |this, cx| this.edit(cx, |c| if idx < c.audio.tracks.len() { c.audio.tracks.remove(idx); }), cx))),
            );
        }
        col
    }

    fn sub_screenshots(&self, g: Geo, ui: Ui, cx: &mut Context<Self>) -> Div {
        let im = self.cfg.read().image.clone();
        div()
            .w_full()
            .flex()
            .flex_col()
            .gap(g.l(14.0))
            .child(
                div().w_full().flex().flex_col()
                    .child(self.field_label(g, "Format:"))
                    .child(div().w_full().flex().gap(g.l(4.0))
                        .child(self.seg_btn(g, ui, ElementId::Name("if-png".into()), "PNG", im.format == ImageFormat::Png, |this, cx| this.edit(cx, |c| c.image.format = ImageFormat::Png), cx))
                        .child(self.seg_btn(g, ui, ElementId::Name("if-jpg".into()), "JPG", im.format == ImageFormat::Jpg, |this, cx| this.edit(cx, |c| c.image.format = ImageFormat::Jpg), cx))
                        .child(self.seg_btn(g, ui, ElementId::Name("if-webp".into()), "WebP", im.format == ImageFormat::Webp, |this, cx| this.edit(cx, |c| c.image.format = ImageFormat::Webp), cx))),
            )
            .when(im.format != ImageFormat::Png, |d| {
                d.child(div().flex().flex_col().child(self.field_label(g, "Quality:")).child(self.track_bar(
                    g, ui, "img-q", 0, im.quality as f32 / 100.0, format!("{}%", im.quality),
                    |this, cx| this.edit(cx, |c| c.image.quality = c.image.quality.saturating_sub(5).max(1)),
                    |this, cx| this.edit(cx, |c| c.image.quality = (c.image.quality + 5).min(100)),
                    cx,
                )))
            })
            .child(self.toggle_row(g, ui, "im-cur", "Capture cursor", im.capture_cursor, |this, cx| this.edit(cx, |c| c.image.capture_cursor = !c.image.capture_cursor), cx))
            .child(self.toggle_row(g, ui, "im-clip", "Copy to clipboard", im.copy_to_clipboard, |this, cx| this.edit(cx, |c| c.image.copy_to_clipboard = !c.image.copy_to_clipboard), cx))
            .child(self.toggle_row(g, ui, "im-disk", "Save to disk", im.save_to_disk, |this, cx| this.edit(cx, |c| c.image.save_to_disk = !c.image.save_to_disk), cx))
            .child(self.toggle_row(g, ui, "im-sub", "Game subfolders", im.game_subfolders, |this, cx| this.edit(cx, |c| c.image.game_subfolders = !c.image.game_subfolders), cx))
            .child(self.path_row(g, ui, "im-dir", "Screenshots:", &im.screenshots_dir, cx))
    }

    fn sub_notifications(&self, g: Geo, ui: Ui, cx: &mut Context<Self>) -> Div {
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

    fn sub_general(&self, g: Geo, ui: Ui, cx: &mut Context<Self>) -> Div {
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
            .child(div().pt(g.l(14.0)).text_size(g.font(12.5)).text_color(muted()).child(format!("{} v{} · {} · GPL-3.0-only", amberplay_core::APP_NAME, amberplay_core::APP_VERSION, amberplay_core::APP_PUBLISHER)))
    }

    fn hotkey_prompt(&self, g: Geo, ui: Ui, slot: &'static str) -> Div {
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
                    .bg(panel_bg())
                    .border(px(2.0))
                    .border_color(ui.c.tint)
                    .flex()
                    .flex_col()
                    .items_center()
                    .gap(g.l(12.0))
                    .child(div().text_size(g.font(16.0)).font_weight(FontWeight::BOLD).text_color(theme::white()).child(name))
                    .child(div().px(g.l(18.0)).py(g.l(8.0)).bg(ctrl_bg()).border(px(1.0)).border_color(row_border()).text_size(g.font(18.0)).font_weight(FontWeight::BOLD).text_color(ui.c.tint).child(cur))
                    .child(div().text_size(g.font(12.0)).text_color(muted()).child("Esc to cancel · Backspace to clear")),
            )
    }
}
