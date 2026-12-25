//! System tray icon with cached AmberPlay icons (no per-state PNG re-decode).

use amberplay_core::{EngineStatus, APP_NAME};
use tray_icon::menu::{Menu, MenuEvent, MenuItem, PredefinedMenuItem};
use tray_icon::{Icon, MouseButton, MouseButtonState, TrayIcon, TrayIconBuilder, TrayIconEvent};

const IDLE: &[u8] = include_bytes!("../assets/gsr/tray_idle.png");
const RECORDING: &[u8] = include_bytes!("../assets/gsr/tray_recording.png");
const PAUSED: &[u8] = include_bytes!("../assets/gsr/tray_paused.png");

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum TrayAction {
    ShowHide,
    Quit,
}

pub struct Tray {
    icon: TrayIcon,
    show_hide: MenuItem,
    icons: [Option<Icon>; 3],
    shown: Option<(bool, u8)>,
}

fn load(png: &[u8]) -> Option<Icon> {
    let img = image::load_from_memory(png).ok()?.to_rgba8();
    let (w, h) = img.dimensions();
    Icon::from_rgba(img.into_raw(), w, h).ok()
}

impl Tray {
    pub fn new() -> Result<Self, String> {
        let show_hide = MenuItem::with_id("show-hide", "Show Overlay (Alt+Z)", true, None);
        let menu = Menu::new();
        menu.append_items(&[
            &show_hide,
            &PredefinedMenuItem::separator(),
            &MenuItem::with_id("quit", "Quit AmberPlay", true, None),
        ])
        .map_err(|e| e.to_string())?;
        let icons = [load(IDLE), load(RECORDING), load(PAUSED)];
        let mut b = TrayIconBuilder::new()
            .with_menu(Box::new(menu))
            .with_menu_on_left_click(false)
            .with_tooltip(APP_NAME);
        if let Some(ref i) = icons[0] {
            b = b.with_icon(i.clone());
        }
        Ok(Self {
            icon: b.build().map_err(|e| e.to_string())?,
            show_hide,
            icons,
            shown: None,
        })
    }

    pub fn sync(&mut self, status: &EngineStatus, ui_visible: bool) {
        let state = if status.recording && status.recording_paused {
            2
        } else if status.recording || status.replay_running {
            1
        } else {
            0
        };
        if self.shown == Some((ui_visible, state)) {
            return;
        }
        self.show_hide.set_text(if ui_visible {
            "Hide Overlay (Alt+Z)"
        } else {
            "Show Overlay (Alt+Z)"
        });
        if let Some(ref i) = self.icons[state as usize] {
            let _ = self.icon.set_icon(Some(i.clone()));
        }
        self.shown = Some((ui_visible, state));
    }

    pub fn actions(&self) -> Vec<TrayAction> {
        let mut out = Vec::new();
        while let Ok(ev) = TrayIconEvent::receiver().try_recv() {
            if let TrayIconEvent::Click {
                button: MouseButton::Left,
                button_state: MouseButtonState::Up,
                ..
            } = ev
            {
                out.push(TrayAction::ShowHide);
            }
        }
        while let Ok(ev) = MenuEvent::receiver().try_recv() {
            match ev.id.0.as_str() {
                "show-hide" => out.push(TrayAction::ShowHide),
                "quit" => out.push(TrayAction::Quit),
                _ => {}
            }
        }
        out
    }
}
