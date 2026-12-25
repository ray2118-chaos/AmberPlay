//! System tray icon with cached AmberPlay icons and dark-ready native menu.

use amberplay_core::{EngineStatus, APP_NAME};
use tray_icon::menu::{Menu, MenuEvent, MenuItem, PredefinedMenuItem};
use tray_icon::{Icon, MouseButton, MouseButtonState, TrayIcon, TrayIconBuilder, TrayIconEvent};

const IDLE_PNG: &[u8] = include_bytes!("../../../assets/icons/tray_idle.png");
const REC_PNG: &[u8] = include_bytes!("../../../assets/icons/tray_recording.png");
const PAUSED_PNG: &[u8] = include_bytes!("../../../assets/icons/tray_paused.png");

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum TrayAction {
    ToggleOverlay,
    ToggleRecording,
    SaveReplay,
    Screenshot,
    OpenGallery,
    OpenSettings,
    Exit,
}

pub struct Tray {
    icon: TrayIcon,
    show_hide: MenuItem,
    rec_item: MenuItem,
    icons: [Option<Icon>; 3],
    last_state: Option<(bool, u8, bool)>,
}

fn load_icon(bytes: &[u8]) -> Option<Icon> {
    let img = image::load_from_memory(bytes).ok()?.to_rgba8();
    let (w, h) = img.dimensions();
    Icon::from_rgba(img.into_raw(), w, h).ok()
}

impl Tray {
    pub fn new() -> Result<Self, String> {
        let show_hide = MenuItem::with_id("toggle_overlay", "Show Overlay (Alt+Z)", true, None);
        let rec_item = MenuItem::with_id("toggle_recording", "Start Recording (Alt+F9)", true, None);
        let replay_item = MenuItem::with_id("save_replay", "Save Instant Replay (Alt+F10)", true, None);
        let shot_item = MenuItem::with_id("screenshot", "Capture Screenshot (Alt+F1)", true, None);
        let gallery_item = MenuItem::with_id("gallery", "Gallery", true, None);
        let settings_item = MenuItem::with_id("settings", "Settings", true, None);
        let exit_item = MenuItem::with_id("exit", "Exit AmberPlay", true, None);

        let menu = Menu::new();
        menu.append_items(&[
            &show_hide,
            &PredefinedMenuItem::separator(),
            &rec_item,
            &replay_item,
            &shot_item,
            &PredefinedMenuItem::separator(),
            &gallery_item,
            &settings_item,
            &PredefinedMenuItem::separator(),
            &exit_item,
        ])
        .map_err(|e| e.to_string())?;

        let icons = [load_icon(IDLE_PNG), load_icon(REC_PNG), load_icon(PAUSED_PNG)];
        let mut builder = TrayIconBuilder::new()
            .with_menu(Box::new(menu))
            .with_menu_on_left_click(false)
            .with_tooltip(APP_NAME);
        if let Some(ref ic) = icons[0] {
            builder = builder.with_icon(ic.clone());
        }
        let icon = builder.build().map_err(|e| e.to_string())?;
        Ok(Self { icon, show_hide, rec_item, icons, last_state: None })
    }

    pub fn sync(&mut self, st: &EngineStatus, visible: bool) {
        let icon_idx = if st.recording && st.recording_paused {
            2
        } else if st.recording || st.replay_running {
            1
        } else {
            0
        };
        let key = (visible, icon_idx, st.recording);
        if self.last_state == Some(key) {
            return;
        }
        self.last_state = Some(key);
        self.show_hide.set_text(if visible {
            "Hide Overlay (Alt+Z)"
        } else {
            "Show Overlay (Alt+Z)"
        });
        self.rec_item.set_text(if st.recording {
            "Stop Recording (Alt+F9)"
        } else {
            "Start Recording (Alt+F9)"
        });
        if let Some(ref ic) = self.icons[icon_idx as usize] {
            let _ = self.icon.set_icon(Some(ic.clone()));
        }
    }

    pub fn poll_actions(&self) -> Vec<TrayAction> {
        let mut out = Vec::new();
        while let Ok(ev) = TrayIconEvent::receiver().try_recv() {
            if let TrayIconEvent::Click {
                button: MouseButton::Left,
                button_state: MouseButtonState::Up,
                ..
            } = ev
            {
                out.push(TrayAction::ToggleOverlay);
            }
        }
        while let Ok(ev) = MenuEvent::receiver().try_recv() {
            let act = match ev.id.0.as_str() {
                "toggle_overlay" => Some(TrayAction::ToggleOverlay),
                "toggle_recording" => Some(TrayAction::ToggleRecording),
                "save_replay" => Some(TrayAction::SaveReplay),
                "screenshot" => Some(TrayAction::Screenshot),
                "gallery" => Some(TrayAction::OpenGallery),
                "settings" => Some(TrayAction::OpenSettings),
                "exit" => Some(TrayAction::Exit),
                _ => None,
            };
            if let Some(a) = act {
                out.push(a);
            }
        }
        out
    }
}
