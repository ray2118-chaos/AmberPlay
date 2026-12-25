//! Main GPUI overlay entity:


use std::sync::Arc;
use std::time::Duration;

use amberplay_core::config::{
    AudioSourceKind, AudioTrackConfig, CaptureMode, ColorMatrix, ColorRange, Config,
    GpuPreference, ImageFormat, NvencPreset, RateControlMode, VideoCodec,
};
use amberplay_core::{
    ActiveCaptureMethod, EngineCommand, EngineEvent, EngineStatus, ScreenshotMode, APP_NAME,
    APP_PUBLISHER, APP_VERSION,
};
use amberplay_engine::win::{audio, detector, engine::Engine};
use gpui_kit::base::{h_flex, v_flex};
use gpui_kit::prelude::FluentBuilder as _;
use gpui_kit::*;
use parking_lot::RwLock;

use crate::hotkeys::HotkeyManager;
use crate::hud::HudWindow;
use crate::notifications::Notifier;
use crate::tray::{Tray, TrayAction};
use crate::{startup, theme};

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum View {
    Home,
    Settings(SettingsTab),
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum SettingsTab {
    Video,
    Audio,
    Image,
    Hud,
    Shortcuts,
    General,
}

impl SettingsTab {
    pub const ALL: [SettingsTab; 6] = [
        SettingsTab::Video,
        SettingsTab::Audio,
        SettingsTab::Image,
        SettingsTab::Hud,
        SettingsTab::Shortcuts,
        SettingsTab::General,
    ];

    pub fn label(self) -> &'static str {
        match self {
            SettingsTab::Video => "Video",
            SettingsTab::Audio => "Audio",
            SettingsTab::Image => "Image",
            SettingsTab::Hud => "HUD",
            SettingsTab::Shortcuts => "Shortcuts",
            SettingsTab::General => "General",
        }
    }
}

pub struct AmberPlayApp {
    pub cfg: Arc<RwLock<Config>>,
    pub engine: Arc<Engine>,
    pub hotkeys: Arc<HotkeyManager>,
    pub notifier: Notifier,
    tray: Option<Tray>,
    hud: Option<HudWindow>,
    status: EngineStatus,
    view: View,
    open_menu: Option<usize>, // 0=replay, 1=record, 2=screenshot, 3=mic
    visible: bool,
    hwnd: isize,
    startup_enabled: bool,
    audio_apps: Vec<(u32, String)>,
}

impl AmberPlayApp {
    #[allow(clippy::too_many_arguments)]
    pub fn new(
        cfg: Arc<RwLock<Config>>,
        engine: Arc<Engine>,
        hotkeys: Arc<HotkeyManager>,
        notifier: Notifier,
        start_visible: bool,
        window: &mut Window,
        cx: &mut Context<Self>,
    ) -> Self {
        // Ensure GPUI's Root background is fully transparent so the desktop/game shows through.
        {
            use gpui_kit::component::{Theme, ThemeMode};
            Theme::change(ThemeMode::Dark, Some(window), cx);
            let t = Theme::global_mut(cx);
            t.font_family = theme::FONT.into();
            t.background = transparent_black();
            t.tokens.background = transparent_black().into();
        }
        let hwnd = crate::window_hwnd(window);
        crate::prepare_overlay_hwnd(hwnd);
        let tray = Tray::new().ok();
        let hud = HudWindow::new();
        let status = engine.status();
        let startup_enabled = startup::is_enabled();

        // Lightweight event pump: sleeps 120ms when completely hidden & idle (zero redraws!).
        cx.spawn_in(window, async move |this, cx| {
            loop {
                cx.background_executor().timer(Duration::from_millis(120)).await;
                if this.update_in(cx, |this, window, cx| this.tick(window, cx)).is_err() {
                    break;
                }
            }
        })
        .detach();

        let mut me = Self {
            cfg,
            engine,
            hotkeys,
            notifier,
            tray,
            hud,
            status,
            view: View::Home,
            open_menu: None,
            visible: false,
            hwnd,
            startup_enabled,
            audio_apps: Vec::new(),
        };
        if start_visible {
            me.show(window, cx);
        } else {
            crate::hide_hwnd(hwnd);
        }
        me
    }

    pub fn show(&mut self, window: &mut Window, cx: &mut Context<Self>) {
        self.visible = true;
        self.view = View::Home;
        self.open_menu = None;
        self.hotkeys.apply(&self.cfg.read().shortcuts, true);
        let hide = self.cfg.read().general.hide_ui_from_capture;
        crate::set_capture_affinity(self.hwnd, hide);
        crate::show_fullscreen_hwnd(self.hwnd);
        self.refresh_audio_apps(cx);
        let _ = window;
        cx.notify();
    }

    pub fn hide(&mut self, cx: &mut Context<Self>) {
        if !self.visible {
            return;
        }
        self.visible = false;
        self.hotkeys.apply(&self.cfg.read().shortcuts, false);
        crate::hide_hwnd(self.hwnd);
        cx.notify();
    }

    pub fn toggle(&mut self, window: &mut Window, cx: &mut Context<Self>) {
        if self.visible {
            self.hide(cx);
        } else {
            self.show(window, cx);
        }
    }

    pub fn open_settings(&mut self, window: &mut Window, cx: &mut Context<Self>) {
        if !self.visible {
            self.show(window, cx);
        }
        self.view = View::Settings(SettingsTab::Video);
        cx.notify();
    }

    pub fn open_gallery(&mut self) {
        let dir = self.cfg.read().video.recordings_dir.clone();
        let _ = std::fs::create_dir_all(&dir);
        let _ = std::process::Command::new("explorer").arg(dir).spawn();
    }

    fn refresh_audio_apps(&mut self, cx: &mut Context<Self>) {
        let task = cx.background_executor().spawn(async { audio::list_audio_apps() });
        cx.spawn(async move |this, cx| {
            let apps = task.await;
            let _ = this.update(cx, |this, cx| {
                this.audio_apps = apps;
                if this.visible {
                    cx.notify();
                }
            });
        })
        .detach();
    }

    fn edit_cfg(&mut self, cx: &mut Context<Self>, f: impl FnOnce(&mut Config)) {
        let mut c = self.cfg.write();
        f(&mut c);
        c.sanitize();
        let _ = c.save();
        crate::notifications::set_hide_from_capture(c.general.hide_ui_from_capture);
        crate::set_capture_affinity(self.hwnd, c.general.hide_ui_from_capture);
        let cloned = c.clone();
        drop(c);
        self.hotkeys.apply(&cloned.shortcuts, self.visible);
        self.engine.send(EngineCommand::UpdateConfig(Box::new(cloned)));
        cx.notify();
    }

    fn tick(&mut self, window: &mut Window, cx: &mut Context<Self>) {
        // Tray events.
        let actions = self.tray.as_ref().map(|t| t.poll_actions()).unwrap_or_default();
        for a in actions {
            match a {
                TrayAction::ToggleOverlay => self.toggle(window, cx),
                TrayAction::ToggleRecording => {
                    if self.status.recording {
                        self.engine.send(EngineCommand::StopRecording);
                    } else {
                        self.engine.send(EngineCommand::StartRecording { output: None });
                    }
                }
                TrayAction::SaveReplay => self.engine.send(EngineCommand::SaveReplay { seconds: None }),
                TrayAction::Screenshot => self.engine.send(EngineCommand::TakeScreenshot {
                    mode: ScreenshotMode::Monitor,
                    output: None,
                }),
                TrayAction::OpenGallery => self.open_gallery(),
                TrayAction::OpenSettings => self.open_settings(window, cx),
                TrayAction::Exit => {
                    self.engine.send(EngineCommand::Shutdown);
                    cx.quit();
                    return;
                }
            }
        }

        // Engine events -> notifications.
        let show_notes = self.cfg.read().general.show_notifications;
        let notify_switch = self.cfg.read().video.auto_switch.notify_on_switch;
        while let Ok(ev) = self.engine.events.try_recv() {
            match ev {
                EngineEvent::RecordingStarted(_) if show_notes => self.notifier.show("Recording started", false),
                EngineEvent::RecordingPaused if show_notes => self.notifier.show("Recording paused", false),
                EngineEvent::RecordingResumed if show_notes => self.notifier.show("Recording resumed", false),
                EngineEvent::RecordingSaved { .. } if show_notes => self.notifier.show("Recording saved", false),
                EngineEvent::ReplayStarted if show_notes => self.notifier.show("Instant Replay enabled", false),
                EngineEvent::ReplayStopped if show_notes => self.notifier.show("Instant Replay disabled", false),
                EngineEvent::ReplaySaved { save_ms, .. } if show_notes => {
                    self.notifier.show(format!("Replay saved ({save_ms} ms)"), false);
                }
                EngineEvent::ScreenshotSaved { .. } if show_notes => self.notifier.show("Screenshot saved", false),
                EngineEvent::CaptureMethodSwitched { to, .. } if show_notes && notify_switch => {
                    self.notifier.show(format!("Switched to {}", to.label()), false);
                }
                EngineEvent::Error(e) => self.notifier.show(e, true),
                EngineEvent::Info(m) if show_notes => self.notifier.show(m, false),
                _ => {}
            }
        }

        self.status = self.engine.status();
        if let Some(ref mut t) = self.tray {
            t.sync(&self.status, self.visible);
        }
        if let Some(ref mut h) = self.hud {
            h.sync(&self.cfg.read().general, &self.status);
        }

        // Skip rendering completely while hidden!
        if self.visible {
            cx.notify();
        }
    }

    fn render_home(&self, window: &Window, cx: &mut Context<Self>) -> Div {
        let vp = window.viewport_size();
        let sf = window.scale_factor();
        let w_phys = f32::from(vp.width) * sf;
        let h_phys = f32::from(vp.height) * sf;
        let k = (h_phys / 1080.0).max(0.5);
        let mid = w_phys / 2.0;

        // Exact 1920x1080 reference coordinate mapping (scales cleanly across DPI & resolution).
        let gx = |v: f32| px((mid + (v - 960.0) * k).round() / sf);
        let gy = |v: f32| px((v * k).round() / sf);
        let gl = |v: f32| px((v * k).round() / sf);
        let gf = |v: f32| px(v * k / sf);

        let st = &self.status;
        let accent = theme::accent();
        let white = theme::text();
        let grey_status = theme::text_status();
        let grey_hk = theme::text_hotkey();

        let rec_status = if st.recording && st.recording_paused {
            "Paused"
        } else if st.recording {
            "Recording"
        } else {
            "Not recording"
        };
        let replay_status = if st.replay_running {
            format!("On ({:.0}s)", st.replay_buffered_secs)
        } else {
            "Off".into()
        };
        let cap_label = st
            .active_capture
            .map(|m| match m {
                ActiveCaptureMethod::Dxgi => "DXGI",
                ActiveCaptureMethod::Wgc => "WGC",
            })
            .unwrap_or("Auto");

        let cell = |id: &'static str, x0: f32, y0: f32, cw: f32, ch: f32, open: bool| {
            div()
                .id(id)
                .absolute()
                .left(gx(x0))
                .top(gy(y0))
                .w(gl(cw))
                .h(gl(ch))
                .border(gl(3.0))
                .border_color(if open && ch < 120.0 { accent } else { rgba(0) })
                .when(open, |d| d.bg(theme::panel_solid()))
                .when(!open, |d| d.hover(move |s| s.bg(theme::panel_solid()).border_color(accent)))
                .cursor_pointer()
        };

        let icon_at = |path: &'static str, x0: f32, y0: f32, x1: f32, y1: f32, color: Rgba| {
            svg()
                .path(path)
                .absolute()
                .left(gx(x0))
                .top(gy(y0))
                .w(gl(x1 - x0))
                .h(gl(y1 - y0))
                .text_color(color)
        };

        let label_left = |s: &'static str, x: f32, y: f32, size: f32, bold: bool, color: Rgba| {
            let d = div()
                .absolute()
                .left(gx(x))
                .top(gy(y))
                .text_size(gf(size))
                .line_height(gf(size))
                .text_color(color)
                .whitespace_nowrap()
                .child(s);
            if bold { d.font_weight(FontWeight::BOLD) } else { d }
        };

        let label_center = |s: String, cx_ref: f32, y: f32, size: f32, bold: bool, color: Rgba| {
            let d = div()
                .absolute()
                .left(gx(cx_ref) - gl(120.0))
                .top(gy(y))
                .w(gl(240.0))
                .flex()
                .justify_center()
                .text_size(gf(size))
                .line_height(gf(size))
                .text_color(color)
                .whitespace_nowrap()
                .child(s);
            if bold { d.font_weight(FontWeight::BOLD) } else { d }
        };

        let mut page = div().absolute().top_0().left_0().size_full();

        // Three sharp translucent black panels at y = 160..400.
        for (x0, x1) in [(320.0, 560.0), (600.0, 1320.0), (1360.0, 1600.0)] {
            page = page.child(
                div()
                    .absolute()
                    .left(gx(x0))
                    .top(gy(160.0))
                    .w(gl(x1 - x0))
                    .h(gl(240.0))
                    .bg(theme::panel()),
            );
        }

        // Left column: Screenshot / Window / Settings (Screenshots)
        page = page
            .child(cell("l-shot", 320.0, 160.0, 240.0, 80.0, false).on_click(cx.listener(|this, _, _, _| {
                this.engine.send(EngineCommand::TakeScreenshot { mode: ScreenshotMode::Monitor, output: None });
            })))
            .child(cell("l-win", 320.0, 240.0, 240.0, 80.0, false).on_click(cx.listener(|this, _, _, _| {
                this.engine.send(EngineCommand::TakeScreenshot { mode: ScreenshotMode::FocusedWindow, output: None });
            })))
            .child(cell("l-set", 320.0, 320.0, 240.0, 80.0, false).on_click(cx.listener(|this, _, _, cx| {
                this.open_menu = None;
                this.view = View::Settings(SettingsTab::Image);
                cx.notify();
            })))
            .child(icon_at("icons/screenshot.svg", 349.0, 182.0, 385.0, 218.0, white))
            .child(label_left("Screenshot", 401.0, 183.0, 17.9, true, white))
            .child(label_left("Alt+F1", 401.0, 207.0, 11.4, false, grey_hk))
            .child(icon_at("icons/window.svg", 347.0, 262.0, 387.0, 298.0, white))
            .child(label_left("Window", 401.0, 263.0, 17.9, true, white))
            .child(label_left("Alt+Shift+F1", 401.0, 287.0, 11.4, false, grey_hk))
            .child(icon_at("icons/gear.svg", 348.0, 341.0, 386.0, 379.0, white))
            .child(label_left("Settings", 401.0, 343.0, 17.9, true, white))
            .child(label_left("Screenshots", 401.0, 367.0, 11.4, false, grey_hk));

        // Center 3 tiles: Instant Replay (600), Record (840), Screenshot (1080)
        let tiles = [
            ("tile-replay", "Instant Replay", "icons/replay.svg", replay_status, st.replay_running, 600.0f32, 0usize),
            ("tile-record", "Record", "icons/record.svg", rec_status.into(), st.recording, 840.0f32, 1usize),
            ("tile-shot", "Screenshot", "icons/screenshot.svg", "Capture Screen".into(), false, 1080.0f32, 2usize),
        ];
        for (id, title, icon, status_txt, active, x0, idx) in tiles {
            let open = self.open_menu == Some(idx);
            let tcx = x0 + 120.0;
            let icon_color = if active { accent } else { white };
            page = page
                .child(cell(id, x0, 160.0, 240.0, 240.0, open).on_click(cx.listener(move |this, _, _, cx| {
                    this.open_menu = if this.open_menu == Some(idx) { None } else { Some(idx) };
                    cx.notify();
                })))
                .when(open, |d| {
                    d.child(
                        div()
                            .absolute()
                            .left(gx(x0))
                            .top(gy(160.0))
                            .w(gl(240.0))
                            .h(gl(3.0))
                            .bg(accent),
                    )
                })
                .child(label_center(title.into(), tcx, 183.0, 17.9, true, white))
                .child(icon_at(icon, tcx - 48.0, 232.0, tcx + 48.0, 328.0, icon_color))
                .child(label_center(status_txt, tcx, 361.0, 15.6, active, if active { accent } else { grey_status }));
        }

        // Right column: Capture mode / Gallery / Mic, Cam, Settings
        page = page
            .child(cell("r-cap", 1360.0, 160.0, 240.0, 80.0, false).on_click(cx.listener(|this, _, _, cx| {
                this.open_menu = None;
                this.view = View::Settings(SettingsTab::Video);
                cx.notify();
            })))
            .child(cell("r-gal", 1360.0, 240.0, 240.0, 80.0, false).on_click(cx.listener(|this, _, _, cx| {
                this.open_gallery();
                this.hide(cx);
            })))
            .child(cell("r-mic", 1360.0, 320.0, 80.0, 80.0, false).on_click(cx.listener(|this, _, _, cx| {
                let next = !this.status.mic_muted;
                this.engine.send(EngineCommand::SetMicMuted(next));
                this.edit_cfg(cx, |c| c.audio.mic_muted = next);
            })))
            .child(cell("r-cam", 1440.0, 320.0, 80.0, 80.0, false))
            .child(cell("r-set", 1520.0, 320.0, 80.0, 80.0, false).on_click(cx.listener(|this, _, _, cx| {
                this.open_menu = None;
                this.view = View::Settings(SettingsTab::Video);
                cx.notify();
            })))
            .child(icon_at("icons/region.svg", 1391.0, 184.0, 1423.0, 216.0, white))
            .child(label_left(cap_label, 1440.0, 190.0, 17.9, true, white))
            .child(icon_at("icons/gallery.svg", 1387.0, 260.0, 1427.0, 300.0, white))
            .child(label_left("Gallery", 1440.0, 271.0, 17.9, true, white))
            .child(icon_at(
                if st.mic_muted { "icons/mic_off.svg" } else { "icons/mic.svg" },
                1382.0,
                342.0,
                1418.0,
                378.0,
                if st.mic_muted { grey_status } else { white },
            ))
            .child(icon_at("icons/cam_off.svg", 1462.0, 342.0, 1498.0, 378.0, grey_status))
            .child(icon_at("icons/gear.svg", 1542.0, 342.0, 1578.0, 378.0, white));

        // Open dropdown directly beneath the active tile (exact 44px rows).
        if let Some(open) = self.open_menu {
            let x0 = 600.0 + 240.0 * open as f32;
            let row = |id: &'static str, idx: usize, label: &'static str, hk: &'static str| {
                let y = 400.0 + 44.0 * idx as f32;
                h_flex()
                    .id(id)
                    .absolute()
                    .left(gx(x0))
                    .top(gy(y))
                    .w(gl(240.0))
                    .h(gl(44.0))
                    .px(gl(18.0))
                    .items_center()
                    .justify_between()
                    .bg(theme::panel_solid())
                    .border(gl(3.0))
                    .border_color(rgba(0))
                    .when(idx > 0, |d| d.border_t_1().border_color(theme::hairline()))
                    .hover(move |s| s.border_color(accent))
                    .cursor_pointer()
                    .child(div().text_size(gf(15.6)).text_color(white).child(label))
                    .child(div().text_size(gf(11.4)).text_color(grey_hk).child(hk))
            };
            match open {
                0 => {
                    page = page.child(
                        row("m-rp-tog", 0, if st.replay_running { "Turn off" } else { "Turn on" }, "Alt+Shift+F10")
                            .on_click(cx.listener(|this, _, _, cx| {
                                this.open_menu = None;
                                if this.status.replay_running {
                                    this.engine.send(EngineCommand::StopReplay);
                                } else {
                                    this.engine.send(EngineCommand::StartReplay);
                                }
                                cx.notify();
                            })),
                    );
                    let mut next = 1;
                    if st.replay_running {
                        page = page.child(row("m-rp-save", next, "Save", "Alt+F10").on_click(cx.listener(|this, _, _, cx| {
                            this.open_menu = None;
                            this.engine.send(EngineCommand::SaveReplay { seconds: None });
                            cx.notify();
                        })));
                        next += 1;
                    }
                    page = page.child(row("m-rp-set", next, "Settings", "").on_click(cx.listener(|this, _, _, cx| {
                        this.open_menu = None;
                        this.view = View::Settings(SettingsTab::Video);
                        cx.notify();
                    })));
                }
                1 => {
                    page = page.child(
                        row("m-rc-tog", 0, if st.recording { "Stop and save" } else { "Start" }, "Alt+F9")
                            .on_click(cx.listener(|this, _, _, cx| {
                                this.open_menu = None;
                                if this.status.recording {
                                    this.engine.send(EngineCommand::StopRecording);
                                } else {
                                    this.engine.send(EngineCommand::StartRecording { output: None });
                                }
                                cx.notify();
                            })),
                    );
                    let mut next = 1;
                    if st.recording {
                        page = page.child(
                            row("m-rc-pause", next, if st.recording_paused { "Resume" } else { "Pause" }, "Alt+F7")
                                .on_click(cx.listener(|this, _, _, cx| {
                                    this.open_menu = None;
                                    this.engine.send(EngineCommand::TogglePause);
                                    cx.notify();
                                })),
                        );
                        next += 1;
                    }
                    page = page.child(row("m-rc-set", next, "Settings", "").on_click(cx.listener(|this, _, _, cx| {
                        this.open_menu = None;
                        this.view = View::Settings(SettingsTab::Video);
                        cx.notify();
                    })));
                }
                _ => {
                    page = page
                        .child(row("m-ss-mon", 0, "Full Screen", "Alt+F1").on_click(cx.listener(|this, _, _, cx| {
                            this.open_menu = None;
                            this.engine.send(EngineCommand::TakeScreenshot { mode: ScreenshotMode::Monitor, output: None });
                            cx.notify();
                        })))
                        .child(row("m-ss-win", 1, "Focused Window", "Alt+Shift+F1").on_click(cx.listener(|this, _, _, cx| {
                            this.open_menu = None;
                            this.engine.send(EngineCommand::TakeScreenshot { mode: ScreenshotMode::FocusedWindow, output: None });
                            cx.notify();
                        })))
                        .child(row("m-ss-set", 2, "Settings", "").on_click(cx.listener(|this, _, _, cx| {
                            this.open_menu = None;
                            this.view = View::Settings(SettingsTab::Image);
                            cx.notify();
                        })));
                }
            }
        }

        page
    }

    fn render_settings(&mut self, tab: SettingsTab, cx: &mut Context<Self>) -> Div {
        let mut sidebar = v_flex()
            .w(px(190.0))
            .h_full()
            .p(px(16.0))
            .gap(px(6.0))
            .bg(theme::panel_solid())
            .border_r_1()
            .border_color(theme::border());

        for t in SettingsTab::ALL {
            let active = t == tab;
            sidebar = sidebar.child(
                h_flex()
                    .id(SharedString::from(format!("tab-{t:?}")))
                    .h(px(38.0))
                    .px(px(12.0))
                    .items_center()
                    .rounded(px(6.0))
                    .bg(if active { theme::accent_soft() } else { rgba(0) })
                    .border_l_2()
                    .border_color(if active { theme::accent() } else { rgba(0) })
                    .hover(|s| s.bg(theme::card()))
                    .cursor_pointer()
                    .child(
                        div()
                            .text_size(px(14.0))
                            .font_weight(if active { FontWeight::BOLD } else { FontWeight::NORMAL })
                            .text_color(if active { theme::text() } else { theme::text_muted() })
                            .child(t.label()),
                    )
                    .on_click(cx.listener(move |this, _, _, cx| {
                        this.view = View::Settings(t);
                        if t == SettingsTab::Audio {
                            this.refresh_audio_apps(cx);
                        }
                        cx.notify();
                    })),
            );
        }

        sidebar = sidebar.child(div().flex_1()).child(
            h_flex()
                .id("settings-back")
                .h(px(36.0))
                .px(px(12.0))
                .items_center()
                .justify_center()
                .rounded(px(6.0))
                .bg(theme::card())
                .border_1()
                .border_color(theme::border())
                .hover(|s| s.border_color(theme::accent()))
                .cursor_pointer()
                .child(div().text_size(px(14.0)).text_color(theme::text()).child("Back to Overlay"))
                .on_click(cx.listener(|this, _, _, cx| {
                    this.view = View::Home;
                    cx.notify();
                })),
        );

        let content = match tab {
            SettingsTab::Video => self.tab_video(cx),
            SettingsTab::Audio => self.tab_audio(cx),
            SettingsTab::Image => self.tab_image(cx),
            SettingsTab::Hud => self.tab_hud(cx),
            SettingsTab::Shortcuts => self.tab_shortcuts(cx),
            SettingsTab::General => self.tab_general(cx),
        };

        div().size_full().flex().items_center().justify_center().child(
            h_flex()
                .w(px(900.0))
                .h(px(580.0))
                .bg(theme::panel())
                .border_1()
                .border_color(theme::border())
                .rounded(px(10.0))
                .overflow_hidden()
                .child(sidebar)
                .child(v_flex().flex_1().h_full().p(px(24.0)).gap(px(14.0)).overflow_hidden().child(content)),
        )
    }

    fn pill(&self, id: impl Into<SharedString>, label: &'static str, active: bool) -> Stateful<Div> {
        div()
            .id(ElementId::Name(id.into()))
            .px(px(12.0))
            .py(px(6.0))
            .rounded(px(6.0))
            .bg(if active { theme::accent() } else { theme::card() })
            .border_1()
            .border_color(if active { theme::accent() } else { theme::border() })
            .text_size(px(13.0))
            .text_color(theme::text())
            .cursor_pointer()
            .child(label)
    }

    fn row(&self, title: &'static str, control: impl IntoElement) -> Div {
        h_flex()
            .w_full()
            .items_center()
            .justify_between()
            .py(px(6.0))
            .child(div().text_size(px(14.0)).text_color(theme::text()).child(title))
            .child(control)
    }

    fn tab_video(&self, cx: &mut Context<Self>) -> Div {
        let v = self.cfg.read().video.clone();
        v_flex()
            .gap(px(10.0))
            .child(div().text_size(px(20.0)).font_weight(FontWeight::BOLD).child("Video Settings"))
            .child(self.row(
                "Capture Mode",
                h_flex()
                    .gap(px(6.0))
                    .child(self.pill("cm-auto", "Auto (DXGI <-> WGC)", v.capture_mode == CaptureMode::Auto).on_click(cx.listener(|t, _, _, cx| t.edit_cfg(cx, |c| c.video.capture_mode = CaptureMode::Auto))))
                    .child(self.pill("cm-wgc", "Force WGC", v.capture_mode == CaptureMode::ForceWgc).on_click(cx.listener(|t, _, _, cx| t.edit_cfg(cx, |c| c.video.capture_mode = CaptureMode::ForceWgc))))
                    .child(self.pill("cm-dxgi", "Force DXGI", v.capture_mode == CaptureMode::ForceDxgi).on_click(cx.listener(|t, _, _, cx| t.edit_cfg(cx, |c| c.video.capture_mode = CaptureMode::ForceDxgi)))),
            ))
            .child(self.row(
                "GPU Encoder",
                h_flex()
                    .gap(px(6.0))
                    .child(self.pill("gpu-auto", "Auto (dGPU)", v.gpu_preference == GpuPreference::Auto).on_click(cx.listener(|t, _, _, cx| t.edit_cfg(cx, |c| c.video.gpu_preference = GpuPreference::Auto))))
                    .child(self.pill("gpu-nv", "NVENC", v.gpu_preference == GpuPreference::Nvidia).on_click(cx.listener(|t, _, _, cx| t.edit_cfg(cx, |c| c.video.gpu_preference = GpuPreference::Nvidia))))
                    .child(self.pill("gpu-amd", "AMF", v.gpu_preference == GpuPreference::Amd).on_click(cx.listener(|t, _, _, cx| t.edit_cfg(cx, |c| c.video.gpu_preference = GpuPreference::Amd))))
                    .child(self.pill("gpu-intel", "QSV", v.gpu_preference == GpuPreference::Intel).on_click(cx.listener(|t, _, _, cx| t.edit_cfg(cx, |c| c.video.gpu_preference = GpuPreference::Intel)))),
            ))
            .child(self.row(
                "Codec",
                h_flex()
                    .gap(px(6.0))
                    .child(self.pill("c-h264", "H.264", v.codec == VideoCodec::H264 || v.codec == VideoCodec::Auto).on_click(cx.listener(|t, _, _, cx| t.edit_cfg(cx, |c| c.video.codec = VideoCodec::H264))))
                    .child(self.pill("c-hevc", "HEVC", v.codec == VideoCodec::Hevc).on_click(cx.listener(|t, _, _, cx| t.edit_cfg(cx, |c| c.video.codec = VideoCodec::Hevc))))
                    .child(self.pill("c-av1", "AV1", v.codec == VideoCodec::Av1).on_click(cx.listener(|t, _, _, cx| t.edit_cfg(cx, |c| c.video.codec = VideoCodec::Av1)))),
            ))
            .child(self.row(
                "Rate Control",
                h_flex()
                    .gap(px(6.0))
                    .child(self.pill("rc-vbr", "VBR", v.rate_control == RateControlMode::Vbr).on_click(cx.listener(|t, _, _, cx| t.edit_cfg(cx, |c| c.video.rate_control = RateControlMode::Vbr))))
                    .child(self.pill("rc-cbr", "CBR", v.rate_control == RateControlMode::Cbr).on_click(cx.listener(|t, _, _, cx| t.edit_cfg(cx, |c| c.video.rate_control = RateControlMode::Cbr))))
                    .child(self.pill("rc-cqp", "CQP", v.rate_control == RateControlMode::Cqp).on_click(cx.listener(|t, _, _, cx| t.edit_cfg(cx, |c| c.video.rate_control = RateControlMode::Cqp)))),
            ))
            .child(self.row(
                "Bitrate (1 Mbps steps)",
                h_flex()
                    .gap(px(8.0))
                    .items_center()
                    .child(self.pill("br-minus", "-1", false).on_click(cx.listener(|t, _, _, cx| t.edit_cfg(cx, |c| c.video.bitrate_kbps = c.video.bitrate_kbps.saturating_sub(1000).max(1000)))))
                    .child(div().text_size(px(14.0)).child(format!("{} Mbps", v.bitrate_kbps / 1000)))
                    .child(self.pill("br-plus", "+1", false).on_click(cx.listener(|t, _, _, cx| t.edit_cfg(cx, |c| c.video.bitrate_kbps = (c.video.bitrate_kbps + 1000).min(200_000))))),
            ))
            .child(self.row(
                "Frame Rate",
                h_flex()
                    .gap(px(6.0))
                    .child(self.pill("fps-30", "30", v.fps == 30).on_click(cx.listener(|t, _, _, cx| t.edit_cfg(cx, |c| c.video.fps = 30))))
                    .child(self.pill("fps-60", "60", v.fps == 60).on_click(cx.listener(|t, _, _, cx| t.edit_cfg(cx, |c| c.video.fps = 60))))
                    .child(self.pill("fps-120", "120", v.fps == 120).on_click(cx.listener(|t, _, _, cx| t.edit_cfg(cx, |c| c.video.fps = 120))))
                    .child(self.pill("fps-144", "144", v.fps == 144).on_click(cx.listener(|t, _, _, cx| t.edit_cfg(cx, |c| c.video.fps = 144)))),
            ))
            .child(self.row(
                "Color Range / Matrix",
                h_flex()
                    .gap(px(6.0))
                    .child(self.pill("cr-lim", "Limited", v.color_range == ColorRange::Limited).on_click(cx.listener(|t, _, _, cx| t.edit_cfg(cx, |c| c.video.color_range = ColorRange::Limited))))
                    .child(self.pill("cr-full", "Full", v.color_range == ColorRange::Full).on_click(cx.listener(|t, _, _, cx| t.edit_cfg(cx, |c| c.video.color_range = ColorRange::Full))))
                    .child(self.pill("cm-709", "BT.709", v.color_matrix == ColorMatrix::Bt709).on_click(cx.listener(|t, _, _, cx| t.edit_cfg(cx, |c| c.video.color_matrix = ColorMatrix::Bt709))))
                    .child(self.pill("cm-601", "BT.601", v.color_matrix == ColorMatrix::Bt601).on_click(cx.listener(|t, _, _, cx| t.edit_cfg(cx, |c| c.video.color_matrix = ColorMatrix::Bt601)))),
            ))
            .child(self.row(
                "NVENC Preset",
                h_flex()
                    .gap(px(6.0))
                    .child(self.pill("pr-p1", "P1", v.nvenc_preset == NvencPreset::P1).on_click(cx.listener(|t, _, _, cx| t.edit_cfg(cx, |c| c.video.nvenc_preset = NvencPreset::P1))))
                    .child(self.pill("pr-p4", "P4", v.nvenc_preset == NvencPreset::P4).on_click(cx.listener(|t, _, _, cx| t.edit_cfg(cx, |c| c.video.nvenc_preset = NvencPreset::P4))))
                    .child(self.pill("pr-p7", "P7", v.nvenc_preset == NvencPreset::P7).on_click(cx.listener(|t, _, _, cx| t.edit_cfg(cx, |c| c.video.nvenc_preset = NvencPreset::P7)))),
            ))
            .child(self.row(
                "Crash-Safe Fragmented MP4",
                self.pill("fmp4-tog", if v.fragmented_mp4 { "On (fMP4)" } else { "Off (MP4)" }, v.fragmented_mp4)
                    .on_click(cx.listener(|t, _, _, cx| t.edit_cfg(cx, |c| c.video.fragmented_mp4 ^= true))),
            ))
            .child(self.row(
                "Replay Buffer Duration",
                h_flex()
                    .gap(px(6.0))
                    .child(self.pill("rp-30", "30s", v.replay_seconds == 30).on_click(cx.listener(|t, _, _, cx| t.edit_cfg(cx, |c| c.video.replay_seconds = 30))))
                    .child(self.pill("rp-60", "60s", v.replay_seconds == 60).on_click(cx.listener(|t, _, _, cx| t.edit_cfg(cx, |c| c.video.replay_seconds = 60))))
                    .child(self.pill("rp-180", "3m", v.replay_seconds == 180).on_click(cx.listener(|t, _, _, cx| t.edit_cfg(cx, |c| c.video.replay_seconds = 180))))
                    .child(self.pill("rp-300", "5m", v.replay_seconds == 300).on_click(cx.listener(|t, _, _, cx| t.edit_cfg(cx, |c| c.video.replay_seconds = 300)))),
            ))
            .child(self.row(
                "Auto-Switch Notification",
                self.pill("as-not", if v.auto_switch.notify_on_switch { "On" } else { "Off" }, v.auto_switch.notify_on_switch)
                    .on_click(cx.listener(|t, _, _, cx| t.edit_cfg(cx, |c| c.video.auto_switch.notify_on_switch ^= true))),
            ))
    }

    fn tab_audio(&self, cx: &mut Context<Self>) -> Div {
        let a = self.cfg.read().audio.clone();
        let mut col = v_flex()
            .gap(px(10.0))
            .child(
                h_flex()
                    .justify_between()
                    .items_center()
                    .child(div().text_size(px(20.0)).font_weight(FontWeight::BOLD).child(format!("Audio Tracks ({} / 6)", a.tracks.len())))
                    .child(
                        h_flex()
                            .gap(px(6.0))
                            .child(self.pill("add-desk", "+ Desktop", false).on_click(cx.listener(|t, _, _, cx| {
                                t.edit_cfg(cx, |c| {
                                    if c.audio.tracks.len() < 6 {
                                        c.audio.tracks.push(AudioTrackConfig::default());
                                    }
                                });
                            })))
                            .child(self.pill("add-mic", "+ Mic", false).on_click(cx.listener(|t, _, _, cx| {
                                t.edit_cfg(cx, |c| {
                                    if c.audio.tracks.len() < 6 {
                                        c.audio.tracks.push(AudioTrackConfig::default_mic());
                                    }
                                });
                            }))),
                    ),
            );
        for (i, tr) in a.tracks.iter().enumerate() {
            let label = format!("Track {}: {} ({:.0}%)", i + 1, tr.name, tr.volume * 100.0);
            col = col.child(
                h_flex()
                    .w_full()
                    .p(px(10.0))
                    .rounded(px(6.0))
                    .bg(theme::card())
                    .border_1()
                    .border_color(theme::border())
                    .justify_between()
                    .items_center()
                    .child(div().text_size(px(14.0)).child(label))
                    .child(
                        h_flex()
                            .gap(px(6.0))
                            .child(self.pill(format!("tr-mute-{i}"), if tr.muted { "Muted" } else { "Mute" }, tr.muted).on_click(cx.listener(move |t, _, _, cx| {
                                t.edit_cfg(cx, |c| {
                                    if let Some(x) = c.audio.tracks.get_mut(i) {
                                        x.muted ^= true;
                                    }
                                });
                            })))
                            .child(self.pill(format!("tr-del-{i}"), "Remove", false).on_click(cx.listener(move |t, _, _, cx| {
                                t.edit_cfg(cx, |c| {
                                    if i < c.audio.tracks.len() {
                                        c.audio.tracks.remove(i);
                                    }
                                });
                            }))),
                    ),
            );
        }
        if !self.audio_apps.is_empty() {
            col = col.child(div().pt(px(8.0)).text_size(px(13.0)).text_color(theme::text_muted()).child("Running Audio Apps (click to add track):"));
            let mut apps_row = h_flex().flex_wrap().gap(px(6.0));
            for (_pid, name) in self.audio_apps.iter().take(8) {
                let name_cl = name.clone();
                let id = format!("app-add-{name}");
                apps_row = apps_row.child(
                    div()
                        .id(ElementId::Name(id.into()))
                        .px(px(10.0))
                        .py(px(4.0))
                        .rounded(px(5.0))
                        .bg(theme::card())
                        .border_1()
                        .border_color(theme::border())
                        .hover(|s| s.border_color(theme::accent()))
                        .text_size(px(12.0))
                        .cursor_pointer()
                        .child(name.clone())
                        .on_click(cx.listener(move |t, _, _, cx| {
                            let n = name_cl.clone();
                            t.edit_cfg(cx, |c| {
                                if c.audio.tracks.len() < 6 {
                                    c.audio.tracks.push(AudioTrackConfig {
                                        name: n.clone(),
                                        source: AudioSourceKind::App,
                                        app_target: n,
                                        volume: 1.0,
                                        muted: false,
                                        is_ptt_controlled: false,
                                    });
                                }
                            });
                        })),
                );
            }
            col = col.child(apps_row);
        }
        col
    }

    fn tab_image(&self, cx: &mut Context<Self>) -> Div {
        let im = self.cfg.read().image.clone();
        v_flex()
            .gap(px(10.0))
            .child(div().text_size(px(20.0)).font_weight(FontWeight::BOLD).child("Image / Screenshot Settings"))
            .child(self.row(
                "Format",
                h_flex()
                    .gap(px(6.0))
                    .child(self.pill("img-png", "PNG", im.format == ImageFormat::Png).on_click(cx.listener(|t, _, _, cx| t.edit_cfg(cx, |c| c.image.format = ImageFormat::Png))))
                    .child(self.pill("img-jpg", "JPG", im.format == ImageFormat::Jpg).on_click(cx.listener(|t, _, _, cx| t.edit_cfg(cx, |c| c.image.format = ImageFormat::Jpg))))
                    .child(self.pill("img-webp", "WebP", im.format == ImageFormat::Webp).on_click(cx.listener(|t, _, _, cx| t.edit_cfg(cx, |c| c.image.format = ImageFormat::Webp)))),
            ))
            .child(self.row(
                "Copy to Clipboard",
                self.pill("img-clip", if im.copy_to_clipboard { "On" } else { "Off" }, im.copy_to_clipboard)
                    .on_click(cx.listener(|t, _, _, cx| t.edit_cfg(cx, |c| c.image.copy_to_clipboard ^= true))),
            ))
            .child(self.row(
                "Capture Cursor",
                self.pill("img-cur", if im.capture_cursor { "On" } else { "Off" }, im.capture_cursor)
                    .on_click(cx.listener(|t, _, _, cx| t.edit_cfg(cx, |c| c.image.capture_cursor ^= true))),
            ))
            .child(self.row(
                "Folder",
                div().text_size(px(12.0)).text_color(theme::text_muted()).child(im.screenshots_dir.to_string_lossy().into_owned()),
            ))
    }

    fn tab_hud(&self, cx: &mut Context<Self>) -> Div {
        let g = self.cfg.read().general.clone();
        v_flex()
            .gap(px(10.0))
            .child(div().text_size(px(20.0)).font_weight(FontWeight::BOLD).child("HUD & Notifications"))
            .child(self.row(
                "Show Status HUD",
                self.pill("hud-on", if g.hud_enabled { "On" } else { "Off" }, g.hud_enabled)
                    .on_click(cx.listener(|t, _, _, cx| t.edit_cfg(cx, |c| c.general.hud_enabled ^= true))),
            ))
            .child(self.row(
                "HUD Size (min 12 px)",
                h_flex()
                    .gap(px(6.0))
                    .items_center()
                    .child(self.pill("hud-sm", "-", false).on_click(cx.listener(|t, _, _, cx| t.edit_cfg(cx, |c| c.general.hud_size_px = (c.general.hud_size_px - 2.0).max(12.0)))))
                    .child(div().text_size(px(14.0)).child(format!("{:.0} px", g.hud_size_px)))
                    .child(self.pill("hud-lg", "+", false).on_click(cx.listener(|t, _, _, cx| t.edit_cfg(cx, |c| c.general.hud_size_px = (c.general.hud_size_px + 2.0).min(64.0))))),
            ))
            .child(self.row(
                "HUD Horizontal (X)",
                h_flex()
                    .gap(px(6.0))
                    .items_center()
                    .child(self.pill("hud-x-l", "Left", g.hud_x < 0.1).on_click(cx.listener(|t, _, _, cx| t.edit_cfg(cx, |c| c.general.hud_x = 0.01))))
                    .child(self.pill("hud-x-m", "Center", (g.hud_x - 0.5).abs() < 0.1).on_click(cx.listener(|t, _, _, cx| t.edit_cfg(cx, |c| c.general.hud_x = 0.5))))
                    .child(self.pill("hud-x-r", "Right", g.hud_x > 0.9).on_click(cx.listener(|t, _, _, cx| t.edit_cfg(cx, |c| c.general.hud_x = 0.99)))),
            ))
            .child(self.row(
                "HUD Vertical (Y)",
                h_flex()
                    .gap(px(6.0))
                    .items_center()
                    .child(self.pill("hud-y-t", "Top", g.hud_y < 0.1).on_click(cx.listener(|t, _, _, cx| t.edit_cfg(cx, |c| c.general.hud_y = 0.01))))
                    .child(self.pill("hud-y-m", "Center", (g.hud_y - 0.5).abs() < 0.1).on_click(cx.listener(|t, _, _, cx| t.edit_cfg(cx, |c| c.general.hud_y = 0.5))))
                    .child(self.pill("hud-y-b", "Bottom", g.hud_y > 0.9).on_click(cx.listener(|t, _, _, cx| t.edit_cfg(cx, |c| c.general.hud_y = 0.99)))),
            ))
            .child(self.row(
                "Notifications (symmetric fade)",
                self.pill("not-tog", if g.show_notifications { "On" } else { "Off" }, g.show_notifications)
                    .on_click(cx.listener(|t, _, _, cx| t.edit_cfg(cx, |c| c.general.show_notifications ^= true))),
            ))
    }

    fn tab_shortcuts(&self, _cx: &mut Context<Self>) -> Div {
        let sc = self.cfg.read().shortcuts.clone();
        let failed = self.hotkeys.failed();
        let mut col = v_flex()
            .gap(px(8.0))
            .child(div().text_size(px(20.0)).font_weight(FontWeight::BOLD).child("Shortcuts"));
        for (name, hk) in sc.all_named() {
            let label = hk.map(|h| h.to_string()).unwrap_or_else(|| "Unbound".into());
            let clash = hk.is_some_and(|h| failed.contains(&h));
            col = col.child(
                h_flex()
                    .w_full()
                    .justify_between()
                    .py(px(4.0))
                    .child(div().text_size(px(14.0)).child(name.replace('_', " ")))
                    .child(
                        div()
                            .px(px(10.0))
                            .py(px(4.0))
                            .rounded(px(5.0))
                            .bg(theme::card())
                            .border_1()
                            .border_color(if clash { theme::accent() } else { theme::border() })
                            .text_size(px(12.0))
                            .child(if clash { format!("{label} (in use)") } else { label }),
                    ),
            );
        }
        col
    }

    fn tab_general(&self, cx: &mut Context<Self>) -> Div {
        let g = self.cfg.read().general.clone();
        v_flex()
            .gap(px(10.0))
            .child(div().text_size(px(20.0)).font_weight(FontWeight::BOLD).child("General"))
            .child(self.row(
                "Start with Windows (--minimized)",
                self.pill("gen-start", if self.startup_enabled { "On" } else { "Off" }, self.startup_enabled)
                    .on_click(cx.listener(|t, _, _, cx| {
                        let next = !t.startup_enabled;
                        if startup::set_enabled(next).is_ok() {
                            t.startup_enabled = next;
                            t.edit_cfg(cx, |c| c.general.start_with_windows = next);
                        }
                    })),
            ))
            .child(self.row(
                "Hide UI from Capture",
                self.pill("gen-hide", if g.hide_ui_from_capture { "On" } else { "Off" }, g.hide_ui_from_capture)
                    .on_click(cx.listener(|t, _, _, cx| t.edit_cfg(cx, |c| c.general.hide_ui_from_capture ^= true))),
            ))
            .child(
                v_flex()
                    .mt(px(16.0))
                    .p(px(14.0))
                    .rounded(px(8.0))
                    .bg(theme::card())
                    .border_1()
                    .border_color(theme::border())
                    .gap(px(4.0))
                    .child(div().text_size(px(15.0)).font_weight(FontWeight::BOLD).child(format!("{APP_NAME} v{APP_VERSION}")))
                    .child(div().text_size(px(13.0)).text_color(theme::text_muted()).child(format!("Publisher: {APP_PUBLISHER} • License: MIT")))
                    .child(div().text_size(px(12.0)).text_color(theme::text_muted()).child(format!("GPU: {}", self.status.gpu_name)))
                    .child(div().text_size(px(12.0)).text_color(theme::text_muted()).child(format!("Foreground: {}", detector::inspect_foreground().exe))),
            )
            .child(
                div().pt(px(8.0)).child(
                    self.pill("gen-exit", "Exit AmberPlay", false).on_click(cx.listener(|t, _, _, cx| {
                        t.engine.send(EngineCommand::Shutdown);
                        cx.quit();
                    })),
                ),
            )
    }
}

impl Render for AmberPlayApp {
    fn render(&mut self, window: &mut Window, cx: &mut Context<Self>) -> impl IntoElement {
        if !self.visible {
            return div().id("amberplay-root").size_full();
        }
        let is_home = matches!(self.view, View::Home);
        let body = match self.view {
            View::Home => self.render_home(window, cx),
            View::Settings(tab) => self.render_settings(tab, cx),
        };
        div()
            .id("amberplay-root")
            .size_full()
            .bg(theme::bg_dim())
            .font_family(theme::FONT)
            .text_color(theme::text())
            .relative()
            .child(
                // Reference top bar: 80px near-opaque black, centered title, right X close button.
                div()
                    .absolute()
                    .top_0()
                    .left_0()
                    .w_full()
                    .h(px(80.0))
                    .bg(theme::top_bar())
                    .flex()
                    .items_center()
                    .justify_center()
                    .child(
                        div()
                            .text_size(px(32.0))
                            .font_weight(FontWeight::BOLD)
                            .text_color(theme::text())
                            .child(APP_NAME),
                    )
                    .child(
                        div()
                            .id("btn-close")
                            .absolute()
                            .right(px(32.0))
                            .top(px(24.0))
                            .size(px(32.0))
                            .flex()
                            .items_center()
                            .justify_center()
                            .border_2()
                            .border_color(transparent_black())
                            .hover(|s| s.border_color(theme::accent()))
                            .cursor_pointer()
                            .child(svg().path("icons/close.svg").size(px(16.0)).text_color(theme::text()))
                            .on_click(cx.listener(|this, _, _, cx| this.hide(cx))),
                    ),
            )
            .child(if is_home {
                div().absolute().top_0().left_0().size_full().child(body)
            } else {
                div().pt(px(80.0)).size_full().child(body)
            })
    }
}
