# AmberPlay

Lightweight native Windows screen recorder, instant replay, and screenshot overlay written in **Rust**.

## Features
- **Auto-switching GPU capture**: uses DXGI Desktop Duplication on desktop and hot-swaps to Windows Graphics Capture (WGC) for fullscreen games (plus manual DXGI / WGC / Specific Window modes).
- **Hardware encoding**: direct NVENC (H.264 / HEVC, VBR / CBR / CQP, P1–P7, BT.709 / BT.601, limited / full range) with Media Foundation fallback.
- **Crash-safe recordings & Instant Replay**: fragmented MP4 flushing with configurable replay buffer length and RAM cap.
- **Up to 6 audio tracks**: desktop audio, microphone, and per-app WASAPI capture with mute, volume, and global **Push-to-Talk**.
- **Low-footprint overlay & tray**: skips rendering while hidden, lazy GPU initialization, dark theme-accented tray menu, click-through HUD indicator, sharp theme-bordered webcam PiP (any corner, resizable), and interactive region screenshots.

## Default Shortcuts
| Action | Shortcut |
| --- | --- |
| Show / Hide Overlay | `Alt+Z` |
| Start / Stop Recording | `Alt+F9` |
| Pause / Resume | `Alt+F7` |
| Toggle Instant Replay | `Alt+Shift+F10` |
| Save Instant Replay | `Alt+F10` |
| Save last 1 min / 10 min | `Alt+F11` / `Alt+F12` |
| Screenshot (Full / Region) | `Alt+F1` / `Alt+Shift+F1` |
| Mute Microphone | `Ctrl+Alt+M` |

Default output folder: `Videos\AmberPlay\{Recordings, Replays, Screenshots}`.

## Build from Source
Requirements: Windows 10/11 (x64) and [Rust](https://rustup.rs/) (stable).

```powershell
cargo test -p amberplay-core
cargo build --release --bin amberplay
```

The built binary is written to `target\release\amberplay.exe`.

## Building the Installer
Pushing a tag like `v2.0.0` triggers `.github/workflows/release.yml`, which builds `amberplay.exe`, packages `AmberPlay-Setup-<version>.exe` via Inno Setup (`installer/amberplay.iss`), and publishes a GitHub Release automatically.

## License
GPL-3.0-only — see [LICENSE](LICENSE).
