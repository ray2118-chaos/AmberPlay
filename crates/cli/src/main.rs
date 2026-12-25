//! Phase 1 verification & benchmark CLI for AmberPlay-RS native engine.

use std::path::PathBuf;
use std::time::{Duration, Instant};

use amberplay_core::config::{
    CaptureMode, Config, GpuPreference, ImageFormat, VideoCodec,
};
use amberplay_core::{EngineCommand, ScreenshotMode};
use amberplay_engine::win::{audio, d3d, detector, encoder, engine::Engine, nvenc};

fn main() {
    detector::enable_dpi_awareness();
    let args: Vec<String> = std::env::args().skip(1).collect();
    let cmd = args.first().map(String::as_str).unwrap_or("encoders");
    match cmd {
        "encoders" => cmd_encoders(),
        "list" => cmd_list(),
        "record" => cmd_record(&args[1..]),
        "replay" => cmd_replay(&args[1..]),
        "screenshot" => cmd_screenshot(&args[1..]),
        _ => {
            eprintln!(
                "Usage:\n  amberplay-cli encoders\n  amberplay-cli list\n  amberplay-cli record [--secs N] [--mode auto|wgc|dxgi] [--codec h264|hevc] [--gpu auto|nvidia|amd] [--fmp4 true|false] [--out FILE]\n  amberplay-cli replay [--secs N] [--save-last N] [--mode auto|wgc|dxgi]\n  amberplay-cli screenshot [--format png|jpg|webp] [--out FILE]"
            );
        }
    }
}

fn flag<'a>(args: &'a [String], name: &str) -> Option<&'a str> {
    let pos = args.iter().position(|a| a == name)?;
    args.get(pos + 1).map(String::as_str)
}

fn parse_mode(s: &str) -> CaptureMode {
    match s {
        "wgc" => CaptureMode::ForceWgc,
        "dxgi" => CaptureMode::ForceDxgi,
        _ => CaptureMode::Auto,
    }
}

fn parse_gpu(s: &str) -> GpuPreference {
    match s {
        "nvidia" => GpuPreference::Nvidia,
        "amd" => GpuPreference::Amd,
        "intel" => GpuPreference::Intel,
        _ => GpuPreference::Auto,
    }
}

fn parse_codec(s: &str) -> VideoCodec {
    match s {
        "hevc" => VideoCodec::Hevc,
        "av1" => VideoCodec::Av1,
        _ => VideoCodec::H264,
    }
}

fn cmd_encoders() {
    println!("=== DXGI Adapters ===");
    match d3d::adapters() {
        Ok(list) => {
            let best = d3d::select_adapter_index(&list, GpuPreference::Auto);
            for a in &list {
                let mark = if Some(a.index) == best { " [AUTO SELECTED]" } else { "" };
                println!(
                    "  gpu {}: {} | {} | {} MB VRAM{}",
                    a.index,
                    a.vendor_name(),
                    a.name,
                    a.dedicated_vram_mb,
                    mark
                );
            }
        }
        Err(e) => println!("  error: {}", e.message()),
    }
    println!("\n=== Direct NVENC SDK ===");
    match nvenc::max_supported_api_version() {
        Ok((maj, min)) => println!("  nvEncodeAPI64.dll max API version: {maj}.{min}"),
        Err(e) => println!("  unavailable: {e}"),
    }
    println!("\n=== Media Foundation Hardware Encoders ===");
    for e in encoder::list() {
        println!("  {:?}: {}", e.codec, e.name);
    }
}

fn cmd_list() {
    println!("=== Monitors ===");
    for (i, m) in detector::monitors().iter().enumerate() {
        println!(
            "  monitor {}: {}x{} at ({},{}) {} {}",
            i,
            m.rect.2,
            m.rect.3,
            m.rect.0,
            m.rect.1,
            if m.primary { "[primary]" } else { "" },
            m.name
        );
    }
    println!("\n=== Running Audio Apps ===");
    for (pid, name) in audio::list_audio_apps() {
        println!("  pid {pid}: {name}");
    }
    println!("\n=== Foreground ===");
    let fg = detector::inspect_foreground();
    let cfg = Config::default();
    let (method, reason) = detector::classify_window(&fg, &cfg.video.auto_switch);
    println!("  exe={} covers_monitor={} -> {:?} ({reason})", fg.exe, fg.covers_monitor, method);
}

fn drain_events(engine: &Engine) {
    while let Ok(ev) = engine.events.try_recv() {
        println!("[event] {ev:?}");
    }
}

fn cmd_record(args: &[String]) {
    let secs: u64 = flag(args, "--secs").and_then(|s| s.parse().ok()).unwrap_or(5);
    let mut cfg = Config::default();
    cfg.video.capture_mode = parse_mode(flag(args, "--mode").unwrap_or("auto"));
    cfg.video.gpu_preference = parse_gpu(flag(args, "--gpu").unwrap_or("auto"));
    cfg.video.codec = parse_codec(flag(args, "--codec").unwrap_or("h264"));
    if let Some(f) = flag(args, "--fmp4") {
        cfg.video.fragmented_mp4 = f != "false" && f != "0";
    }
    let out = flag(args, "--out").map(PathBuf::from);
    let engine = Engine::spawn(cfg);
    engine.send(EngineCommand::StartRecording { output: out });
    let start = Instant::now();
    let mut last_print = Instant::now();
    while start.elapsed() < Duration::from_secs(secs) {
        drain_events(&engine);
        if last_print.elapsed() >= Duration::from_secs(1) {
            let st = engine.status();
            println!(
                "[status] {:?} | {} | enc={} rep={} drop={} switches={}",
                st.active_capture, st.encoder_name, st.frames_encoded, st.frames_repeated, st.frames_dropped, st.capture_switches
            );
            last_print = Instant::now();
        }
        std::thread::sleep(Duration::from_millis(50));
    }
    engine.send(EngineCommand::StopRecording);
    std::thread::sleep(Duration::from_millis(400));
    drain_events(&engine);
    engine.shutdown();
}

fn cmd_replay(args: &[String]) {
    let secs: u64 = flag(args, "--secs").and_then(|s| s.parse().ok()).unwrap_or(6);
    let save_last: u32 = flag(args, "--save-last").and_then(|s| s.parse().ok()).unwrap_or(4);
    let mut cfg = Config::default();
    cfg.video.capture_mode = parse_mode(flag(args, "--mode").unwrap_or("auto"));
    cfg.video.replay_seconds = secs as u32;
    let engine = Engine::spawn(cfg);
    engine.send(EngineCommand::StartReplay);
    let start = Instant::now();
    while start.elapsed() < Duration::from_secs(secs) {
        drain_events(&engine);
        std::thread::sleep(Duration::from_millis(100));
    }
    let st = engine.status();
    println!(
        "[buffer] {:.1}s buffered, {:.2} MB, {:?}, {}",
        st.replay_buffered_secs,
        st.replay_buffer_bytes as f64 / (1024.0 * 1024.0),
        st.active_capture,
        st.encoder_name
    );
    engine.send(EngineCommand::SaveReplay { seconds: Some(save_last) });
    std::thread::sleep(Duration::from_millis(1000));
    drain_events(&engine);
    engine.send(EngineCommand::StopReplay);
    engine.shutdown();
}

fn cmd_screenshot(args: &[String]) {
    let mut cfg = Config::default();
    cfg.image.format = match flag(args, "--format").unwrap_or("png") {
        "jpg" | "jpeg" => ImageFormat::Jpg,
        "webp" => ImageFormat::Webp,
        _ => ImageFormat::Png,
    };
    let out = flag(args, "--out").map(PathBuf::from);
    let engine = Engine::spawn(cfg);
    engine.send(EngineCommand::TakeScreenshot { mode: ScreenshotMode::Monitor, output: out });
    std::thread::sleep(Duration::from_millis(800));
    drain_events(&engine);
    engine.shutdown();
}
