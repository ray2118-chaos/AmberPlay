//! System tray icon with cached AmberPlay icons and a custom dark, theme-accent context menu.

use amberplay_core::{APP_NAME, EngineStatus};
use crossbeam_channel::{Receiver, Sender};
use tray_icon::{Icon, MouseButton, MouseButtonState, TrayIcon, TrayIconBuilder, TrayIconEvent};

use crate::tray_menu;

const IDLE: &[u8] = include_bytes!("../assets/gsr/tray_idle.png");
const RECORDING: &[u8] = include_bytes!("../assets/gsr/tray_recording.png");
const PAUSED: &[u8] = include_bytes!("../assets/gsr/tray_paused.png");

/// Actions triggered by clicking the tray icon or selecting an item in its popup menu.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum TrayAction {
    ShowHide,
    Quit,
}

/// Manages the Windows notification-area icon and routes left/right clicks.
pub struct Tray {
    icon: TrayIcon,
    icons: [Option<Icon>; 3],
    shown: Option<(bool, u8)>,
    accent_rgb: [u8; 3],
    ui_visible: bool,
    menu_tx: Sender<TrayAction>,
    menu_rx: Receiver<TrayAction>,
}

fn load_icon(png: &[u8]) -> Option<Icon> {
    let img = image::load_from_memory(png).ok()?.to_rgba8();
    let (w, h) = img.dimensions();
    Icon::from_rgba(img.into_raw(), w, h).ok()
}

impl Tray {
    /// Creates the system tray icon without attaching the default light Windows context menu.
    pub fn new(initial_accent: [u8; 3]) -> Result<Self, String> {
        let icons = [load_icon(IDLE), load_icon(RECORDING), load_icon(PAUSED)];
        let (menu_tx, menu_rx) = crossbeam_channel::unbounded();
        let mut b = TrayIconBuilder::new()
            .with_menu_on_left_click(false)
            .with_tooltip(APP_NAME);
        if let Some(ref i) = icons[0] {
            b = b.with_icon(i.clone());
        }
        Ok(Self {
            icon: b.build().map_err(|e| e.to_string())?,
            icons,
            shown: None,
            accent_rgb: initial_accent,
            ui_visible: false,
            menu_tx,
            menu_rx,
        })
    }

    /// Updates the accent color used when the user right-clicks to open the dark tray menu.
    pub fn set_accent(&mut self, rgb: [u8; 3]) {
        self.accent_rgb = rgb;
    }

    /// Updates the tray icon state (idle / recording or replay / paused) when state changes.
    pub fn sync(&mut self, status: &EngineStatus, ui_visible: bool) {
        self.ui_visible = ui_visible;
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
        if let Some(ref i) = self.icons[state as usize] {
            let _ = self.icon.set_icon(Some(i.clone()));
        }
        self.shown = Some((ui_visible, state));
    }

    /// Drains pending tray clicks and dark popup menu selections.
    pub fn actions(&self) -> Vec<TrayAction> {
        let mut out = Vec::new();
        while let Ok(ev) = TrayIconEvent::receiver().try_recv() {
            if let TrayIconEvent::Click { button, button_state: MouseButtonState::Up, position, .. } = ev {
                match button {
                    MouseButton::Left => out.push(TrayAction::ShowHide),
                    MouseButton::Right => {
                        tray_menu::open_popup(
                            position.x.round() as i32,
                            position.y.round() as i32,
                            self.ui_visible,
                            self.accent_rgb,
                            self.menu_tx.clone(),
                        );
                    }
                    _ => {}
                }
            }
        }
        while let Ok(action) = self.menu_rx.try_recv() {
            out.push(action);
        }
        out
    }
}
