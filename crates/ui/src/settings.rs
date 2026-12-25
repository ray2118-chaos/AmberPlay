//! AmberPlay Settings UI — sharp dark theme matched to the `runitback` overlay
//! with AmberPlay red (`#E53935`) accents and live backend wiring.

use std::path::Path;
use std::rc::Rc;

use amberplay_core::config::{
    AudioSourceKind, AudioTrackConfig, CaptureMode, ColorMatrix, ColorRange, Config,
    GpuPreference, ImageFormat, NvencPreset, RateControlMode, VideoCodec,
};
use amberplay_core::hotkey::{Hotkey, MOD_ALT, MOD_CTRL, MOD_SHIFT, MOD_WIN};
use amberplay_core::paths;
use gpui_kit::prelude::FluentBuilder as _;
use gpui_kit::*;

use crate::app::{Overlay, Ui};
use crate::front::Geo;
use crate::theme::{FONT, rgba8};

#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub enum SettingsTab {
    Video,
    Replay,
    Audio,
    Screenshots,
    Shortcuts,
    General,
}

impl SettingsTab {
    pub const ALL: [(SettingsTab, &'static str); 6] = [
        (SettingsTab::Video, "Video & Capture"),
        (SettingsTab::Replay, "Replay Buffer"),
        (SettingsTab::Audio, "Audio Tracks"),
        (SettingsTab::Screenshots, "Screenshots"),
        (SettingsTab::Shortcuts, "Shortcuts"),
        (SettingsTab::General, "General"),
    ];
}

type PickFn = Rc<dyn Fn(&mut Overlay, String, &mut Context<Overlay>)>;

// Palette matched to the overlay (dark slate-charcoal, solid black controls, red accent).
fn panel_bg() -> Rgba {
    rgba8(18, 21, 25, 244)
}
fn sidebar_bg() -> Rgba {
    rgba8(11, 13, 16, 248)
}
fn card_bg() -> Rgba {
    rgba8(24, 28, 34, 255)
}
fn ctrl_bg() -> Rgba {
    rgba8(8, 10, 12, 255)
}
fn border_col() -> Rgba {
    rgba8(48, 54, 62, 255)
}
fn divider_col() -> Rgba {
    rgba8(38, 43, 50, 255)
}
fn muted() -> Rgba {
    rgba8(152, 158, 168, 255)
}
fn text_white() -> Rgba {
    rgba8(245, 247, 250, 255)
}

fn open_dir(path: &Path) {
    let _ = std::fs::create_dir_all(path);
    let _ = std::process::Command::new("explorer").arg(path).spawn();
}

/// Maps a GPUI key name to a Windows virtual key code for shortcut capture.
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

const SHORTCUT_SLOTS: [(&str, &str); 11] = [
    ("toggle_overlay", "Show / Hide Overlay"),
    ("toggle_recording", "Start / Stop Recording"),
    ("pause_recording", "Pause / Resume Recording"),
    ("toggle_replay", "Start / Stop Instant Replay"),
    ("save_replay", "Save Instant Replay"),
    ("save_replay_1min", "Save Last 1 Minute Replay"),
    ("save_replay_10min", "Save Last 10 Minutes Replay"),
    ("screenshot_monitor", "Screenshot Full Screen"),
    ("screenshot_window", "Screenshot Focused Window"),
    ("toggle_mic_mute", "Toggle Microphone Mute"),
    ("push_to_talk", "Push-to-Talk Key"),
];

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
    pub fn settings_page(&mut self, ui: Ui, window: &mut Window, cx: &mut Context<Self>) -> Div {
        let g = Geo::new(ui, window);
        let accent = ui.c.tint;
        let tab = self.settings_tab;

        let panel_w = 1080.0;
        let panel_h = 720.0;
        let panel_left = 960.0 - panel_w / 2.0;
        let panel_top = 124.0;

        // Left sidebar tabs.
        let mut sidebar = div()
            .w(g.l(228.0))
            .h_full()
            .flex_none()
            .bg(sidebar_bg())
            .border_r(px(1.0))
            .border_color(divider_col())
            .flex()
            .flex_col()
            .py(g.l(16.0))
            .child(
                div()
                    .px(g.l(20.0))
                    .pb(g.l(14.0))
                    .text_size(g.font(12.0))
                    .font_weight(FontWeight::BOLD)
                    .text_color(muted())
                    .child("SETTINGS"),
            );

        for (t, label) in SettingsTab::ALL {
            let active = tab == t;
            let row = div()
                .id(("stab", t as usize))
                .relative()
                .w_full()
                .h(g.l(46.0))
                .px(g.l(20.0))
                .flex()
                .items_center()
                .cursor_pointer()
                .text_size(g.font(15.0))
                .when(active, |d| {
                    d.bg(rgba8(229, 57, 53, 30))
                        .font_weight(FontWeight::BOLD)
                        .text_color(text_white())
                        .child(
                            div()
                                .absolute()
                                .left_0()
                                .top_0()
                                .w(g.l(3.0))
                                .h_full()
                                .bg(accent),
                        )
                })
                .when(!active, |d| {
                    d.text_color(rgba8(205, 210, 218, 255))
                        .hover(|s| s.bg(rgba8(255, 255, 255, 14)).text_color(text_white()))
                })
                .on_mouse_down(MouseButton::Left, |_, _, cx| cx.stop_propagation())
                .on_click(cx.listener(move |this, _, _, cx| {
                    this.settings_tab = t;
                    this.open_combo = None;
                    this.editing_hotkey = None;
                    this.shortcut_error = None;
                    this.scroll = ScrollHandle::new();
                    if matches!(t, SettingsTab::Video | SettingsTab::Audio) {
                        this.refresh_sources(cx);
                    }
                    cx.notify();
                }))
                .child(label);
            sidebar = sidebar.child(row);
        }

        // Right body content.
        let body = match tab {
            SettingsTab::Video => self.tab_video(g, ui, cx),
            SettingsTab::Replay => self.tab_replay(g, ui, cx),
            SettingsTab::Audio => self.tab_audio(g, ui, cx),
            SettingsTab::Screenshots => self.tab_screenshots(g, ui, cx),
            SettingsTab::Shortcuts => self.tab_shortcuts(g, ui, cx),
            SettingsTab::General => self.tab_general(g, ui, cx),
        };

        let content = div()
            .id("settings-scroll")
            .flex_1()
            .h_full()
            .overflow_y_scroll()
            .track_scroll(&self.scroll)
            .px(g.l(28.0))
            .py(g.l(24.0))
            .child(body);

        // Centered outer container.
        let panel = div()
            .id("settings-panel")
            .absolute()
            .left(g.x(panel_left))
            .top(g.y(panel_top))
            .w(g.l(panel_w))
            .h(g.l(panel_h))
            .bg(panel_bg())
            .border(px(1.0))
            .border_color(border_col())
            .font_family(FONT)
            .flex()
            .flex_row()
            .on_mouse_down(
                MouseButton::Left,
                cx.listener(|this, _, _, cx| {
                    this.open_combo = None;
                    cx.stop_propagation();
                    cx.notify();
                }),
            )
            .child(sidebar)
            .child(content);

        let mut root = div().absolute().size_full().child(panel);
        if let Some(slot) = self.editing_hotkey {
            root = root.child(self.hotkey_modal(g, ui, slot));
        }
        root
    }

    // --- Reusable controls --------------------------------------------------

    fn section_title(&self, g: Geo, title: &'static str, first: bool) -> Div {
        div()
            .w_full()
            .when(!first, |d| d.mt(g.l(20.0)))
            .mb(g.l(10.0))
            .pb(g.l(6.0))
            .border_b(px(1.0))
            .border_color(divider_col())
            .text_size(g.font(13.0))
            .font_weight(FontWeight::BOLD)
            .text_color(rgba8(229, 57, 53, 255))
            .child(title)
    }

    fn setting_row(&self, g: Geo, label: &'static str, desc: Option<&'static str>, control: AnyElement) -> Div {
        div()
            .w_full()
            .min_h(g.l(46.0))
            .py(g.l(8.0))
            .px(g.l(12.0))
            .mb(g.l(6.0))
            .bg(card_bg())
            .border(px(1.0))
            .border_color(rgba8(34, 39, 46, 255))
            .flex()
            .items_center()
            .justify_between()
            .gap(g.l(16.0))
            .child(
                div()
                    .flex_1()
                    .min_w_0()
                    .flex()
                    .flex_col()
                    .gap(g.l(2.0))
                    .child(
                        div()
                            .text_size(g.font(14.5))
                            .text_color(text_white())
                            .child(label),
                    )
                    .when_some(desc, |d, s| {
                        d.child(div().text_size(g.font(12.0)).text_color(muted()).child(s))
                    }),
            )
            .child(div().flex_none().flex().items_center().gap(g.l(8.0)).child(control))
    }

    fn toggle_btn(
        &self,
        g: Geo,
        ui: Ui,
        id: &'static str,
        on: bool,
        on_click: impl Fn(&mut Overlay, &mut Context<Overlay>) + 'static,
        cx: &mut Context<Self>,
    ) -> AnyElement {
        let accent = ui.c.tint;
        let knob_w = g.l(16.0);
        div()
            .id(id)
            .w(g.l(44.0))
            .h(g.l(24.0))
            .px(g.l(3.0))
            .flex()
            .items_center()
            .when(on, |d| d.justify_end().bg(accent))
            .when(!on, |d| d.justify_start().bg(rgba8(44, 50, 58, 255)))
            .border(px(1.0))
            .border_color(if on { accent } else { border_col() })
            .cursor_pointer()
            .child(div().w(knob_w).h(knob_w).bg(text_white()))
            .on_mouse_down(MouseButton::Left, |_, _, cx| cx.stop_propagation())
            .on_click(cx.listener(move |this, _, _, cx| on_click(this, cx)))
            .into_any_element()
    }

    fn chip_btn(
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
            .h(g.l(30.0))
            .px(g.l(10.0))
            .flex()
            .items_center()
            .justify_center()
            .cursor_pointer()
            .text_size(g.font(13.0))
            .border(px(1.0))
            .when(active, |d| {
                d.bg(accent)
                    .border_color(accent)
                    .text_color(text_white())
                    .font_weight(FontWeight::BOLD)
            })
            .when(!active, |d| {
                d.bg(ctrl_bg())
                    .border_color(border_col())
                    .text_color(rgba8(215, 220, 226, 255))
                    .hover(move |s| s.border_color(accent).text_color(text_white()))
            })
            .on_mouse_down(MouseButton::Left, |_, _, cx| cx.stop_propagation())
            .on_click(cx.listener(move |this, _, _, cx| on_click(this, cx)))
            .child(label.into())
            .into_any_element()
    }

    #[allow(clippy::too_many_arguments)]
    fn stepper(
        &self,
        g: Geo,
        ui: Ui,
        id_prefix: &'static str,
        salt: usize,
        display: String,
        on_dec: impl Fn(&mut Overlay, &mut Context<Overlay>) + 'static,
        on_inc: impl Fn(&mut Overlay, &mut Context<Overlay>) + 'static,
        cx: &mut Context<Self>,
    ) -> AnyElement {
        let accent = ui.c.tint;
        div()
            .flex()
            .items_center()
            .gap(g.l(4.0))
            .child(
                div()
                    .id((id_prefix, salt * 2))
                    .w(g.l(28.0))
                    .h(g.l(30.0))
                    .bg(ctrl_bg())
                    .border(px(1.0))
                    .border_color(border_col())
                    .hover(move |s| s.border_color(accent))
                    .flex()
                    .items_center()
                    .justify_center()
                    .cursor_pointer()
                    .text_size(g.font(15.0))
                    .text_color(text_white())
                    .on_mouse_down(MouseButton::Left, |_, _, cx| cx.stop_propagation())
                    .on_click(cx.listener(move |this, _, _, cx| on_dec(this, cx)))
                    .child("−"),
            )
            .child(
                div()
                    .min_w(g.l(78.0))
                    .h(g.l(30.0))
                    .px(g.l(8.0))
                    .bg(ctrl_bg())
                    .border(px(1.0))
                    .border_color(border_col())
                    .flex()
                    .items_center()
                    .justify_center()
                    .text_size(g.font(13.5))
                    .text_color(text_white())
                    .child(display),
            )
            .child(
                div()
                    .id((id_prefix, salt * 2 + 1))
                    .w(g.l(28.0))
                    .h(g.l(30.0))
                    .bg(ctrl_bg())
                    .border(px(1.0))
                    .border_color(border_col())
                    .hover(move |s| s.border_color(accent))
                    .flex()
                    .items_center()
                    .justify_center()
                    .cursor_pointer()
                    .text_size(g.font(15.0))
                    .text_color(text_white())
                    .on_mouse_down(MouseButton::Left, |_, _, cx| cx.stop_propagation())
                    .on_click(cx.listener(move |this, _, _, cx| on_inc(this, cx)))
                    .child("+"),
            )
            .into_any_element()
    }

    #[allow(clippy::too_many_arguments)]
    fn combo(
        &self,
        g: Geo,
        ui: Ui,
        key: &'static str,
        opts: Vec<(String, String)>,
        selected: &str,
        width_ref: f32,
        pick: PickFn,
        cx: &mut Context<Self>,
    ) -> AnyElement {
        let key_s = SharedString::from(key);
        let open = self.open_combo.as_ref() == Some(&key_s);
        let label = opts
            .iter()
            .find(|(id, _)| id == selected)
            .map(|(_, l)| l.clone())
            .unwrap_or_else(|| selected.to_string());
        let accent = ui.c.tint;
        let k_toggle = key_s.clone();

        let face = div()
            .id(ElementId::Name(key_s.clone()))
            .w(g.l(width_ref))
            .h(g.l(32.0))
            .px(g.l(10.0))
            .bg(ctrl_bg())
            .border(px(1.0))
            .border_color(if open { accent } else { border_col() })
            .hover(move |s| s.border_color(accent))
            .flex()
            .items_center()
            .justify_between()
            .cursor_pointer()
            .text_size(g.font(13.5))
            .text_color(text_white())
            .on_mouse_down(MouseButton::Left, |_, _, cx| cx.stop_propagation())
            .on_click(cx.listener(move |this, _, _, cx| {
                this.open_combo = if this.open_combo.as_ref() == Some(&k_toggle) {
                    None
                } else {
                    Some(k_toggle.clone())
                };
                cx.notify();
            }))
            .child(div().flex_1().truncate().child(label))
            .child(div().pl(g.l(6.0)).text_size(g.font(11.0)).text_color(muted()).child("▾"));

        let mut wrap = div().relative().flex_none().child(face);
        if open {
            let mut list = div()
                .id((key, 999usize))
                .w(g.l(width_ref))
                .max_h(g.l(240.0))
                .overflow_y_scroll()
                .bg(rgba8(10, 12, 15, 255))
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
                        .h(g.l(32.0))
                        .px(g.l(10.0))
                        .flex()
                        .items_center()
                        .cursor_pointer()
                        .text_size(g.font(13.0))
                        .when(is_sel, |d| d.bg(rgba8(229, 57, 53, 55)).text_color(text_white()).font_weight(FontWeight::BOLD))
                        .when(!is_sel, |d| d.text_color(rgba8(220, 224, 230, 255)).hover(|s| s.bg(rgba8(255, 255, 255, 20)).text_color(text_white())))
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

    fn folder_row(&self, g: Geo, ui: Ui, id: &'static str, label: &'static str, path: &Path, cx: &mut Context<Self>) -> Div {
        let p_str = path.to_string_lossy().into_owned();
        let p_open = path.to_path_buf();
        let accent = ui.c.tint;
        div()
            .w_full()
            .py(g.l(8.0))
            .px(g.l(12.0))
            .mb(g.l(6.0))
            .bg(card_bg())
            .border(px(1.0))
            .border_color(rgba8(34, 39, 46, 255))
            .flex()
            .items_center()
            .justify_between()
            .gap(g.l(12.0))
            .child(
                div()
                    .flex_1()
                    .min_w_0()
                    .flex()
                    .flex_col()
                    .gap(g.l(2.0))
                    .child(div().text_size(g.font(14.5)).text_color(text_white()).child(label))
                    .child(div().text_size(g.font(12.0)).text_color(muted()).truncate().child(p_str)),
            )
            .child(
                div()
                    .id(id)
                    .h(g.l(30.0))
                    .px(g.l(12.0))
                    .bg(ctrl_bg())
                    .border(px(1.0))
                    .border_color(border_col())
                    .hover(move |s| s.border_color(accent))
                    .flex()
                    .items_center()
                    .cursor_pointer()
                    .text_size(g.font(13.0))
                    .text_color(text_white())
                    .on_mouse_down(MouseButton::Left, |_, _, cx| cx.stop_propagation())
                    .on_click(cx.listener(move |_, _, _, _| open_dir(&p_open)))
                    .child("Open Folder"),
            )
    }

    // --- Tabs ---------------------------------------------------------------

    fn tab_video(&self, g: Geo, ui: Ui, cx: &mut Context<Self>) -> Div {
        let v = self.cfg.read().video.clone();
        let mut col = div().w_full().flex().flex_col();

        col = col.child(self.section_title(g, "CAPTURE", true));

        let cap_id = match v.capture_mode {
            CaptureMode::Auto => "auto",
            CaptureMode::ForceWgc => "wgc",
            CaptureMode::ForceDxgi => "dxgi",
            CaptureMode::SpecificWindow => "window",
        };
        let cap_combo = self.combo(
            g,
            ui,
            "cap_mode",
            vec![
                ("auto".into(), "Auto (DXGI Desktop ↔ WGC Game)".into()),
                ("wgc".into(), "Force WGC (dGPU / Game)".into()),
                ("dxgi".into(), "Force DXGI (Desktop)".into()),
                ("window".into(), "Specific Window (WGC)".into()),
            ],
            cap_id,
            260.0,
            Rc::new(|this, id, cx| {
                let m = match id.as_str() {
                    "wgc" => CaptureMode::ForceWgc,
                    "dxgi" => CaptureMode::ForceDxgi,
                    "window" => CaptureMode::SpecificWindow,
                    _ => CaptureMode::Auto,
                };
                this.edit(cx, |c| c.video.capture_mode = m);
            }),
            cx,
        );
        col = col.child(self.setting_row(g, "Capture Mode", Some("Auto uses DXGI on desktop and switches to WGC for fullscreen games."), cap_combo));

        // Monitor selector.
        let mut mon_opts: Vec<(String, String)> = self
            .monitors
            .iter()
            .enumerate()
            .map(|(i, m)| {
                let p = if m.primary { " (Primary)" } else { "" };
                (i.to_string(), format!("Display {} — {}×{}{p}", i + 1, m.rect.2, m.rect.3))
            })
            .collect();
        if mon_opts.is_empty() {
            mon_opts.push((v.monitor_index.to_string(), format!("Display {}", v.monitor_index + 1)));
        }
        let mon_combo = self.combo(
            g,
            ui,
            "monitor_idx",
            mon_opts,
            &v.monitor_index.to_string(),
            260.0,
            Rc::new(|this, id, cx| {
                if let Ok(i) = id.parse::<usize>() {
                    this.edit(cx, |c| c.video.monitor_index = i);
                }
            }),
            cx,
        );
        col = col.child(self.setting_row(g, "Monitor", None, mon_combo));

        // Specific window picker.
        if v.capture_mode == CaptureMode::SpecificWindow {
            let mut win_opts: Vec<(String, String)> = vec![(String::new(), "Focused Window".into())];
            for w in &self.windows {
                win_opts.push((w.title.clone(), format!("{} ({})", w.title, w.exe)));
            }
            let win_combo = self.combo(
                g,
                ui,
                "target_win",
                win_opts,
                &v.target_window_title,
                260.0,
                Rc::new(|this, id, cx| {
                    this.edit(cx, |c| c.video.target_window_title = id);
                }),
                cx,
            );
            col = col.child(self.setting_row(g, "Target Window", Some("Refreshes whenever you open Video settings."), win_combo));
        }

        let gpu_id = match v.gpu_preference {
            GpuPreference::Auto => "auto",
            GpuPreference::Nvidia => "nvidia",
            GpuPreference::Amd => "amd",
            GpuPreference::Intel => "intel",
            GpuPreference::Index(_) => "auto",
        };
        let gpu_combo = self.combo(
            g,
            ui,
            "gpu_pref",
            vec![
                ("auto".into(), "Auto (Prefer dGPU)".into()),
                ("nvidia".into(), "NVIDIA".into()),
                ("amd".into(), "AMD".into()),
                ("intel".into(), "Intel".into()),
            ],
            gpu_id,
            210.0,
            Rc::new(|this, id, cx| {
                let p = match id.as_str() {
                    "nvidia" => GpuPreference::Nvidia,
                    "amd" => GpuPreference::Amd,
                    "intel" => GpuPreference::Intel,
                    _ => GpuPreference::Auto,
                };
                this.edit(cx, |c| c.video.gpu_preference = p);
            }),
            cx,
        );
        col = col.child(self.setting_row(g, "Encode GPU", Some("Uses lazy initialization — unloaded when idle."), gpu_combo));

        col = col.child(self.setting_row(
            g,
            "Capture Mouse Cursor",
            None,
            self.toggle_btn(g, ui, "cap-cursor", v.capture_cursor, |this, cx| {
                this.edit(cx, |c| c.video.capture_cursor = !c.video.capture_cursor);
            }, cx),
        ));

        // Encoding section.
        col = col.child(self.section_title(g, "ENCODING", false));

        let codec_id = match v.codec {
            VideoCodec::Auto => "auto",
            VideoCodec::H264 => "h264",
            VideoCodec::Hevc => "hevc",
            VideoCodec::Av1 => "av1",
        };
        let codec_combo = self.combo(
            g,
            ui,
            "v_codec",
            vec![
                ("h264".into(), "H.264 (AVC)".into()),
                ("hevc".into(), "HEVC (H.265)".into()),
                ("av1".into(), "AV1".into()),
                ("auto".into(), "Auto".into()),
            ],
            codec_id,
            190.0,
            Rc::new(|this, id, cx| {
                let c_val = match id.as_str() {
                    "hevc" => VideoCodec::Hevc,
                    "av1" => VideoCodec::Av1,
                    "auto" => VideoCodec::Auto,
                    _ => VideoCodec::H264,
                };
                this.edit(cx, |c| c.video.codec = c_val);
            }),
            cx,
        );
        col = col.child(self.setting_row(g, "Video Codec", None, codec_combo));

        let rc_id = match v.rate_control {
            RateControlMode::Vbr => "vbr",
            RateControlMode::Cbr => "cbr",
            RateControlMode::Cqp => "cqp",
        };
        let rc_row = div()
            .flex()
            .gap(g.l(6.0))
            .child(self.chip_btn(g, ui, ElementId::Name("rc-vbr".into()), "VBR", rc_id == "vbr", |this, cx| {
                this.edit(cx, |c| c.video.rate_control = RateControlMode::Vbr);
            }, cx))
            .child(self.chip_btn(g, ui, ElementId::Name("rc-cbr".into()), "CBR", rc_id == "cbr", |this, cx| {
                this.edit(cx, |c| c.video.rate_control = RateControlMode::Cbr);
            }, cx))
            .child(self.chip_btn(g, ui, ElementId::Name("rc-cqp".into()), "CQP", rc_id == "cqp", |this, cx| {
                this.edit(cx, |c| c.video.rate_control = RateControlMode::Cqp);
            }, cx))
            .into_any_element();
        col = col.child(self.setting_row(g, "Rate Control", Some("VBR saves space, CBR stays constant, CQP keeps constant quality."), rc_row));

        if v.rate_control == RateControlMode::Cqp {
            let q = v.cqp_quality;
            col = col.child(self.setting_row(
                g,
                "CQP Quality",
                Some("Higher value = sharper image and larger file (1–100)."),
                self.stepper(
                    g,
                    ui,
                    "cqp-step",
                    0,
                    format!("{q}%"),
                    |this, cx| this.edit(cx, |c| c.video.cqp_quality = c.video.cqp_quality.saturating_sub(5).max(1)),
                    |this, cx| this.edit(cx, |c| c.video.cqp_quality = (c.video.cqp_quality + 5).min(100)),
                    cx,
                ),
            ));
        } else {
            let mbps = (v.bitrate_kbps / 1000).max(1);
            let br_ctrl = div()
                .flex()
                .items_center()
                .gap(g.l(6.0))
                .children([8u32, 16, 25, 40].into_iter().map(|p| {
                    self.chip_btn(
                        g,
                        ui,
                        ("br-preset", p as usize).into(),
                        format!("{p}"),
                        mbps == p,
                        move |this, cx| this.edit(cx, |c| c.video.bitrate_kbps = p * 1000),
                        cx,
                    )
                }))
                .child(self.stepper(
                    g,
                    ui,
                    "br-step",
                    0,
                    format!("{mbps} Mbps"),
                    |this, cx| {
                        this.edit(cx, |c| c.video.bitrate_kbps = c.video.bitrate_kbps.saturating_sub(1000).max(1000));
                    },
                    |this, cx| {
                        this.edit(cx, |c| c.video.bitrate_kbps = (c.video.bitrate_kbps + 1000).min(200_000));
                    },
                    cx,
                ))
                .into_any_element();
            col = col.child(self.setting_row(g, "Video Bitrate", Some("Adjustable in 1 Mbps steps."), br_ctrl));
        }

        let fps = v.fps;
        let fps_ctrl = div()
            .flex()
            .items_center()
            .gap(g.l(6.0))
            .children([30u32, 60, 120, 144].into_iter().map(|p| {
                self.chip_btn(
                    g,
                    ui,
                    ("fps-preset", p as usize).into(),
                    format!("{p}"),
                    fps == p,
                    move |this, cx| this.edit(cx, |c| c.video.fps = p),
                    cx,
                )
            }))
            .child(self.stepper(
                g,
                ui,
                "fps-step",
                0,
                format!("{fps} FPS"),
                |this, cx| this.edit(cx, |c| c.video.fps = c.video.fps.saturating_sub(1).max(1)),
                |this, cx| this.edit(cx, |c| c.video.fps = (c.video.fps + 1).min(240)),
                cx,
            ))
            .into_any_element();
        col = col.child(self.setting_row(g, "Frame Rate", None, fps_ctrl));

        let preset_id = match v.nvenc_preset {
            NvencPreset::P1 => "p1",
            NvencPreset::P2 => "p2",
            NvencPreset::P3 => "p3",
            NvencPreset::P4 => "p4",
            NvencPreset::P5 => "p5",
            NvencPreset::P6 => "p6",
            NvencPreset::P7 => "p7",
        };
        let preset_combo = self.combo(
            g,
            ui,
            "nv_preset",
            vec![
                ("p1".into(), "P1 — Fastest".into()),
                ("p2".into(), "P2 — Faster".into()),
                ("p3".into(), "P3 — Fast".into()),
                ("p4".into(), "P4 — Medium (Default)".into()),
                ("p5".into(), "P5 — Slow (Better)".into()),
                ("p6".into(), "P6 — Slower".into()),
                ("p7".into(), "P7 — Best Quality".into()),
            ],
            preset_id,
            210.0,
            Rc::new(|this, id, cx| {
                let p = match id.as_str() {
                    "p1" => NvencPreset::P1,
                    "p2" => NvencPreset::P2,
                    "p3" => NvencPreset::P3,
                    "p5" => NvencPreset::P5,
                    "p6" => NvencPreset::P6,
                    "p7" => NvencPreset::P7,
                    _ => NvencPreset::P4,
                };
                this.edit(cx, |c| c.video.nvenc_preset = p);
            }),
            cx,
        );
        col = col.child(self.setting_row(g, "NVENC Preset", None, preset_combo));

        col = col.child(self.setting_row(
            g,
            "Constant Frame Rate (CFR)",
            None,
            self.toggle_btn(g, ui, "v-cfr", v.cfr, |this, cx| {
                this.edit(cx, |c| c.video.cfr = !c.video.cfr);
            }, cx),
        ));

        let color_row = div()
            .flex()
            .gap(g.l(6.0))
            .child(self.chip_btn(g, ui, ElementId::Name("cr-lim".into()), "Limited", v.color_range == ColorRange::Limited, |this, cx| {
                this.edit(cx, |c| c.video.color_range = ColorRange::Limited);
            }, cx))
            .child(self.chip_btn(g, ui, ElementId::Name("cr-full".into()), "Full", v.color_range == ColorRange::Full, |this, cx| {
                this.edit(cx, |c| c.video.color_range = ColorRange::Full);
            }, cx))
            .child(self.chip_btn(g, ui, ElementId::Name("cm-709".into()), "BT.709", v.color_matrix == ColorMatrix::Bt709, |this, cx| {
                this.edit(cx, |c| c.video.color_matrix = ColorMatrix::Bt709);
            }, cx))
            .child(self.chip_btn(g, ui, ElementId::Name("cm-601".into()), "BT.601", v.color_matrix == ColorMatrix::Bt601, |this, cx| {
                this.edit(cx, |c| c.video.color_matrix = ColorMatrix::Bt601);
            }, cx))
            .into_any_element();
        col = col.child(self.setting_row(g, "Color Range & Matrix", None, color_row));

        col = col.child(self.setting_row(
            g,
            "Crash-Safe Fragmented MP4",
            Some("Flushes every ~1 s so power loss or crashes keep your recording playable."),
            self.toggle_btn(g, ui, "v-fmp4", v.fragmented_mp4, |this, cx| {
                this.edit(cx, |c| c.video.fragmented_mp4 = !c.video.fragmented_mp4);
            }, cx),
        ));

        // Auto-switch & output.
        col = col.child(self.section_title(g, "AUTO-SWITCH & OUTPUT", false));
        col = col.child(self.setting_row(
            g,
            "Auto-Switch DXGI ↔ WGC",
            Some("Switches to WGC when a fullscreen game starts, back to DXGI on desktop."),
            self.toggle_btn(g, ui, "as-on", v.auto_switch.enabled, |this, cx| {
                this.edit(cx, |c| c.video.auto_switch.enabled = !c.video.auto_switch.enabled);
            }, cx),
        ));
        col = col.child(self.setting_row(
            g,
            "Game Subfolders",
            Some("Organizes recordings inside per-game folders."),
            self.toggle_btn(g, ui, "v-sub", v.game_subfolders, |this, cx| {
                this.edit(cx, |c| c.video.game_subfolders = !c.video.game_subfolders);
            }, cx),
        ));
        col = col.child(self.setting_row(
            g,
            "Name Files After App",
            None,
            self.toggle_btn(g, ui, "v-name", v.name_after_app, |this, cx| {
                this.edit(cx, |c| c.video.name_after_app = !c.video.name_after_app);
            }, cx),
        ));
        col = col.child(self.folder_row(g, ui, "open-rec-dir", "Recordings Folder", &v.recordings_dir, cx));
        col
    }

    fn tab_replay(&self, g: Geo, ui: Ui, cx: &mut Context<Self>) -> Div {
        let v = self.cfg.read().video.clone();
        let mut col = div().w_full().flex().flex_col();
        col = col.child(self.section_title(g, "INSTANT REPLAY", true));

        let secs = v.replay_seconds;
        let dur_ctrl = div()
            .flex()
            .items_center()
            .gap(g.l(6.0))
            .children([30u32, 60, 120, 300].into_iter().map(|p| {
                self.chip_btn(
                    g,
                    ui,
                    ("rp-preset", p as usize).into(),
                    if p >= 60 { format!("{}m", p / 60) } else { format!("{p}s") },
                    secs == p,
                    move |this, cx| this.edit(cx, |c| c.video.replay_seconds = p),
                    cx,
                )
            }))
            .child(self.stepper(
                g,
                ui,
                "rp-step",
                0,
                format!("{secs} s"),
                |this, cx| this.edit(cx, |c| c.video.replay_seconds = c.video.replay_seconds.saturating_sub(1).max(5)),
                |this, cx| this.edit(cx, |c| c.video.replay_seconds = (c.video.replay_seconds + 1).min(3600)),
                cx,
            ))
            .into_any_element();
        col = col.child(self.setting_row(g, "Replay Length", Some("Adjustable in 1-second steps."), dur_ctrl));

        let ram = v.replay_ram_limit_mb;
        let ram_ctrl = div()
            .flex()
            .items_center()
            .gap(g.l(6.0))
            .children([0u32, 256, 512, 1024, 2048].into_iter().map(|p| {
                self.chip_btn(
                    g,
                    ui,
                    ("ram-preset", p as usize).into(),
                    if p == 0 { "None".into() } else { format!("{p} MB") },
                    ram == p,
                    move |this, cx| this.edit(cx, |c| c.video.replay_ram_limit_mb = p),
                    cx,
                )
            }))
            .into_any_element();
        col = col.child(self.setting_row(g, "RAM Buffer Limit", Some("Hard memory cap for the GOP ring buffer."), ram_ctrl));

        col = col.child(self.setting_row(
            g,
            "Restart Replay After Saving",
            Some("Clears the buffer after saving a clip so clips don't overlap."),
            self.toggle_btn(g, ui, "rp-restart", v.restart_replay_on_save, |this, cx| {
                this.edit(cx, |c| c.video.restart_replay_on_save = !c.video.restart_replay_on_save);
            }, cx),
        ));
        col = col.child(self.setting_row(
            g,
            "Auto-Start Replay on Launch",
            None,
            self.toggle_btn(g, ui, "rp-auto", v.auto_start_replay_on_launch, |this, cx| {
                this.edit(cx, |c| c.video.auto_start_replay_on_launch = !c.video.auto_start_replay_on_launch);
            }, cx),
        ));
        col = col.child(self.setting_row(
            g,
            "Only Run on AC Power",
            Some("Prevents instant replay from draining laptop battery."),
            self.toggle_btn(g, ui, "rp-ac", v.replay_only_on_ac_power, |this, cx| {
                this.edit(cx, |c| c.video.replay_only_on_ac_power = !c.video.replay_only_on_ac_power);
            }, cx),
        ));
        col = col.child(self.folder_row(g, ui, "open-rp-dir", "Replays Folder", &v.replays_dir, cx));
        col
    }

    fn tab_audio(&self, g: Geo, ui: Ui, cx: &mut Context<Self>) -> Div {
        let a = self.cfg.read().audio.clone();
        let mut col = div().w_full().flex().flex_col();
        col = col.child(self.section_title(g, "AUDIO TRACKS (UP TO 6)", true));

        col = col.child(self.setting_row(
            g,
            "Mute Microphone",
            Some("Live-mutes all microphone tracks without restarting capture."),
            self.toggle_btn(g, ui, "a-mute-mic", a.mic_muted, |this, cx| {
                let muted = {
                    let mut c = this.cfg.write();
                    c.audio.mic_muted = !c.audio.mic_muted;
                    let _ = c.save();
                    c.audio.mic_muted
                };
                this.send(amberplay_core::EngineCommand::SetMicMuted(muted));
                cx.notify();
            }, cx),
        ));

        col = col.child(self.setting_row(
            g,
            "Mix Into Single Track",
            Some("Off = separate tracks for editing in Premiere / DaVinci Resolve."),
            self.toggle_btn(g, ui, "a-mix", a.mix_single_track, |this, cx| {
                this.edit(cx, |c| c.audio.mix_single_track = !c.audio.mix_single_track);
            }, cx),
        ));

        // Add track bar.
        let can_add = a.tracks.len() < 6;
        let mut add_opts = vec![
            ("desktop".into(), "Desktop Audio (Default Output)".into()),
            ("mic".into(), "Microphone (Default Input)".into()),
        ];
        for app in &self.audio_apps {
            add_opts.push((format!("app:{app}"), format!("App: {app}")));
        }
        let add_bar = div()
            .w_full()
            .mb(g.l(12.0))
            .flex()
            .items_center()
            .justify_between()
            .gap(g.l(8.0))
            .child(
                div()
                    .flex()
                    .items_center()
                    .gap(g.l(8.0))
                    .when(can_add, |d| {
                        d.child(self.combo(
                            g,
                            ui,
                            "add_track",
                            add_opts,
                            "+ Add Audio Track",
                            260.0,
                            Rc::new(|this, id, cx| {
                                let new_track = if id == "desktop" {
                                    AudioTrackConfig::default()
                                } else if id == "mic" {
                                    AudioTrackConfig::default_mic()
                                } else if let Some(app) = id.strip_prefix("app:") {
                                    AudioTrackConfig {
                                        name: app.to_string(),
                                        source: AudioSourceKind::App,
                                        app_target: app.to_string(),
                                        volume: 1.0,
                                        muted: false,
                                        is_ptt_controlled: false,
                                    }
                                } else {
                                    return;
                                };
                                this.edit(cx, |c| {
                                    if c.audio.tracks.len() < 6 {
                                        c.audio.tracks.push(new_track);
                                    }
                                });
                            }),
                            cx,
                        ))
                    })
                    .when(!can_add, |d| {
                        d.child(
                            div()
                                .text_size(g.font(13.0))
                                .text_color(muted())
                                .child("Maximum 6 tracks reached"),
                        )
                    }),
            )
            .child(self.chip_btn(
                g,
                ui,
                ElementId::Name("refresh-apps".into()),
                "Refresh Apps",
                false,
                |this, cx| this.refresh_sources(cx),
                cx,
            ));
        col = col.child(add_bar);

        // Existing track rows.
        for (idx, t) in a.tracks.iter().enumerate() {
            let src_label = match t.source {
                AudioSourceKind::DefaultOutput => "Desktop Output",
                AudioSourceKind::DefaultInput => "Microphone Input",
                AudioSourceKind::App => "Application",
            };
            let vol_pct = (t.volume * 100.0).round() as i32;
            let row = div()
                .w_full()
                .py(g.l(10.0))
                .px(g.l(12.0))
                .mb(g.l(6.0))
                .bg(card_bg())
                .border(px(1.0))
                .border_color(rgba8(34, 39, 46, 255))
                .flex()
                .items_center()
                .justify_between()
                .gap(g.l(10.0))
                .child(
                    div()
                        .flex_1()
                        .min_w_0()
                        .flex()
                        .items_center()
                        .gap(g.l(10.0))
                        .child(
                            div()
                                .w(g.l(28.0))
                                .h(g.l(24.0))
                                .bg(rgba8(229, 57, 53, 45))
                                .border(px(1.0))
                                .border_color(ui.c.tint)
                                .flex()
                                .items_center()
                                .justify_center()
                                .text_size(g.font(11.5))
                                .font_weight(FontWeight::BOLD)
                                .text_color(text_white())
                                .child(format!("T{}", idx + 1)),
                        )
                        .child(
                            div()
                                .min_w_0()
                                .flex()
                                .flex_col()
                                .child(div().text_size(g.font(14.0)).text_color(text_white()).truncate().child(t.name.clone()))
                                .child(div().text_size(g.font(11.5)).text_color(muted()).child(src_label)),
                        ),
                )
                .child(
                    div()
                        .flex()
                        .items_center()
                        .gap(g.l(6.0))
                        .child(self.chip_btn(
                            g,
                            ui,
                            ("t-mute", idx).into(),
                            if t.muted { "Muted" } else { "Mute" },
                            t.muted,
                            move |this, cx| {
                                this.edit(cx, |c| {
                                    if let Some(tr) = c.audio.tracks.get_mut(idx) {
                                        tr.muted = !tr.muted;
                                    }
                                });
                            },
                            cx,
                        ))
                        .child(self.chip_btn(
                            g,
                            ui,
                            ("t-ptt", idx).into(),
                            "PTT",
                            t.is_ptt_controlled,
                            move |this, cx| {
                                this.edit(cx, |c| {
                                    if let Some(tr) = c.audio.tracks.get_mut(idx) {
                                        tr.is_ptt_controlled = !tr.is_ptt_controlled;
                                    }
                                });
                            },
                            cx,
                        ))
                        .child(self.stepper(
                            g,
                            ui,
                            "t-vol",
                            idx,
                            format!("{vol_pct}%"),
                            move |this, cx| {
                                let new_v = {
                                    let mut c = this.cfg.write();
                                    let v = c
                                        .audio
                                        .tracks
                                        .get_mut(idx)
                                        .map(|tr| {
                                            tr.volume = (tr.volume - 0.1).max(0.0);
                                            tr.volume
                                        });
                                    let _ = c.save();
                                    v
                                };
                                if let Some(vol) = new_v {
                                    this.send(amberplay_core::EngineCommand::SetTrackVolume {
                                        track_index: idx,
                                        volume: vol,
                                    });
                                }
                                cx.notify();
                            },
                            move |this, cx| {
                                let new_v = {
                                    let mut c = this.cfg.write();
                                    let v = c
                                        .audio
                                        .tracks
                                        .get_mut(idx)
                                        .map(|tr| {
                                            tr.volume = (tr.volume + 0.1).min(4.0);
                                            tr.volume
                                        });
                                    let _ = c.save();
                                    v
                                };
                                if let Some(vol) = new_v {
                                    this.send(amberplay_core::EngineCommand::SetTrackVolume {
                                        track_index: idx,
                                        volume: vol,
                                    });
                                }
                                cx.notify();
                            },
                            cx,
                        ))
                        .child(self.chip_btn(
                            g,
                            ui,
                            ("t-rm", idx).into(),
                            "×",
                            false,
                            move |this, cx| {
                                this.edit(cx, |c| {
                                    if idx < c.audio.tracks.len() {
                                        c.audio.tracks.remove(idx);
                                    }
                                });
                            },
                            cx,
                        )),
                );
            col = col.child(row);
        }

        if a.tracks.is_empty() {
            col = col.child(
                div()
                    .py(g.l(20.0))
                    .flex()
                    .justify_center()
                    .text_size(g.font(13.5))
                    .text_color(muted())
                    .child("No audio tracks added. Use '+ Add Audio Track' above."),
            );
        }
        col
    }

    fn tab_screenshots(&self, g: Geo, ui: Ui, cx: &mut Context<Self>) -> Div {
        let im = self.cfg.read().image.clone();
        let mut col = div().w_full().flex().flex_col();
        col = col.child(self.section_title(g, "SCREENSHOTS", true));

        let fmt_row = div()
            .flex()
            .gap(g.l(6.0))
            .child(self.chip_btn(g, ui, ElementId::Name("img-png".into()), "PNG", im.format == ImageFormat::Png, |this, cx| {
                this.edit(cx, |c| c.image.format = ImageFormat::Png);
            }, cx))
            .child(self.chip_btn(g, ui, ElementId::Name("img-jpg".into()), "JPG", im.format == ImageFormat::Jpg, |this, cx| {
                this.edit(cx, |c| c.image.format = ImageFormat::Jpg);
            }, cx))
            .child(self.chip_btn(g, ui, ElementId::Name("img-webp".into()), "WebP", im.format == ImageFormat::Webp, |this, cx| {
                this.edit(cx, |c| c.image.format = ImageFormat::Webp);
            }, cx))
            .into_any_element();
        col = col.child(self.setting_row(g, "Image Format", None, fmt_row));

        if im.format != ImageFormat::Png {
            let q = im.quality;
            col = col.child(self.setting_row(
                g,
                "Compression Quality",
                None,
                self.stepper(
                    g,
                    ui,
                    "img-q",
                    0,
                    format!("{q}%"),
                    |this, cx| this.edit(cx, |c| c.image.quality = c.image.quality.saturating_sub(5).max(1)),
                    |this, cx| this.edit(cx, |c| c.image.quality = (c.image.quality + 5).min(100)),
                    cx,
                ),
            ));
        }

        col = col.child(self.setting_row(
            g,
            "Capture Mouse Cursor",
            None,
            self.toggle_btn(g, ui, "img-cur", im.capture_cursor, |this, cx| {
                this.edit(cx, |c| c.image.capture_cursor = !c.image.capture_cursor);
            }, cx),
        ));
        col = col.child(self.setting_row(
            g,
            "Copy to Clipboard",
            None,
            self.toggle_btn(g, ui, "img-clip", im.copy_to_clipboard, |this, cx| {
                this.edit(cx, |c| c.image.copy_to_clipboard = !c.image.copy_to_clipboard);
            }, cx),
        ));
        col = col.child(self.setting_row(
            g,
            "Save to Disk",
            None,
            self.toggle_btn(g, ui, "img-disk", im.save_to_disk, |this, cx| {
                this.edit(cx, |c| c.image.save_to_disk = !c.image.save_to_disk);
            }, cx),
        ));
        col = col.child(self.setting_row(
            g,
            "Game Subfolders",
            None,
            self.toggle_btn(g, ui, "img-sub", im.game_subfolders, |this, cx| {
                this.edit(cx, |c| c.image.game_subfolders = !c.image.game_subfolders);
            }, cx),
        ));
        col = col.child(self.folder_row(g, ui, "open-img-dir", "Screenshots Folder", &im.screenshots_dir, cx));
        col
    }

    fn tab_shortcuts(&self, g: Geo, ui: Ui, cx: &mut Context<Self>) -> Div {
        let cfg = self.cfg.read().clone();
        let accent = ui.c.tint;
        let mut col = div().w_full().flex().flex_col();
        col = col.child(self.section_title(g, "GLOBAL HOTKEYS", true));

        if let Some(ref err) = self.shortcut_error {
            col = col.child(
                div()
                    .w_full()
                    .px(g.l(12.0))
                    .py(g.l(8.0))
                    .mb(g.l(10.0))
                    .bg(rgba8(229, 57, 53, 40))
                    .border(px(1.0))
                    .border_color(accent)
                    .text_size(g.font(13.0))
                    .text_color(text_white())
                    .child(err.clone()),
            );
        }

        for (i, (slot, label)) in SHORTCUT_SLOTS.into_iter().enumerate() {
            let hk = get_shortcut(&cfg, slot)
                .map(|h| h.to_string())
                .unwrap_or_else(|| "Unbound".into());
            let editing = self.editing_hotkey == Some(slot);
            let btn = div()
                .id(("hk-btn", i))
                .min_w(g.l(150.0))
                .h(g.l(32.0))
                .px(g.l(12.0))
                .bg(ctrl_bg())
                .border(px(1.0))
                .border_color(if editing { accent } else { border_col() })
                .hover(move |s| s.border_color(accent))
                .flex()
                .items_center()
                .justify_center()
                .cursor_pointer()
                .text_size(g.font(13.0))
                .text_color(if editing { accent } else if hk == "Unbound" { muted() } else { text_white() })
                .on_mouse_down(MouseButton::Left, |_, _, cx| cx.stop_propagation())
                .on_click(cx.listener(move |this, _, _, cx| {
                    this.begin_hotkey_capture(slot, cx);
                }))
                .child(if editing { "Press keys…".into() } else { hk });
            col = col.child(self.setting_row(g, label, None, btn.into_any_element()));
        }
        col
    }

    fn tab_general(&self, g: Geo, ui: Ui, cx: &mut Context<Self>) -> Div {
        let gen = self.cfg.read().general.clone();
        let mut col = div().w_full().flex().flex_col();
        col = col.child(self.section_title(g, "APPLICATION", true));

        col = col.child(self.setting_row(
            g,
            "Start with Windows",
            Some("Launches silently in the system tray (--minimized)."),
            self.toggle_btn(g, ui, "g-startup", self.startup_enabled, |this, cx| {
                let target = !this.startup_enabled;
                if crate::startup::set_enabled(target).is_ok() {
                    this.startup_enabled = target;
                    this.edit(cx, |c| c.general.start_with_windows = target);
                }
            }, cx),
        ));
        col = col.child(self.setting_row(
            g,
            "Hide Overlay from Capture",
            Some("Excludes the AmberPlay menu from recordings and screenshots."),
            self.toggle_btn(g, ui, "g-hidecap", gen.hide_ui_from_capture, |this, cx| {
                this.edit(cx, |c| c.general.hide_ui_from_capture = !c.general.hide_ui_from_capture);
            }, cx),
        ));
        col = col.child(self.setting_row(
            g,
            "Show Notifications",
            None,
            self.toggle_btn(g, ui, "g-notif", gen.show_notifications, |this, cx| {
                this.edit(cx, |c| c.general.show_notifications = !c.general.show_notifications);
            }, cx),
        ));

        col = col.child(self.section_title(g, "HUD", false));
        col = col.child(self.setting_row(
            g,
            "Show Status HUD",
            None,
            self.toggle_btn(g, ui, "g-hud", gen.hud_enabled, |this, cx| {
                this.edit(cx, |c| c.general.hud_enabled = !c.general.hud_enabled);
            }, cx),
        ));
        col = col.child(self.setting_row(
            g,
            "HUD Icon Size",
            Some("Minimum 12 px."),
            self.stepper(
                g,
                ui,
                "hud-sz",
                0,
                format!("{} px", gen.hud_size_px.round() as i32),
                |this, cx| this.edit(cx, |c| c.general.hud_size_px = (c.general.hud_size_px - 2.0).max(12.0)),
                |this, cx| this.edit(cx, |c| c.general.hud_size_px = (c.general.hud_size_px + 2.0).min(96.0)),
                cx,
            ),
        ));

        col = col.child(self.section_title(g, "SYSTEM & ABOUT", false));
        let st = &self.st;
        let info = div()
            .w_full()
            .p(g.l(12.0))
            .mb(g.l(10.0))
            .bg(card_bg())
            .border(px(1.0))
            .border_color(rgba8(34, 39, 46, 255))
            .flex()
            .flex_col()
            .gap(g.l(4.0))
            .text_size(g.font(13.0))
            .child(div().text_color(text_white()).font_weight(FontWeight::BOLD).child(format!("{} v{} — {}", amberplay_core::APP_NAME, amberplay_core::APP_VERSION, amberplay_core::APP_PUBLISHER)))
            .child(div().text_color(muted()).child(format!("GPU: {}", if st.gpu_name.is_empty() { "Standby (lazy init)" } else { &st.gpu_name })))
            .child(div().text_color(muted()).child(format!("Encoder: {}", if st.encoder_name.is_empty() { "Idle" } else { &st.encoder_name })))
            .child(div().text_color(muted()).child("License: GPL-3.0-only"));
        col = col.child(info);

        col = col.child(self.folder_row(g, ui, "open-cfg-dir", "Config Folder", &paths::data_dir(), cx));

        col = col.child(self.setting_row(
            g,
            "Reset All Settings",
            Some("Restores default configuration immediately."),
            self.chip_btn(g, ui, ElementId::Name("reset-cfg".into()), "Reset Defaults", false, |this, cx| {
                this.edit(cx, |c| *c = Config::default());
            }, cx),
        ));
        col
    }

    fn hotkey_modal(&self, g: Geo, ui: Ui, slot: &'static str) -> Div {
        let name = SHORTCUT_SLOTS
            .iter()
            .find(|(s, _)| *s == slot)
            .map(|(_, n)| *n)
            .unwrap_or(slot);
        let cur = get_shortcut(&self.cfg.read(), slot)
            .map(|h| h.to_string())
            .unwrap_or_else(|| "Unbound".into());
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
                    .w(g.l(460.0))
                    .p(g.l(24.0))
                    .bg(panel_bg())
                    .border(px(2.0))
                    .border_color(ui.c.tint)
                    .flex()
                    .flex_col()
                    .items_center()
                    .gap(g.l(12.0))
                    .child(
                        div()
                            .text_size(g.font(16.0))
                            .font_weight(FontWeight::BOLD)
                            .text_color(text_white())
                            .child(format!("Press a key combination for \"{name}\"")),
                    )
                    .child(
                        div()
                            .px(g.l(18.0))
                            .py(g.l(8.0))
                            .bg(ctrl_bg())
                            .border(px(1.0))
                            .border_color(border_col())
                            .text_size(g.font(18.0))
                            .font_weight(FontWeight::BOLD)
                            .text_color(ui.c.tint)
                            .child(cur),
                    )
                    .child(
                        div()
                            .text_size(g.font(12.5))
                            .text_color(muted())
                            .child("Letters/numbers require Alt, Ctrl, Shift, or Win."),
                    )
                    .child(
                        div()
                            .text_size(g.font(12.0))
                            .text_color(muted())
                            .child("Press Esc to cancel or Backspace to unbind."),
                    ),
            )
    }
}
