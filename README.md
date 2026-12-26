# AmberPlay

A lightweight ShadowPlay / GPU Screen Recorder alternative for Windows 10/11, written in Rust.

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

