//! Persistent JSON settings for AmberPlay-RS with atomic saves.

use std::path::PathBuf;

use serde::{Deserialize, Serialize};

use crate::hotkey::{Hotkey, MOD_ALT, MOD_CTRL, MOD_SHIFT};
use crate::paths;

#[derive(Clone, Copy, Debug, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "snake_case")]
pub enum CaptureMode {
    /// Automatically use DXGI (borderless Win10) on desktop and hot-swap to WGC (dGPU) for games.
    Auto,
    /// Always capture with Windows Graphics Capture (dGPU preferred).
    ForceWgc,
    /// Always capture with DXGI Desktop Duplication (borderless Win10, monitors only).
    ForceDxgi,
    /// Capture a specific window via WGC.
    SpecificWindow,
}

impl Default for CaptureMode {
    fn default() -> Self {
        CaptureMode::Auto
    }
}

#[derive(Clone, Copy, Debug, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "snake_case")]
pub enum GpuPreference {
    /// Prefer discrete GPU (NVIDIA > AMD >= 2 GB > Intel >= 2 GB > iGPU).
    Auto,
    Nvidia,
    Amd,
    Intel,
    /// Explicit DXGI adapter ordinal.
    Index(u32),
}

impl Default for GpuPreference {
    fn default() -> Self {
        GpuPreference::Auto
    }
}

#[derive(Clone, Copy, Debug, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "snake_case")]
pub enum VideoCodec {
    Auto,
    H264,
    Hevc,
    Av1,
}

impl Default for VideoCodec {
    fn default() -> Self {
        VideoCodec::H264
    }
}

#[derive(Clone, Copy, Debug, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "snake_case")]
pub enum RateControlMode {
    Vbr,
    Cbr,
    Cqp,
}

impl Default for RateControlMode {
    fn default() -> Self {
        RateControlMode::Vbr
    }
}

#[derive(Clone, Copy, Debug, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "snake_case")]
pub enum ColorRange {
    Limited,
    Full,
}

impl Default for ColorRange {
    fn default() -> Self {
        ColorRange::Limited
    }
}

#[derive(Clone, Copy, Debug, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "snake_case")]
pub enum ColorMatrix {
    Bt709,
    Bt601,
}

impl Default for ColorMatrix {
    fn default() -> Self {
        ColorMatrix::Bt709
    }
}

#[derive(Clone, Copy, Debug, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "snake_case")]
pub enum NvencPreset {
    P1,
    P2,
    P3,
    P4,
    P5,
    P6,
    P7,
}

impl Default for NvencPreset {
    fn default() -> Self {
        NvencPreset::P4
    }
}

#[derive(Clone, Copy, Debug, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "snake_case")]
pub enum ImageFormat {
    Png,
    Jpg,
    Webp,
}

impl Default for ImageFormat {
    fn default() -> Self {
        ImageFormat::Png
    }
}

/// Screen corner where the floating webcam PiP preview is anchored.
#[derive(Clone, Copy, Debug, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "snake_case")]
pub enum CameraCorner {
    TopLeft,
    TopRight,
    BottomLeft,
    BottomRight,
}

impl Default for CameraCorner {
    fn default() -> Self {
        CameraCorner::BottomLeft
    }
}

#[derive(Clone, Copy, Debug, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "snake_case")]
pub enum AudioSourceKind {
    DefaultOutput,
    DefaultInput,
    App,
}

#[derive(Clone, Debug, PartialEq, Serialize, Deserialize)]
#[serde(default)]
pub struct AudioTrackConfig {
    pub name: String,
    pub source: AudioSourceKind,
    /// Executable name or PID string when `source == AudioSourceKind::App`.
    pub app_target: String,
    pub volume: f32,
    pub muted: bool,
    pub is_ptt_controlled: bool,
}

impl Default for AudioTrackConfig {
    fn default() -> Self {
        Self {
            name: "Desktop Audio".into(),
            source: AudioSourceKind::DefaultOutput,
            app_target: String::new(),
            volume: 1.0,
            muted: false,
            is_ptt_controlled: false,
        }
    }
}

impl AudioTrackConfig {
    pub fn default_mic() -> Self {
        Self {
            name: "Microphone".into(),
            source: AudioSourceKind::DefaultInput,
            app_target: String::new(),
            volume: 1.0,
            muted: false,
            is_ptt_controlled: false,
        }
    }
}

#[derive(Clone, Debug, PartialEq, Serialize, Deserialize)]
#[serde(default)]
pub struct AutoSwitchConfig {
    pub enabled: bool,
    /// Delay before switching DXGI -> WGC when a game starts (ms).
    pub to_wgc_delay_ms: u64,
    /// Delay before switching WGC -> DXGI after leaving/Alt-Tabbing a game (ms).
    pub to_dxgi_delay_ms: u64,
    /// Show a notification when auto-switch changes capture mode.
    pub notify_on_switch: bool,
    /// Executable names (lowercase) forced to WGC Game Mode.
    pub always_wgc_apps: Vec<String>,
    /// Executable names (lowercase) forced to DXGI Desktop Mode even when fullscreen.
    pub always_dxgi_apps: Vec<String>,
}

impl Default for AutoSwitchConfig {
    fn default() -> Self {
        Self {
            enabled: true,
            to_wgc_delay_ms: 1500,
            to_dxgi_delay_ms: 4000,
            notify_on_switch: false,
            always_wgc_apps: Vec::new(),
            always_dxgi_apps: Vec::new(),
        }
    }
}

#[derive(Clone, Debug, PartialEq, Serialize, Deserialize)]
#[serde(default)]
pub struct VideoConfig {
    pub capture_mode: CaptureMode,
    pub monitor_index: usize,
    pub target_window_title: String,
    pub gpu_preference: GpuPreference,
    pub codec: VideoCodec,
    pub rate_control: RateControlMode,
    pub bitrate_kbps: u32,
    /// CQP quality (0..=100, higher = better).
    pub cqp_quality: u32,
    pub nvenc_preset: NvencPreset,
    pub fps: u32,
    pub cfr: bool,
    pub scale_enabled: bool,
    pub width: u32,
    pub height: u32,
    pub color_range: ColorRange,
    pub color_matrix: ColorMatrix,
    pub gop_seconds: f64,
    pub capture_cursor: bool,
    /// Crash-safe fragmented MP4 (flushes every ~1 s).
    pub fragmented_mp4: bool,
    /// Replay buffer duration in seconds.
    pub replay_seconds: u32,
    /// Optional hard RAM cap for the replay buffer in MB (0 = unlimited).
    pub replay_ram_limit_mb: u32,
    pub restart_replay_on_save: bool,
    pub suspend_replay_while_recording: bool,
    pub auto_start_replay_on_launch: bool,
    pub auto_start_replay_on_game: bool,
    pub replay_only_on_ac_power: bool,
    pub recordings_dir: PathBuf,
    pub replays_dir: PathBuf,
    pub game_subfolders: bool,
    pub name_after_app: bool,
    /// Raise GPU scheduling priority when capturing in WGC Game Mode.
    pub raise_gpu_priority_in_game: bool,
    pub auto_switch: AutoSwitchConfig,
}

impl Default for VideoConfig {
    fn default() -> Self {
        Self {
            capture_mode: CaptureMode::Auto,
            monitor_index: 0,
            target_window_title: String::new(),
            gpu_preference: GpuPreference::Auto,
            codec: VideoCodec::H264,
            rate_control: RateControlMode::Vbr,
            bitrate_kbps: 16_000,
            cqp_quality: 75,
            nvenc_preset: NvencPreset::P4,
            fps: 60,
            cfr: true,
            scale_enabled: false,
            width: 1920,
            height: 1080,
            color_range: ColorRange::Limited,
            color_matrix: ColorMatrix::Bt709,
            gop_seconds: 1.0,
            capture_cursor: true,
            fragmented_mp4: true,
            replay_seconds: 60,
            replay_ram_limit_mb: 512,
            restart_replay_on_save: false,
            suspend_replay_while_recording: false,
            auto_start_replay_on_launch: false,
            auto_start_replay_on_game: false,
            replay_only_on_ac_power: false,
            recordings_dir: paths::recordings_dir(),
            replays_dir: paths::replays_dir(),
            game_subfolders: true,
            name_after_app: true,
            raise_gpu_priority_in_game: true,
            auto_switch: AutoSwitchConfig::default(),
        }
    }
}

#[derive(Clone, Debug, PartialEq, Serialize, Deserialize)]
#[serde(default)]
pub struct AudioConfig {
    /// Up to 6 independent audio tracks.
    pub tracks: Vec<AudioTrackConfig>,
    /// Mix all active tracks into one stereo AAC track instead of separate tracks.
    pub mix_single_track: bool,
    /// Push-to-talk enabled for tracks marked `is_ptt_controlled`.
    pub ptt_enabled: bool,
    pub mic_muted: bool,
}

impl Default for AudioConfig {
    fn default() -> Self {
        Self {
            tracks: vec![AudioTrackConfig::default()],
            mix_single_track: false,
            ptt_enabled: false,
            mic_muted: false,
        }
    }
}

#[derive(Clone, Debug, PartialEq, Serialize, Deserialize)]
#[serde(default)]
pub struct ImageConfig {
    pub format: ImageFormat,
    /// JPEG/WebP quality (1..=100).
    pub quality: u8,
    pub capture_cursor: bool,
    pub copy_to_clipboard: bool,
    pub save_to_disk: bool,
    pub screenshots_dir: PathBuf,
    pub game_subfolders: bool,
}

impl Default for ImageConfig {
    fn default() -> Self {
        Self {
            format: ImageFormat::Png,
            quality: 92,
            capture_cursor: true,
            copy_to_clipboard: true,
            save_to_disk: true,
            screenshots_dir: paths::screenshots_dir(),
            game_subfolders: true,
        }
    }
}

#[derive(Clone, Debug, PartialEq, Serialize, Deserialize)]
#[serde(default)]
pub struct ShortcutConfig {
    pub toggle_overlay: Option<Hotkey>,
    pub toggle_recording: Option<Hotkey>,
    pub pause_recording: Option<Hotkey>,
    pub toggle_replay: Option<Hotkey>,
    pub save_replay: Option<Hotkey>,
    pub save_replay_1min: Option<Hotkey>,
    pub save_replay_10min: Option<Hotkey>,
    pub screenshot_monitor: Option<Hotkey>,
    pub screenshot_window: Option<Hotkey>,
    pub toggle_mic_mute: Option<Hotkey>,
    pub push_to_talk: Option<Hotkey>,
}

impl Default for ShortcutConfig {
    fn default() -> Self {
        Self {
            toggle_overlay: Some(Hotkey::key(MOD_ALT, 0x5A)),              // Alt+Z
            toggle_recording: Some(Hotkey::key(MOD_ALT, 0x78)),            // Alt+F9
            pause_recording: Some(Hotkey::key(MOD_ALT, 0x76)),             // Alt+F7
            toggle_replay: Some(Hotkey::key(MOD_ALT | MOD_SHIFT, 0x79)),   // Alt+Shift+F10
            save_replay: Some(Hotkey::key(MOD_ALT, 0x79)),                 // Alt+F10
            save_replay_1min: Some(Hotkey::key(MOD_ALT, 0x7A)),            // Alt+F11
            save_replay_10min: Some(Hotkey::key(MOD_ALT, 0x7B)),           // Alt+F12
            screenshot_monitor: Some(Hotkey::key(MOD_ALT, 0x70)),          // Alt+F1
            screenshot_window: Some(Hotkey::key(MOD_ALT | MOD_SHIFT, 0x70)), // Alt+Shift+F1
            toggle_mic_mute: Some(Hotkey::key(MOD_CTRL | MOD_ALT, 0x4D)),  // Ctrl+Alt+M
            push_to_talk: None,
        }
    }
}

impl ShortcutConfig {
    /// Rejects duplicate shortcut bindings across distinct slots.
    pub fn try_set(&mut self, slot: &str, binding: Option<Hotkey>) -> Result<(), String> {
        if let Some(hk) = binding {
            for (name, existing) in self.all_named() {
                if name != slot && existing == Some(hk) {
                    return Err(format!("Shortcut {hk} is already assigned to '{name}'"));
                }
            }
        }
        match slot {
            "toggle_overlay" => self.toggle_overlay = binding,
            "toggle_recording" => self.toggle_recording = binding,
            "pause_recording" => self.pause_recording = binding,
            "toggle_replay" => self.toggle_replay = binding,
            "save_replay" => self.save_replay = binding,
            "save_replay_1min" => self.save_replay_1min = binding,
            "save_replay_10min" => self.save_replay_10min = binding,
            "screenshot_monitor" => self.screenshot_monitor = binding,
            "screenshot_window" => self.screenshot_window = binding,
            "toggle_mic_mute" => self.toggle_mic_mute = binding,
            "push_to_talk" => self.push_to_talk = binding,
            _ => return Err(format!("Unknown shortcut slot '{slot}'")),
        }
        Ok(())
    }

    pub fn all_named(&self) -> [(&'static str, Option<Hotkey>); 11] {
        [
            ("toggle_overlay", self.toggle_overlay),
            ("toggle_recording", self.toggle_recording),
            ("pause_recording", self.pause_recording),
            ("toggle_replay", self.toggle_replay),
            ("save_replay", self.save_replay),
            ("save_replay_1min", self.save_replay_1min),
            ("save_replay_10min", self.save_replay_10min),
            ("screenshot_monitor", self.screenshot_monitor),
            ("screenshot_window", self.screenshot_window),
            ("toggle_mic_mute", self.toggle_mic_mute),
            ("push_to_talk", self.push_to_talk),
        ]
    }
}

#[derive(Clone, Debug, PartialEq, Serialize, Deserialize)]
#[serde(default)]
pub struct GeneralConfig {
    pub start_with_windows: bool,
    pub hide_ui_from_capture: bool,
    pub show_notifications: bool,
    pub hud_enabled: bool,
    /// Normalized screen coordinates 0.0..=1.0 for corner-to-corner placement.
    pub hud_x: f32,
    pub hud_y: f32,
    /// HUD icon size in pixels (min 12).
    pub hud_size_px: f32,
    /// Floating webcam PiP preview width in pixels (16:9 height derived automatically).
    pub camera_size_px: f32,
    /// Corner where the floating webcam PiP preview is anchored.
    pub camera_corner: CameraCorner,
    /// `false` = vertical column, `true` = horizontal row.
    pub hud_horizontal: bool,
    pub hud_show_record: bool,
    pub hud_show_replay: bool,
    pub hud_show_mic: bool,
    pub hud_show_camera: bool,
    /// Accent color as `#RRGGBB` (e.g. `#E53935`, `#76B900`, `#2196F3`).
    pub accent_color: String,
    /// Notification hold duration: `"fast"` (2 s), `"normal"` (4 s), `"slow"` (6 s).
    pub notification_speed: String,
    pub notify_recording_started: bool,
    pub notify_recording_saved: bool,
    pub notify_replay_toggled: bool,
    pub notify_replay_saved: bool,
    pub notify_screenshot_saved: bool,
    pub notify_mic_toggled: bool,
    pub notify_errors: bool,
}

impl Default for GeneralConfig {
    fn default() -> Self {
        Self {
            start_with_windows: false,
            hide_ui_from_capture: false,
            show_notifications: true,
            hud_enabled: true,
            hud_x: 0.98,
            hud_y: 0.02,
            hud_size_px: 20.0,
            camera_size_px: 256.0,
            camera_corner: CameraCorner::BottomLeft,
            hud_horizontal: false,
            hud_show_record: true,
            hud_show_replay: true,
            hud_show_mic: true,
            hud_show_camera: true,
            accent_color: "#E53935".into(),
            notification_speed: "normal".into(),
            notify_recording_started: true,
            notify_recording_saved: true,
            notify_replay_toggled: true,
            notify_replay_saved: true,
            notify_screenshot_saved: true,
            notify_mic_toggled: true,
            notify_errors: true,
        }
    }
}

#[derive(Clone, Debug, Default, PartialEq, Serialize, Deserialize)]
#[serde(default)]
pub struct Config {
    pub video: VideoConfig,
    pub audio: AudioConfig,
    pub image: ImageConfig,
    pub shortcuts: ShortcutConfig,
    pub general: GeneralConfig,
}

impl Config {
    pub fn file_path() -> PathBuf {
        paths::data_dir().join("config.json")
    }

    pub fn load() -> Self {
        Self::load_from(&Self::file_path())
    }

    pub fn load_from(path: &std::path::Path) -> Self {
        let mut cfg: Self = match std::fs::read_to_string(path) {
            Ok(text) => serde_json::from_str(&text).unwrap_or_default(),
            Err(_) => Self::default(),
        };
        cfg.sanitize();
        cfg
    }

    pub fn save(&self) -> std::io::Result<()> {
        self.save_to(&Self::file_path())
    }

    /// Atomic write: write temp file then rename so crashes never truncate config.json.
    pub fn save_to(&self, path: &std::path::Path) -> std::io::Result<()> {
        if let Some(parent) = path.parent() {
            std::fs::create_dir_all(parent)?;
        }
        let tmp = path.with_extension("json.tmp");
        let json = serde_json::to_vec_pretty(self)
            .map_err(|e| std::io::Error::new(std::io::ErrorKind::InvalidData, e))?;
        std::fs::write(&tmp, json)?;
        std::fs::rename(&tmp, path)?;
        Ok(())
    }

    pub fn sanitize(&mut self) {
        self.video.fps = self.video.fps.clamp(1, 500);
        self.video.bitrate_kbps = self.video.bitrate_kbps.clamp(500, 500_000);
        self.video.cqp_quality = self.video.cqp_quality.clamp(1, 100);
        self.video.gop_seconds = self.video.gop_seconds.clamp(0.5, 10.0);
        self.video.replay_seconds = self.video.replay_seconds.clamp(5, 3600);
        self.image.quality = self.image.quality.clamp(1, 100);
        self.audio.tracks.truncate(6);
        for t in &mut self.audio.tracks {
            t.volume = t.volume.clamp(0.0, 4.0);
        }
        self.general.hud_x = self.general.hud_x.clamp(0.0, 1.0);
        self.general.hud_y = self.general.hud_y.clamp(0.0, 1.0);
        self.general.hud_size_px = self.general.hud_size_px.clamp(12.0, 96.0);
        self.general.camera_size_px = self.general.camera_size_px.clamp(120.0, 520.0);
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn config_round_trip_and_atomic_save() {
        let dir = std::env::temp_dir().join(format!("amberplay-core-cfg-{}", std::process::id()));
        let path = dir.join("config.json");
        let mut cfg = Config::default();
        cfg.video.bitrate_kbps = 24_000;
        cfg.video.auto_switch.always_wgc_apps.push("eldenring.exe".into());
        cfg.audio.tracks.push(AudioTrackConfig::default_mic());
        cfg.save_to(&path).unwrap();
        let back = Config::load_from(&path);
        assert_eq!(back, cfg);
        let _ = std::fs::remove_dir_all(dir);
    }

    #[test]
    fn shortcut_duplicate_rejected() {
        let mut s = ShortcutConfig::default();
        let taken = s.save_replay;
        assert!(s.try_set("toggle_recording", taken).is_err());
        assert!(s.try_set("save_replay", taken).is_ok());
        assert!(s.try_set("toggle_recording", None).is_ok());
    }

    #[test]
    fn sanitize_clamps_bounds() {
        let mut cfg = Config::default();
        cfg.general.hud_size_px = 4.0;
        cfg.audio.tracks = (0..10).map(|_| AudioTrackConfig::default()).collect();
        cfg.video.fps = 9999;
        cfg.sanitize();
        assert_eq!(cfg.general.hud_size_px, 12.0);
        assert_eq!(cfg.audio.tracks.len(), 6);
        assert_eq!(cfg.video.fps, 500);
    }
}
