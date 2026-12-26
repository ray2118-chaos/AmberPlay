# AmberPlay

A lightweight shadowplay/gpu screen recorder alternative for Windows 10/11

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
