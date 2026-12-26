//! AmberPlay native capture, encoding, audio, replay buffer, screenshot, and muxing engine.
//!
//! Built on native Windows APIs: Windows.Graphics.Capture (WGC), DXGI Desktop Duplication,
//! direct `nvEncodeAPI64.dll` for NVENC (with Media Foundation hardware fallback), WASAPI audio,
//! and custom MP4 / crash-safe fragmented MP4 writers.

pub mod aac;
pub mod av1;
pub mod bits;
pub mod mp4;
pub mod nal;
pub mod ring;
pub mod win;
