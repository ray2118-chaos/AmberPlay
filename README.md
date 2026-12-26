# AmberPlay

A lightweight native Windows screen recorder, instant replay, and screenshot overlay written in Rust. Features DXGI / WGC auto-switching capture, NVENC hardware encoding, crash-safe MP4 recordings, up to 6 audio tracks with Push-to-Talk, a click-through HUD, webcam PiP, and a dark theme-accented overlay.

## Build on Windows

Requirements: Windows 10/11 (x64) and [Rust](https://rustup.rs/) (stable).

```powershell
cargo build --release --bin amberplay
```

Output: `target\release\amberplay.exe`

*(Push a tag like `v1.0.0` to trigger `.github/workflows/release.yml` and automatically build the Inno Setup installer on GitHub.)*

## Credits

- **GPU Screen Recorder** (dec05eba) — UI/UX design inspiration and reference icons
- **RunItBack** — overlay layout and notification reference
- **rbuf** — Windows capture and replay buffer architecture reference

## Tags

`shadowplay` · `gpu-screen-recorder` · `gpu-screen-recorder-windows` · `screen-recorder` · `instant-replay` · `nvenc` · `windows-graphics-capture` · `dxgi` · `rust` · `windows`

## License

GPL-3.0-only — see [LICENSE](LICENSE).
