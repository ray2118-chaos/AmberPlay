//! AmberPlay-RS native capture, encoding, audio, replay buffer, screenshot, and muxing engine.
//!
//! Core bitstream/muxer/ring modules derive from r3clusionn/rbuf (MIT license).
//! Uses only sanctioned Windows capture & encoding paths (WGC, DXGI Desktop Duplication,
//! direct nvEncodeAPI64.dll for NVENC, and Media Foundation hardware fallback).

pub mod aac;
pub mod av1;
pub mod bits;
pub mod mp4;
pub mod nal;
pub mod ring;
pub mod win;
