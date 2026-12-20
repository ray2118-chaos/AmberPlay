# AmberPlay

A lightweight Windows screen recorder, instant-replay buffer, screenshot tool, and in-game overlay built with Direct3D 11, Dear ImGui, and hardware video encoding.

## Features
- **Display & Window Capture**: Full monitor (`DXGI` Desktop Duplication) or specific window (`Windows.Graphics.Capture`)
- **Hardware Encoding**: `NVENC`, `AMF`, and `Intel Quick Sync` (`HEVC`, `H.264`, `AV1`, `VP9`) with `VBR`, `CBR`, and `CQP`
- **Containers & Audio**: `MP4`, `MKV`, `MOV`, `WebM`, `MPEG-TS`; up to **6 separate audio tracks** (System Audio, Microphones, and per-app Windows Process Loopback) in `AAC`, `Opus`, `FLAC`, `MP3`, or `PCM`
- **Instant Replay & Auto-Segment**: RAM replay buffer with configurable length (1–20 min) and time/size auto-segmentation
- **Screenshots & Gallery**: Fullscreen or interactive region sniper (`PNG`, `JPG`, `BMP`, clipboard copy) with a built-in media player
- **Overlay & Tray**: Customizable HUD (`12–56 px`), live webcam PiP, global hotkeys & Push-to-Talk (`Mouse3/4/5` supported), and dark system tray menu

## Build (Windows)
1. Run `setup_ffmpeg.bat` to download FFmpeg shared dev libraries into `external/ffmpeg/`.
2. Configure and build in Release mode:
   ```powershell
   cmake -B build -S .
   cmake --build build --config Release --target overlay
   ```
3. Optional installer: compile `installer/AmberPlay.iss` with Inno Setup 6.

Output binary: `build/imgui-overlay-win32-dx11/imgui-overlay/Release/AmberPlay.exe` (saves captures to `%USERPROFILE%\Videos\AmberPlay`, settings to `%APPDATA%\AmberPlay\settings.ini`).

## Credits & References
- **[gpu-screen-recorder](https://git.dec05eba.com/gpu-screen-recorder/)** by dec05eba / SeenkaMedia — original project reference and architecture inspiration
- **[Dear ImGui](https://github.com/ocornut/imgui)** — overlay UI framework
- **[FFmpeg](https://ffmpeg.org/)** ([BtbN Windows builds](https://github.com/BtbN/FFmpeg-Builds)) — media encoding, decoding, resampling, and muxing
- **[stb](https://github.com/nothings/stb)** — image writing (`stb_image_write`)
