//! High-level AmberPlay-RS recording & instant replay engine.
//!
//! Coordinates:
//! - Persistent encode GPU (RTX 3050 / dGPU preferred via `GpuPreference::Auto`)
//! - Gapless `CaptureManager` (`DXGI` borderless desktop <-> `WGC` dGPU gaming)
//! - Event-driven `ForegroundWatcher` + `SwitchStateMachine` (zero idle CPU)
//! - Direct `nvEncodeAPI64.dll` NVENC (with automatic Media Foundation fallback)
//! - Event-driven WASAPI audio tracks (up to 6) with live mute/PTT & volume
//! - Zero-copy `Arc<[u8]>` GOP replay ring & crash-safe fMP4/MP4 recording with pause/resume

use std::io::{BufWriter, Write};
use std::path::{Path, PathBuf};
use std::sync::atomic::{AtomicBool, AtomicU64, Ordering};
use std::sync::mpsc::{self, Sender};
use std::sync::Arc;
use std::thread::JoinHandle;
use std::time::{Duration, Instant};

use amberplay_core::config::{
    CaptureMode, ColorMatrix, ColorRange, Config, ImageFormat, RateControlMode, VideoCodec as CfgCodec,
};
use amberplay_core::paths::reserve_output;
use amberplay_core::{ActiveCaptureMethod, EngineCommand, EngineEvent, EngineStatus, RunTimer};
use crossbeam_channel::{unbounded, Receiver as CbReceiver, Sender as CbSender};
use parking_lot::Mutex;
use windows::core::Interface;
use windows::Win32::System::Com::{CoInitializeEx, COINIT_MULTITHREADED};

use crate::mp4::{ColorInfo, FragmentedMp4Writer, Mp4Writer, TrackKind, TrackSpec, VideoCodec};
use crate::ring::{Packet, Ring, Snapshot};
use crate::{aac, av1, nal};

use super::audio::{self, AacFrame, AudioCapture, TrackControl};
use super::capture::{CaptureManager, CaptureTarget};
use super::clock;
use super::convert::{self, Converter, Nv12};
use super::d3d::{self, Gpu};
use super::detector::{self, ForegroundWatcher, SwitchStateMachine};
use super::encoder::{Encoded, Encoder, Input, RateControl, Settings};
use super::nvenc::Nvenc;
use super::screenshot;

fn codec_of(c: CfgCodec) -> VideoCodec {
    match c {
        CfgCodec::Hevc => VideoCodec::Hevc,
        CfgCodec::Av1 => VideoCodec::Av1,
        CfgCodec::Auto | CfgCodec::H264 => VideoCodec::H264,
    }
}

fn color_info(matrix: ColorMatrix, range: ColorRange) -> ColorInfo {
    let full = range == ColorRange::Full;
    match matrix {
        ColorMatrix::Bt601 => ColorInfo::bt601(full),
        ColorMatrix::Bt709 => ColorInfo::bt709(full),
    }
}

struct VideoState {
    codec: VideoCodec,
    size: (u32, u32),
    params: nal::ParamSets,
    seq: Option<(av1::SequenceHeader, Vec<u8>)>,
}

impl VideoState {
    fn sample(&mut self, e: &Encoded) -> Option<(Vec<u8>, bool)> {
        match self.codec {
            VideoCodec::H264 | VideoCodec::Hevc => {
                let c = if self.codec == VideoCodec::H264 { nal::Codec::H264 } else { nal::Codec::Hevc };
                let s = nal::to_sample(c, &e.data, &mut self.params);
                (!s.data.is_empty()).then_some((s.data, s.keyframe || e.key))
            }
            VideoCodec::Av1 => {
                let s = av1::to_sample_sized(&e.data, &mut self.seq, Some(self.size))?;
                (!s.data.is_empty()).then_some((s.data, s.keyframe || e.key))
            }
        }
    }

    fn config(&self) -> Option<Vec<u8>> {
        match self.codec {
            VideoCodec::H264 => nal::avcc(&self.params),
            VideoCodec::Hevc => nal::hvcc(&self.params),
            VideoCodec::Av1 => self.seq.as_ref().map(|(h, o)| av1::av1c(h, o)),
        }
    }
}

enum RecWriter {
    Fragmented(FragmentedMp4Writer<BufWriter<std::fs::File>>),
    Standard(Mp4Writer<BufWriter<std::fs::File>>),
}

struct ActiveRecording {
    path: PathBuf,
    writer: RecWriter,
    timer: RunTimer,
    start_pts: Option<i64>,
    last_pts: Vec<i64>,
    config_written: bool,
}

impl ActiveRecording {
    fn new(path: PathBuf, specs: Vec<TrackSpec>, fps: u32, fragmented: bool) -> std::io::Result<Self> {
        if let Some(p) = path.parent() {
            std::fs::create_dir_all(p)?;
        }
        let n = specs.len();
        let file = BufWriter::with_capacity(2 << 20, std::fs::File::create(&path)?);
        let writer = if fragmented {
            RecWriter::Fragmented(FragmentedMp4Writer::new(file, specs, fps))
        } else {
            RecWriter::Standard(Mp4Writer::new(file, specs)?)
        };
        Ok(Self {
            path,
            writer,
            timer: RunTimer::start(),
            start_pts: None,
            last_pts: vec![i64::MIN; n],
            config_written: false,
        })
    }

    fn write(&mut self, stream: usize, pts: i64, data: &[u8], key: bool, video_cfg: Option<&[u8]>) -> std::io::Result<()> {
        if self.timer.is_paused() {
            return Ok(());
        }
        let adj_pts = pts - (self.timer.paused_total().as_nanos() as i64 / 100);
        if stream == 0 && self.start_pts.is_none() {
            if !key {
                return Ok(());
            }
            self.start_pts = Some(adj_pts);
        }
        let Some(start) = self.start_pts else {
            return Ok(());
        };
        if adj_pts < start || adj_pts <= self.last_pts[stream] {
            return Ok(());
        }
        if !self.config_written {
            if let Some(cfg) = video_cfg {
                match &mut self.writer {
                    RecWriter::Fragmented(w) => w.set_video_config(0, cfg.to_vec()),
                    RecWriter::Standard(w) => w.set_video_config(0, cfg.to_vec()),
                }
                self.config_written = true;
            }
        }
        self.last_pts[stream] = adj_pts;
        match &mut self.writer {
            RecWriter::Fragmented(w) => w.write_sample(stream, adj_pts, data, key),
            RecWriter::Standard(w) => w.write_sample(stream, adj_pts, data, key),
        }
    }

    fn finish(mut self, video_cfg: Option<Vec<u8>>, frame_ticks: i64) -> std::io::Result<(PathBuf, f64, u64)> {
        if let Some(cfg) = video_cfg {
            match &mut self.writer {
                RecWriter::Fragmented(w) => w.set_video_config(0, cfg),
                RecWriter::Standard(w) => w.set_video_config(0, cfg),
            }
        }
        let frames = match &self.writer {
            RecWriter::Fragmented(w) => w.sample_count(0),
            RecWriter::Standard(w) => w.sample_count(0),
        };
        let dur_secs = self.timer.elapsed().as_secs_f64();
        let bytes = match self.writer {
            RecWriter::Fragmented(w) => {
                let mut f = w.finish()?;
                f.flush()?;
                f.get_ref().metadata().map(|m| m.len()).unwrap_or(0)
            }
            RecWriter::Standard(mut w) => {
                w.set_last_duration(0, frame_ticks);
                let mut f = w.finish()?;
                f.flush()?;
                f.get_ref().metadata().map(|m| m.len()).unwrap_or(0)
            }
        };
        if frames == 0 {
            let _ = std::fs::remove_file(&self.path);
            return Err(std::io::Error::other("nothing recorded (0 frames)"));
        }
        Ok((self.path, dur_secs, bytes))
    }
}

fn write_replay_mp4(path: &Path, specs: Vec<TrackSpec>, snap: &Snapshot, frame_ticks: i64) -> std::io::Result<u64> {
    if let Some(p) = path.parent() {
        std::fs::create_dir_all(p)?;
    }
    let f = BufWriter::with_capacity(1 << 20, std::fs::File::create(path)?);
    let mut w = Mp4Writer::new(f, specs)?;
    let mut idx = vec![0usize; snap.streams.len()];
    loop {
        let next = (0..snap.streams.len())
            .filter(|s| idx[*s] < snap.streams[*s].len())
            .min_by_key(|s| snap.streams[*s][idx[*s]].pts);
        let Some(s) = next else { break };
        let p = &snap.streams[s][idx[s]];
        let _ = w.write_sample(s, p.pts, &p.data, p.key);
        idx[s] += 1;
    }
    w.set_last_duration(0, frame_ticks);
    let mut out = w.finish()?;
    out.flush()?;
    Ok(out.get_ref().metadata().map(|m| m.len()).unwrap_or(0))
}

struct LivePipeline {
    stop: Arc<AtomicBool>,
    force_key: Arc<AtomicBool>,
    capture: Arc<Mutex<CaptureManager>>,
    pacer: Option<JoinHandle<()>>,
    mf_encoder: Option<JoinHandle<windows::core::Result<()>>>,
    audio_caps: Vec<AudioCapture>,
    audio_ctls: Vec<(usize, TrackControl)>,
    encoder_name: String,
    size: (u32, u32),
    codec: VideoCodec,
    color: ColorInfo,
    audio_specs: Vec<TrackSpec>,
}

impl LivePipeline {
    fn stop(mut self) {
        self.stop.store(true, Ordering::Relaxed);
        if let Some(p) = self.pacer.take() {
            let _ = p.join();
        }
        if let Some(e) = self.mf_encoder.take() {
            let _ = e.join();
        }
        self.audio_caps.clear();
        // CaptureManager drops cleanly with Arc.
    }
}

/// Public handle to the AmberPlay-RS background engine.
pub struct Engine {
    cmd_tx: CbSender<EngineCommand>,
    pub events: CbReceiver<EngineEvent>,
    status: Arc<Mutex<EngineStatus>>,
    thread: Option<JoinHandle<()>>,
}

impl Engine {
    pub fn spawn(initial_cfg: Config) -> Self {
        let (cmd_tx, cmd_rx) = unbounded();
        let (ev_tx, ev_rx) = unbounded();
        let status = Arc::new(Mutex::new(EngineStatus::default()));
        let status2 = status.clone();
        let thread = std::thread::Builder::new()
            .name("amberplay-engine".into())
            .spawn(move || run_engine(initial_cfg, cmd_rx, ev_tx, status2))
            .expect("spawn engine thread");
        Self { cmd_tx, events: ev_rx, status, thread: Some(thread) }
    }

    pub fn send(&self, cmd: EngineCommand) {
        let _ = self.cmd_tx.send(cmd);
    }

    pub fn status(&self) -> EngineStatus {
        self.status.lock().clone()
    }

    pub fn shutdown(mut self) {
        let _ = self.cmd_tx.send(EngineCommand::Shutdown);
        if let Some(t) = self.thread.take() {
            let _ = t.join();
        }
    }
}

enum InternalMsg {
    Video(Encoded),
    Audio(usize, AacFrame),
    Saved(Result<(PathBuf, f64, u64, u128), String>),
}

fn resolve_capture_target(cfg: &Config) -> CaptureTarget {
    match cfg.video.capture_mode {
        CaptureMode::SpecificWindow if !cfg.video.target_window_title.trim().is_empty() => {
            let want = cfg.video.target_window_title.to_ascii_lowercase();
            if let Some(w) = detector::visible_windows()
                .into_iter()
                .find(|w| w.title.to_ascii_lowercase().contains(&want))
            {
                return CaptureTarget::Window(w.hwnd);
            }
            CaptureTarget::FocusedWindow
        }
        CaptureMode::SpecificWindow => CaptureTarget::FocusedWindow,
        _ => CaptureTarget::Monitor(cfg.video.monitor_index),
    }
}

fn start_pipeline(
    cfg: &Config,
    gpu: &Gpu,
    initial_method: ActiveCaptureMethod,
    ptt_active: bool,
    int_tx: &Sender<InternalMsg>,
    stats: &Arc<[AtomicU64; 3]>,
) -> Result<LivePipeline, String> {
    let target = resolve_capture_target(cfg);
    let method = if matches!(target, CaptureTarget::Window(_) | CaptureTarget::FocusedWindow) {
        ActiveCaptureMethod::Wgc
    } else {
        initial_method
    };
    let cap_mgr = CaptureManager::new(gpu.clone(), target, cfg.video.capture_cursor, method)
        .map_err(|e| format!("capture start failed: {}", e.message()))?;

    // Wait briefly for first frame dimensions.
    let t0 = Instant::now();
    while cap_mgr.latest.lock().unwrap().seq == 0 && t0.elapsed() < Duration::from_secs(2) {
        std::thread::sleep(Duration::from_millis(5));
    }
    let (cw, ch) = {
        let l = cap_mgr.latest.lock().unwrap();
        if l.seq > 0 { l.content } else { cap_mgr.size }
    };
    let (w, h) = if cfg.video.scale_enabled {
        (cfg.video.width.max(16) & !1, cfg.video.height.max(16) & !1)
    } else {
        (cw.max(16) & !1, ch.max(16) & !1)
    };
    if !convert::nv12_uav_supported(gpu) {
        return Err(format!("{} does not support NV12 UAV typed stores", gpu.adapter_name));
    }
    let codec = codec_of(cfg.video.codec);
    let color = color_info(cfg.video.color_matrix, cfg.video.color_range);
    let rc = match cfg.video.rate_control {
        RateControlMode::Cbr => RateControl::Cbr,
        RateControlMode::Vbr => RateControl::Vbr,
        RateControlMode::Cqp => RateControl::Quality(cfg.video.cqp_quality),
    };
    let gop = ((cfg.video.fps as f64 * cfg.video.gop_seconds).round() as u32).max(1);
    let enc_settings = Settings {
        codec,
        width: w,
        height: h,
        fps: cfg.video.fps,
        bitrate: cfg.video.bitrate_kbps * 1000,
        rate_control: rc,
        gop,
        color_range: cfg.video.color_range,
        color_matrix: cfg.video.color_matrix,
        nvenc_preset: cfg.video.nvenc_preset,
    };

    let mut conv = Converter::new(gpu, w, h, cfg.video.color_matrix, cfg.video.color_range)
        .map_err(|e| format!("compute shader init failed: {}", e.message()))?;
    let pool_count = 4usize;
    let pool: Vec<Nv12> = (0..pool_count)
        .map(|_| conv.target())
        .collect::<windows::core::Result<Vec<_>>>()
        .map_err(|e| format!("NV12 pool alloc failed: {}", e.message()))?;

    let (enc_tx, enc_rx) = mpsc::channel::<Encoded>();
    {
        let fwd = int_tx.clone();
        std::thread::Builder::new()
            .name("vid-fwd".into())
            .spawn(move || {
                while let Ok(v) = enc_rx.recv() {
                    if fwd.send(InternalMsg::Video(v)).is_err() {
                        break;
                    }
                }
            })
            .ok();
    }

    // Prefer direct nvEncodeAPI64.dll on NVIDIA GPUs; fall back cleanly to Media Foundation.
    let mut direct_nvenc: Option<Nvenc> = None;
    let mut mf_encoder_handle: Option<JoinHandle<windows::core::Result<()>>> = None;
    let mut mf_tx: Option<mpsc::SyncSender<Input>> = None;
    let encoder_name: String;

    if gpu.is_nvidia() {
        let surfaces: Vec<*mut std::ffi::c_void> = pool.iter().map(|n| n.texture.as_raw()).collect();
        match Nvenc::new(gpu.device.as_raw(), &surfaces, &enc_settings, enc_tx.clone()) {
            Ok(nv) => {
                direct_nvenc = Some(nv);
                encoder_name = "NVENC (Direct SDK)".into();
            }
            Err(reason) => {
                eprintln!("amberplay: direct NVENC unavailable ({reason}); falling back to Media Foundation");
                let enc = Encoder::new(gpu, enc_settings)
                    .map_err(|e| format!("MF encoder fallback failed: {}", e.message()))?;
                encoder_name = format!("{} (MF)", enc.name);
                let (ftx, frx) = mpsc::sync_channel::<Input>(2);
                mf_tx = Some(ftx);
                mf_encoder_handle = Some(
                    std::thread::Builder::new()
                        .name("mf-enc".into())
                        .spawn(move || enc.run(frx, enc_tx))
                        .map_err(|e| e.to_string())?,
                );
            }
        }
    } else {
        let enc = Encoder::new(gpu, enc_settings)
            .map_err(|e| format!("MF encoder init failed: {}", e.message()))?;
        encoder_name = format!("{} (MF)", enc.name);
        let (ftx, frx) = mpsc::sync_channel::<Input>(2);
        mf_tx = Some(ftx);
        mf_encoder_handle = Some(
            std::thread::Builder::new()
                .name("mf-enc".into())
                .spawn(move || enc.run(frx, enc_tx))
                .map_err(|e| e.to_string())?,
        );
    }

    if method == ActiveCaptureMethod::Wgc && cfg.video.raise_gpu_priority_in_game {
        let _ = d3d::raise_gpu_priority();
    }

    let stop = Arc::new(AtomicBool::new(false));
    let force_key = Arc::new(AtomicBool::new(true));
    let capture = Arc::new(Mutex::new(cap_mgr));
    let latest = capture.lock().latest.clone();
    let fps = cfg.video.fps as i64;
    let cfr = cfg.video.cfr;

    let pacer = {
        let stop = stop.clone();
        let force_key = force_key.clone();
        let stats = stats.clone();
        std::thread::Builder::new()
            .name("pacer".into())
            .spawn(move || {
                let start = clock::now();
                let mut i: i64 = 0;
                let mut last_seq = 0u64;
                let mut nvenc = direct_nvenc;
                while !stop.load(Ordering::Relaxed) {
                    let pts = start + i * 10_000_000 / fps;
                    let next = start + (i + 1) * 10_000_000 / fps;
                    loop {
                        let now = clock::now();
                        if now >= pts {
                            break;
                        }
                        let left = Duration::from_nanos(((pts - now) * 100) as u64);
                        std::thread::sleep(left.saturating_sub(Duration::from_micros(800)).max(Duration::from_micros(200)));
                    }
                    i += 1;

                    let l = latest.lock().unwrap();
                    let Some(tex) = l.texture.clone() else {
                        continue;
                    };
                    let fresh = l.seq != last_seq;
                    if !cfr && !fresh {
                        continue;
                    }
                    last_seq = l.seq;
                    let content = l.content;
                    drop(l);

                    let key = force_key.swap(false, Ordering::Relaxed);
                    if let Some(nv) = nvenc.as_mut() {
                        let Some(slot) = nv.slot(Duration::from_millis(50)) else {
                            stats[2].fetch_add(1, Ordering::Relaxed);
                            continue;
                        };
                        if conv.convert(&tex, content, &pool[slot]).is_err() {
                            nv.release(slot);
                            continue;
                        }
                        if nv.encode(slot, pts, next - pts, key).is_err() {
                            stats[2].fetch_add(1, Ordering::Relaxed);
                            continue;
                        }
                        stats[0].fetch_add(1, Ordering::Relaxed);
                        if !fresh {
                            stats[1].fetch_add(1, Ordering::Relaxed);
                        }
                    } else if let Some(ftx) = &mf_tx {
                        let idx = i as usize % pool.len();
                        if conv.convert(&tex, content, &pool[idx]).is_err() {
                            continue;
                        }
                        let input = Input {
                            texture: pool[idx].texture.clone(),
                            pts,
                            duration: next - pts,
                            keyframe: key,
                        };
                        match ftx.try_send(input) {
                            Ok(()) => {
                                stats[0].fetch_add(1, Ordering::Relaxed);
                                if !fresh {
                                    stats[1].fetch_add(1, Ordering::Relaxed);
                                }
                            }
                            Err(mpsc::TrySendError::Full(_)) => {
                                stats[2].fetch_add(1, Ordering::Relaxed);
                            }
                            Err(_) => break,
                        }
                    }
                }
                drop(nvenc);
                drop(mf_tx);
            })
            .map_err(|e| e.to_string())?
    };

    // Start event-driven WASAPI audio tracks (up to 6).
    let mut audio_caps = Vec::new();
    let mut audio_ctls = Vec::new();
    let mut audio_specs = Vec::new();
    for (cfg_idx, mut tcfg) in cfg.audio.tracks.iter().take(6).cloned().enumerate() {
        if (cfg.audio.mic_muted && tcfg.source == amberplay_core::config::AudioSourceKind::DefaultInput)
            || (tcfg.is_ptt_controlled && !ptt_active)
        {
            tcfg.muted = true;
        }
        let (atx, arx) = mpsc::channel::<AacFrame>();
        if let Ok(cap) = AudioCapture::start(tcfg.clone(), atx) {
            // Use the actual compacted MP4 track index so a failed track never shifts indices.
            let stream_idx = audio_specs.len();
            audio_ctls.push((cfg_idx, cap.control.clone()));
            audio_caps.push(cap);
            audio_specs.push(TrackSpec {
                kind: TrackKind::Audio {
                    rate: audio::RATE,
                    channels: audio::CHANNELS,
                    asc: aac::audio_specific_config(audio::RATE, audio::CHANNELS as u8)
                        .unwrap_or([0x11, 0x90])
                        .to_vec(),
                    bitrate: audio::AAC_BYTES_PER_SECOND * 8,
                },
                name: tcfg.name,
            });
            let fwd = int_tx.clone();
            std::thread::Builder::new()
                .name(format!("aud-fwd-{stream_idx}"))
                .spawn(move || {
                    while let Ok(f) = arx.recv() {
                        if fwd.send(InternalMsg::Audio(stream_idx, f)).is_err() {
                            break;
                        }
                    }
                })
                .ok();
        }
    }

    Ok(LivePipeline {
        stop,
        force_key,
        capture,
        pacer: Some(pacer),
        mf_encoder: mf_encoder_handle,
        audio_caps,
        audio_ctls,
        encoder_name,
        size: (w, h),
        codec,
        color,
        audio_specs,
    })
}

fn trim_working_set() {
    use windows::Win32::System::Threading::{GetCurrentProcess, SetProcessWorkingSetSize};
    unsafe {
        let _ = SetProcessWorkingSetSize(GetCurrentProcess(), usize::MAX, usize::MAX);
    }
}

fn run_engine(
    mut cfg: Config,
    cmd_rx: CbReceiver<EngineCommand>,
    ev_tx: CbSender<EngineEvent>,
    status: Arc<Mutex<EngineStatus>>,
) {
    unsafe {
        let _ = CoInitializeEx(None, COINIT_MULTITHREADED);
    }
    // Lazy-init GPU only when recording/replay actually starts so idle tray RAM
    // does not load the entire NVIDIA dGPU driver stack (nvgpucomp64/nvwgf2umx).
    let mut gpu: Option<Gpu> = None;
    {
        let mut s = status.lock();
        s.gpu_name = "Standby (lazy init)".into();
        s.mic_muted = cfg.audio.mic_muted;
    }

    let (fg_watcher, fg_dirty) = ForegroundWatcher::spawn();
    let initial_method = match cfg.video.capture_mode {
        CaptureMode::ForceWgc | CaptureMode::SpecificWindow => ActiveCaptureMethod::Wgc,
        CaptureMode::ForceDxgi => ActiveCaptureMethod::Dxgi,
        CaptureMode::Auto => detector::classify_window(&fg_watcher.snapshot(), &cfg.video.auto_switch).0,
    };
    let mut sm = SwitchStateMachine::new(initial_method);
    let mut last_fg_poll = Instant::now();
    let mut ptt_active = false;
    let mut pipeline: Option<LivePipeline> = None;
    let mut ring: Option<Ring> = None;
    let mut recording: Option<ActiveRecording> = None;
    let mut video_state: Option<VideoState> = None;
    let stats: Arc<[AtomicU64; 3]> = Arc::new([AtomicU64::new(0), AtomicU64::new(0), AtomicU64::new(0)]);
    let (int_tx, int_rx) = mpsc::channel::<InternalMsg>();

    let make_specs = |vs: &VideoState, p: &LivePipeline| -> Vec<TrackSpec> {
        let mut v = vec![TrackSpec {
            kind: TrackKind::Video {
                codec: vs.codec,
                width: vs.size.0 as u16,
                height: vs.size.1 as u16,
                config: vs.config().unwrap_or_default(),
                color: p.color,
            },
            name: "Video".into(),
        }];
        v.extend(p.audio_specs.iter().cloned());
        v
    };

    let ensure_pipeline = |cfg: &Config,
                           gpu: &mut Option<Gpu>,
                           sm: &mut SwitchStateMachine,
                           ptt_active: bool,
                           pipeline: &mut Option<LivePipeline>,
                           video_state: &mut Option<VideoState>,
                           int_tx: &Sender<InternalMsg>,
                           stats: &Arc<[AtomicU64; 3]>,
                           status: &Arc<Mutex<EngineStatus>>|
     -> Result<(), String> {
        if pipeline.is_some() {
            return Ok(());
        }
        if gpu.is_none() {
            let g = Gpu::new(cfg.video.gpu_preference)
                .map_err(|e| format!("GPU init failed: {}", e.message()))?;
            status.lock().gpu_name = format!("{} ({} MB)", g.adapter_name, g.dedicated_vram_mb);
            *gpu = Some(g);
        }
        let g = gpu.as_ref().unwrap();
        let p = start_pipeline(cfg, g, sm.current(), ptt_active, int_tx, stats)?;
        let active = p.capture.lock().active_method().unwrap_or(sm.current());
        sm.force_switch(active);
        *video_state = Some(VideoState {
            codec: p.codec,
            size: p.size,
            params: Default::default(),
            seq: None,
        });
        {
            let mut s = status.lock();
            s.encoder_name = p.encoder_name.clone();
            s.active_capture = Some(active);
        }
        *pipeline = Some(p);
        Ok(())
    };

    let mut running = true;
    while running {
        // Drain commands (non-blocking).
        while let Ok(cmd) = cmd_rx.try_recv() {
            match cmd {
                EngineCommand::Shutdown => {
                    running = false;
                }
                EngineCommand::UpdateConfig(new_cfg) => {
                    cfg = *new_cfg;
                    cfg.sanitize();
                    status.lock().mic_muted = cfg.audio.mic_muted;
                }
                EngineCommand::SetMicMuted(muted) => {
                    cfg.audio.mic_muted = muted;
                    status.lock().mic_muted = muted;
                    if let Some(p) = &pipeline {
                        for (cfg_idx, c) in &p.audio_ctls {
                            if let Some(t) = cfg.audio.tracks.get(*cfg_idx) {
                                if t.source == amberplay_core::config::AudioSourceKind::DefaultInput {
                                    let effective = muted || t.muted || (t.is_ptt_controlled && !ptt_active);
                                    c.set_muted(effective);
                                }
                            }
                        }
                    }
                }
                EngineCommand::SetPttActive(active) => {
                    ptt_active = active;
                    if let Some(p) = &pipeline {
                        for (cfg_idx, c) in &p.audio_ctls {
                            if let Some(t) = cfg.audio.tracks.get(*cfg_idx) {
                                if t.is_ptt_controlled {
                                    let mic_off = cfg.audio.mic_muted
                                        && t.source == amberplay_core::config::AudioSourceKind::DefaultInput;
                                    c.set_muted(t.muted || mic_off || !ptt_active);
                                }
                            }
                        }
                    }
                }
                EngineCommand::SetTrackVolume { track_index, volume } => {
                    if let Some(t) = cfg.audio.tracks.get_mut(track_index) {
                        t.volume = volume.clamp(0.0, 4.0);
                    }
                    if let Some(p) = &pipeline {
                        for (cfg_idx, c) in &p.audio_ctls {
                            if *cfg_idx == track_index {
                                c.set_volume(volume);
                            }
                        }
                    }
                }
                EngineCommand::StartReplay => {
                    if ring.is_none() {
                        if cfg.video.replay_only_on_ac_power && !detector::ac_power_connected() {
                            let _ = ev_tx.send(EngineEvent::Info("Replay skipped: running on battery".into()));
                            continue;
                        }
                        if let Err(e) = ensure_pipeline(
                            &cfg,
                            &mut gpu,
                            &mut sm,
                            ptt_active,
                            &mut pipeline,
                            &mut video_state,
                            &int_tx,
                            &stats,
                            &status,
                        ) {
                            let _ = ev_tx.send(EngineEvent::Error(e));
                            continue;
                        }
                        let streams = 1 + pipeline.as_ref().map(|p| p.audio_specs.len()).unwrap_or(0);
                        let budget = if cfg.video.replay_ram_limit_mb > 0 {
                            cfg.video.replay_ram_limit_mb as usize * 1024 * 1024
                        } else {
                            usize::MAX
                        };
                        ring = Some(Ring::new(streams, cfg.video.replay_seconds as i64 * 10_000_000, budget));
                        let _ = ev_tx.send(EngineEvent::ReplayStarted);
                    }
                }
                EngineCommand::StopReplay => {
                    if ring.take().is_some() {
                        let _ = ev_tx.send(EngineEvent::ReplayStopped);
                    }
                    if recording.is_none() {
                        if let Some(p) = pipeline.take() {
                            p.stop();
                        }
                        video_state = None;
                        gpu = None;
                        let mut s = status.lock();
                        s.active_capture = None;
                        s.gpu_name = "Standby (lazy init)".into();
                        drop(s);
                        trim_working_set();
                    }
                }
                EngineCommand::SaveReplay { seconds } => {
                    let (Some(r), Some(vs), Some(p)) = (ring.as_ref(), video_state.as_ref(), pipeline.as_ref()) else {
                        let _ = ev_tx.send(EngineEvent::Error("Replay buffer is not running".into()));
                        continue;
                    };
                    if vs.config().is_none() {
                        let _ = ev_tx.send(EngineEvent::Error("Nothing buffered yet".into()));
                        continue;
                    }
                    let secs = seconds.unwrap_or(cfg.video.replay_seconds);
                    let snap = r.snapshot(secs as i64 * 10_000_000);
                    let fg = fg_watcher.snapshot();
                    let app_name = (cfg.video.name_after_app && !fg.is_shell && !fg.exe.eq_ignore_ascii_case("explorer.exe"))
                        .then_some(fg.exe.trim_end_matches(".exe"))
                        .filter(|s| !s.is_empty());
                    let path = match reserve_output(
                        &cfg.video.replays_dir,
                        "Replay",
                        app_name,
                        cfg.video.game_subfolders,
                        "mp4",
                    ) {
                        Ok(p) => p,
                        Err(e) => {
                            let _ = ev_tx.send(EngineEvent::Error(format!("Failed to reserve replay file: {e}")));
                            continue;
                        }
                    };
                    let specs = make_specs(vs, p);
                    let frame_ticks = 10_000_000 / cfg.video.fps.max(1) as i64;
                    let tx = int_tx.clone();
                    std::thread::spawn(move || {
                        let t0 = Instant::now();
                        let dur = snap.duration_ticks() as f64 / 1e7;
                        let res = write_replay_mp4(&path, specs, &snap, frame_ticks)
                            .map(|bytes| (path.clone(), dur, bytes, t0.elapsed().as_millis()))
                            .map_err(|e| format!("{}: {e}", path.display()));
                        let _ = tx.send(InternalMsg::Saved(res));
                    });
                    if cfg.video.restart_replay_on_save {
                        if let Some(r) = ring.as_mut() {
                            r.clear();
                        }
                    }
                }
                EngineCommand::StartRecording { output } => {
                    if recording.is_some() {
                        continue;
                    }
                    if let Err(e) = ensure_pipeline(
                        &cfg,
                        &mut gpu,
                        &mut sm,
                        ptt_active,
                        &mut pipeline,
                        &mut video_state,
                        &int_tx,
                        &stats,
                        &status,
                    ) {
                        let _ = ev_tx.send(EngineEvent::Error(e));
                        continue;
                    }
                    let path = match output {
                        Some(p) => p,
                        None => {
                            let fg = fg_watcher.snapshot();
                            let app_name = (cfg.video.name_after_app && !fg.is_shell && !fg.exe.eq_ignore_ascii_case("explorer.exe"))
                                .then_some(fg.exe.trim_end_matches(".exe"))
                                .filter(|s| !s.is_empty());
                            match reserve_output(
                                &cfg.video.recordings_dir,
                                "Recording",
                                app_name,
                                cfg.video.game_subfolders,
                                "mp4",
                            ) {
                                Ok(p) => p,
                                Err(e) => {
                                    let _ = ev_tx.send(EngineEvent::Error(format!("Failed to reserve output: {e}")));
                                    continue;
                                }
                            }
                        }
                    };
                    let (Some(vs), Some(p)) = (video_state.as_ref(), pipeline.as_ref()) else {
                        continue;
                    };
                    p.force_key.store(true, Ordering::Relaxed);
                    match ActiveRecording::new(path.clone(), make_specs(vs, p), cfg.video.fps, cfg.video.fragmented_mp4) {
                        Ok(rec) => {
                            recording = Some(rec);
                            let _ = ev_tx.send(EngineEvent::RecordingStarted(path));
                        }
                        Err(e) => {
                            let _ = ev_tx.send(EngineEvent::Error(format!("Failed to start recording: {e}")));
                        }
                    }
                }
                EngineCommand::StopRecording => {
                    if let Some(rec) = recording.take() {
                        let frame_ticks = 10_000_000 / cfg.video.fps.max(1) as i64;
                        let vcfg = video_state.as_ref().and_then(|v| v.config());
                        match rec.finish(vcfg, frame_ticks) {
                            Ok((path, duration_secs, bytes)) => {
                                let _ = ev_tx.send(EngineEvent::RecordingSaved { path, duration_secs, bytes });
                            }
                            Err(e) => {
                                let _ = ev_tx.send(EngineEvent::Error(format!("Recording finish failed: {e}")));
                            }
                        }
                    }
                    if ring.is_none() {
                        if let Some(p) = pipeline.take() {
                            p.stop();
                        }
                        video_state = None;
                        gpu = None;
                        let mut s = status.lock();
                        s.active_capture = None;
                        s.gpu_name = "Standby (lazy init)".into();
                        drop(s);
                        trim_working_set();
                    }
                }
                EngineCommand::TogglePause => {
                    if let Some(rec) = recording.as_mut() {
                        if rec.timer.is_paused() {
                            rec.timer.resume();
                            if let Some(p) = &pipeline {
                                p.force_key.store(true, Ordering::Relaxed);
                            }
                            let _ = ev_tx.send(EngineEvent::RecordingResumed);
                        } else {
                            rec.timer.pause();
                            let _ = ev_tx.send(EngineEvent::RecordingPaused);
                        }
                    }
                }
                EngineCommand::TakeScreenshot { mode, output } => {
                    let ext = match cfg.image.format {
                        ImageFormat::Png => "png",
                        ImageFormat::Jpg => "jpg",
                        ImageFormat::Webp => "webp",
                    };
                    let path = match output {
                        Some(p) => p,
                        None => {
                            let fg = fg_watcher.snapshot();
                            let app = (!fg.is_shell && !fg.exe.eq_ignore_ascii_case("explorer.exe") && !fg.exe.is_empty())
                                .then_some(fg.exe.trim_end_matches(".exe"));
                            match reserve_output(
                                &cfg.image.screenshots_dir,
                                "Screenshot",
                                app,
                                cfg.image.game_subfolders,
                                ext,
                            ) {
                                Ok(p) => p,
                                Err(e) => {
                                    let _ = ev_tx.send(EngineEvent::Error(format!("Screenshot path error: {e}")));
                                    continue;
                                }
                            }
                        }
                    };
                    let live_ref = pipeline.as_ref().zip(gpu.as_ref()).map(|(p, g)| {
                        let lat = p.capture.lock().latest.clone();
                        (g, lat)
                    });
                    let res = match live_ref {
                        Some((g, lat)) => screenshot::capture_and_save(mode, &cfg.image, Some((g, &lat)), &path),
                        None => screenshot::capture_and_save(mode, &cfg.image, None, &path),
                    };
                    match res {
                        Ok(copied_clipboard) => {
                            let _ = ev_tx.send(EngineEvent::ScreenshotSaved { path, copied_clipboard });
                        }
                        Err(e) => {
                            let _ = std::fs::remove_file(&path);
                            let _ = ev_tx.send(EngineEvent::Error(format!("Screenshot failed: {e}")));
                        }
                    }
                }
            }
        }

        // Drain encoded video/audio frames.
        while let Ok(msg) = int_rx.try_recv() {
            match msg {
                InternalMsg::Video(enc) => {
                    if let Some(vs) = video_state.as_mut() {
                        if let Some((data, key)) = vs.sample(&enc) {
                            let vcfg = vs.config();
                            if let Some(r) = ring.as_mut() {
                                r.push(0, Packet { pts: enc.pts, key, data: Arc::from(data.as_slice()) });
                            }
                            if let Some(rec) = recording.as_mut() {
                                if let Err(e) = rec.write(0, enc.pts, &data, key, vcfg.as_deref()) {
                                    let _ = ev_tx.send(EngineEvent::Error(format!("Recording write error: {e}")));
                                    recording = None;
                                }
                            }
                        }
                    }
                }
                InternalMsg::Audio(i, frame) => {
                    if let Some(r) = ring.as_mut() {
                        r.push(i + 1, Packet { pts: frame.pts, key: true, data: Arc::from(frame.data.as_slice()) });
                    }
                    if let Some(rec) = recording.as_mut() {
                        let _ = rec.write(i + 1, frame.pts, &frame.data, true, None);
                    }
                }
                InternalMsg::Saved(res) => match res {
                    Ok((path, duration_secs, bytes, save_ms)) => {
                        let _ = ev_tx.send(EngineEvent::ReplaySaved { path, duration_secs, bytes, save_ms });
                    }
                    Err(e) => {
                        let _ = ev_tx.send(EngineEvent::Error(format!("Replay save failed: {e}")));
                    }
                },
            }
        }

        // Auto-Switch Capture evaluation (only while actively capturing).
        if let Some(p) = pipeline.as_ref() {
            let access_lost = p.capture.lock().dxgi_access_lost.swap(false, Ordering::AcqRel);
            if access_lost {
                let from = sm.current();
                if from == ActiveCaptureMethod::Dxgi {
                    sm.force_switch(ActiveCaptureMethod::Wgc);
                    if let Ok(()) = p.capture.lock().switch_to(ActiveCaptureMethod::Wgc) {
                        if cfg.video.raise_gpu_priority_in_game {
                            let _ = d3d::raise_gpu_priority();
                        }
                        let mut s = status.lock();
                        s.active_capture = Some(ActiveCaptureMethod::Wgc);
                        s.capture_switches += 1;
                        drop(s);
                        let _ = ev_tx.send(EngineEvent::CaptureMethodSwitched {
                            from,
                            to: ActiveCaptureMethod::Wgc,
                            reason: "DXGI_ERROR_ACCESS_LOST (instant failover)".into(),
                        });
                    }
                }
            } else {
                let _ = fg_dirty.swap(false, Ordering::AcqRel);
                // Re-inspect every 250 ms while actively capturing in Auto mode so
                // windowed <-> fullscreen toggles on the SAME window (e.g. emulator F11/Alt+Enter,
                // where EVENT_SYSTEM_FOREGROUND does not fire) still trigger DXGI <-> WGC.
                let snap = if cfg.video.capture_mode == CaptureMode::Auto
                    && last_fg_poll.elapsed() >= Duration::from_millis(250)
                {
                    last_fg_poll = Instant::now();
                    detector::inspect_foreground()
                } else {
                    fg_watcher.snapshot()
                };
                let from = sm.current();
                if let Some((to, reason)) = sm.evaluate(cfg.video.capture_mode, &snap, &cfg.video.auto_switch, Instant::now()) {
                    if let Ok(()) = p.capture.lock().switch_to(to) {
                        if to == ActiveCaptureMethod::Wgc && cfg.video.raise_gpu_priority_in_game {
                            let _ = d3d::raise_gpu_priority();
                        }
                        let mut s = status.lock();
                        s.active_capture = Some(to);
                        s.capture_switches += 1;
                        drop(s);
                        let _ = ev_tx.send(EngineEvent::CaptureMethodSwitched { from, to, reason });
                    }
                }
            }
        }

        // Publish live status snapshot.
        {
            let mut s = status.lock();
            s.recording = recording.is_some();
            s.recording_paused = recording.as_ref().is_some_and(|r| r.timer.is_paused());
            s.recording_elapsed = recording.as_ref().map(|r| r.timer.elapsed()).unwrap_or_default();
            s.replay_running = ring.is_some();
            s.replay_buffered_secs = ring.as_ref().map(|r| r.held_ticks() as f64 / 1e7).unwrap_or(0.0);
            s.replay_buffer_bytes = ring.as_ref().map(|r| r.bytes()).unwrap_or(0);
            s.frames_encoded = stats[0].load(Ordering::Relaxed);
            s.frames_repeated = stats[1].load(Ordering::Relaxed);
            s.frames_dropped = stats[2].load(Ordering::Relaxed);
        }

        // Sleep longer when completely idle (no active pipeline) to save CPU.
        let wait = if pipeline.is_some() { Duration::from_millis(8) } else { Duration::from_millis(100) };
        std::thread::sleep(wait);
    }

    // Graceful shutdown: finalize active recording & stop pipeline.
    if let Some(rec) = recording.take() {
        let frame_ticks = 10_000_000 / cfg.video.fps.max(1) as i64;
        let vcfg = video_state.as_ref().and_then(|v| v.config());
        if let Ok((path, duration_secs, bytes)) = rec.finish(vcfg, frame_ticks) {
            let _ = ev_tx.send(EngineEvent::RecordingSaved { path, duration_secs, bytes });
        }
    }
    if let Some(p) = pipeline.take() {
        p.stop();
    }
    drop(gpu);
}
