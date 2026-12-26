# AmberPlay

A lightweight ShadowPlay / GPU Screen Recorder alternative for Windows 10/11, written in Rust.

## Features

- **Low-overhead GPU capture**: automatically uses **DXGI Desktop Duplication** on the desktop and switches to **Windows Graphics Capture (WGC)** for fullscreen games (plus manual DXGI, WGC, and Specific Window modes).
- **Hardware encoding**: direct **NVENC** (H.264 / HEVC, VBR / CBR / CQP, presets P1–P7, BT.709 / BT.601, limited / full range) with Media Foundation fallback.
- **Recording & Instant Replay**: crash-safe fragmented MP4 output, configurable replay buffer length and RAM cap, and quick save shortcuts (1m, 10m, or configured length).
- **Multi-track audio**: up to 6 independent WASAPI tracks (desktop audio, microphone, and per-app capture) with volume, mute, and global **Push-to-Talk**.
- **Minimal overlay & tools**: borderless overlay with smooth icon animations, dark theme-accented tray menu, click-through HUD indicator, sharp theme-bordered webcam PiP (any corner, resizable), and interactive region screenshots.
- **Near-zero idle footprint**: lazy GPU initialization, skips rendering completely when hidden, and supports starting minimized with Windows.

## Default Shortcuts

| Action | Shortcut |
| --- | --- |
| Show / Hide Overlay | `Alt+Z` |
| Start / Stop Recording | `Alt+F9` |
| Pause / Resume Recording | `Alt+F7` |
| Instant Replay On / Off | `Alt+Shift+F10` |
| Save Instant Replay | `Alt+F10` |
| Save Last 1 min / 10 min | `Alt+F11` / `Alt+F12` |
| Screenshot (Full / Region) | `Alt+F1` / `Alt+Shift+F1` |
| Mute Microphone | `Ctrl+Alt+M` |

Default output folders: `Videos\AmberPlay\{Recordings, Replays, Screenshots}`.

## Build on Windows

Requirements: Windows 10/11 (x64) and [Rust](https://rustup.rs/) (stable).

```powershell
cargo test -p amberplay-core
cargo build --release --bin amberplay
```

Output: `target\release\amberplay.exe`

*(Pushing a version tag like `v1.0.0` or running the **Release AmberPlay** workflow manually in the **Actions** tab builds both `amberplay.exe` and the Inno Setup installer automatically.)*

## Credits

- **GPU Screen Recorder** (`dec05eba`) — UI/UX design inspiration and reference icons
- **RunItBack** — overlay layout and notification reference
- **rbuf** — Windows capture and replay buffer architecture reference

## License

GPL-3.0-only — see [LICENSE](LICENSE).
