//! Shared configuration, paths, hotkeys, and engine IPC types for AmberPlay-RS.

pub mod config;
pub mod hotkey;
pub mod paths;

use std::path::PathBuf;
use std::time::{Duration, Instant};

pub const APP_NAME: &str = "AmberPlay";
pub const APP_PUBLISHER: &str = "Absoulte Chaos";
pub const APP_VERSION: &str = env!("CARGO_PKG_VERSION");

/// Active capture backend reported by the engine.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum ActiveCaptureMethod {
    /// DXGI Desktop Duplication (borderless on Windows 10 desktop).
    Dxgi,
    /// Windows Graphics Capture (dGPU RTX/Radeon/Intel path for games & windows).
    Wgc,
}

impl ActiveCaptureMethod {
    pub fn label(self) -> &'static str {
        match self {
            ActiveCaptureMethod::Dxgi => "DXGI (Desktop)",
            ActiveCaptureMethod::Wgc => "WGC (Game / dGPU)",
        }
    }
}

/// Commands sent from UI/CLI/hotkeys into the recording engine.
#[derive(Clone, Debug)]
pub enum EngineCommand {
    StartRecording { output: Option<PathBuf> },
    StopRecording,
    TogglePause,
    StartReplay,
    StopReplay,
    /// Save the last `seconds` (None = entire configured replay duration).
    SaveReplay { seconds: Option<u32> },
    TakeScreenshot { mode: ScreenshotMode, output: Option<PathBuf> },
    /// Live mute/unmute microphone tracks without restarting capture.
    SetMicMuted(bool),
    /// True while the global Push-to-Talk shortcut is held down (unmutes `is_ptt_controlled` tracks).
    SetPttActive(bool),
    /// Live per-track volume multiplier (0.0 ..= 4.0).
    SetTrackVolume { track_index: usize, volume: f32 },
    /// Push updated config into the running engine (hot-updates auto-switch rules, PTT, etc.).
    UpdateConfig(Box<config::Config>),
    Shutdown,
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum ScreenshotMode {
    Monitor,
    FocusedWindow,
    Region { x: i32, y: i32, width: u32, height: u32 },
}

/// Events emitted asynchronously by the engine for notifications/UI.
#[derive(Clone, Debug)]
pub enum EngineEvent {
    RecordingStarted(PathBuf),
    RecordingPaused,
    RecordingResumed,
    RecordingSaved { path: PathBuf, duration_secs: f64, bytes: u64 },
    ReplayStarted,
    ReplayStopped,
    ReplaySaved { path: PathBuf, duration_secs: f64, bytes: u64, save_ms: u128 },
    ScreenshotSaved { path: PathBuf, copied_clipboard: bool },
    CaptureMethodSwitched { from: ActiveCaptureMethod, to: ActiveCaptureMethod, reason: String },
    Error(String),
    Info(String),
}

/// Live snapshot polled or pushed to the UI.
#[derive(Clone, Debug, Default)]
pub struct EngineStatus {
    pub recording: bool,
    pub recording_paused: bool,
    pub recording_elapsed: Duration,
    pub replay_running: bool,
    pub replay_buffered_secs: f64,
    pub replay_buffer_bytes: usize,
    pub active_capture: Option<ActiveCaptureMethod>,
    pub encoder_name: String,
    pub gpu_name: String,
    pub mic_muted: bool,
    pub frames_encoded: u64,
    pub frames_repeated: u64,
    pub frames_dropped: u64,
    pub capture_switches: u64,
}

/// Helper for tracking running elapsed time minus pauses.
#[derive(Clone, Copy, Debug)]
pub struct RunTimer {
    started: Instant,
    paused_since: Option<Instant>,
    paused_total: Duration,
}

impl RunTimer {
    pub fn start() -> Self {
        Self {
            started: Instant::now(),
            paused_since: None,
            paused_total: Duration::ZERO,
        }
    }

    pub fn is_paused(&self) -> bool {
        self.paused_since.is_some()
    }

    pub fn pause(&mut self) {
        if self.paused_since.is_none() {
            self.paused_since = Some(Instant::now());
        }
    }

    pub fn resume(&mut self) {
        if let Some(p) = self.paused_since.take() {
            self.paused_total += p.elapsed();
        }
    }

    pub fn elapsed(&self) -> Duration {
        let end = self.paused_since.unwrap_or_else(Instant::now);
        end.saturating_duration_since(self.started)
            .saturating_sub(self.paused_total)
    }

    pub fn paused_total(&self) -> Duration {
        let extra = self.paused_since.map(|p| p.elapsed()).unwrap_or(Duration::ZERO);
        self.paused_total + extra
    }
}
