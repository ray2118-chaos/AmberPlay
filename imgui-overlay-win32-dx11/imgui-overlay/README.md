# Red Edition In-Game Overlay — Dear ImGui Port

A **1:1 C++ / Dear ImGui port** of `amber_gui.html` — the "Red Edition"
NVIDIA-style game-recorder overlay. Every view, widget, colour, icon, animation
and behaviour of the original HTML/CSS/JS is reproduced — no assets, no images:
all icons are redrawn procedurally with `ImDrawList` primitives and the exact
Inter type family is rasterised from the bundled TTFs.

| | |
|---|---|
| Backend | **Win32 + DirectX 11** (vendored Dear ImGui v1.93.0) |
| Language | C++17, no external dependencies beyond imgui + D3D11 |
| Window | Launches **borderless fullscreen** on the primary monitor |
| Hotkeys | `Alt+Z` toggle overlay · `Alt+Enter` fullscreen ⇄ window · `Esc` back / hide |
| DPI | Per-Monitor-V2 aware; fonts re-rasterise on DPI change |

---

## Module layout (built for reuse)

The project is split so you can lift pieces straight into your own screen
recorder:

```
src/
├── ovui/                      REUSABLE UI TOOLKIT — no overlay logic inside
│   ├── ovui.h                 umbrella header
│   ├── Theme.h                red/blue/green palettes, every hex from the HTML
│   ├── Fonts.h/.cpp           Inter 4 weights + Roboto Mono loader
│   ├── Anim.h                 CSS easings, 150 ms hover fades
│   ├── Widgets.h/.cpp         FlatBtn, TickSlider, PlayerSlider, Select,
│   │                          OnOffToggle, ValueBox, CrispBorder, text utils
│   └── Icons.h/.cpp           ~35 procedural vector icons (mic, replay,
│                              clapperboard, trash, speaker, gear, ...)
│
├── overlay/                   THE OVERLAY APP (reference integration)
│   ├── OverlayConfig.h        state structs — the surface a recorder drives
│   ├── OverlayApp.h           public API + IOverlayHost command interface
│   ├── OverlayApp.cpp         lifecycle, frame, hotkeys, capture-flow state
│   ├── OverlayNotification.cpp  2-stage slide-in banner (reusable)
│   ├── OverlayHud.cpp         corner status-tile HUD widget (reusable)
│   ├── OverlayMainView.cpp    main overlay: gallery tile, mic/cam/gear,
│   │                          record cards + slide-down sub-menus
│   ├── OverlayDropdowns.cpp   mic/camera dropdowns + <select> popup plane
│   ├── OverlayModal.cpp       modal shell + settings home/general/shortcuts/
│   │                          recordings views
│   ├── OverlayCaptureViews.cpp  HUD / audio / video-capture settings views
│   └── OverlayGalleryView.cpp gallery grid + media player modal
│
└── main_win32_dx11.cpp        PLATFORM BOOTSTRAP (swap for your own host):
                               Win32 + D3D11, fullscreen, Alt+Enter, DPI
```

CMake targets:

| target | purpose |
|---|---|
| `ovui`       | static lib — the design system. Drop into any ImGui project. |
| `overlay_app`| static lib — the overlay application, composed from `ovui` |
| `overlay`    | Win32 executable (only built on Windows) |

---

## Embedding the overlay in your recorder

The reference HTML talks to its native host through two seams, and the port
mirrors both:

**1. UI → recorder** — implement `ov::IOverlayHost` (1:1 with
`window.NativeBridge.send(action, payload)` in the HTML). Every method is a
no-op by default, so the UI also runs standalone:

```cpp
struct RecorderHost : ov::IOverlayHost
{
    void ToggleRecording(bool active) override {
        // start/stop your capture pipeline here
    }
    void SetVideoConfig(const ov::VideoConfig& cfg) override { ... }
    void SetHudConfig(const ov::HudConfig& cfg) override      { ... }
    // ... SetTheme, SetGeneralPref, SetAudioConfig, SaveInstantReplay,
    //     CaptureScreenshot, BrowseFolder, OpenMediaModal, ...
};

RecorderHost host;
ov::OverlayApp app;
app.Init(dpiScale, &host, "assets/fonts");
```

**2. recorder → UI** — drive the UI from your capture thread with the same
calls the HTML exposes as `window.OverlayAPI.*`:

```cpp
app.SetRecording(true);                       // "Recording has started" banner
app.SetRecordingTime(seconds);                // live 00:00:14 counter
app.SetInstantReplay(true);
app.Notify("Clip saved", ov::NotifIcon::Replay);
app.AddGalleryClip(clip);                     // appears in the Gallery grid
app.SetMicMode(ov::MicMode::Off);
app.ApplyTheme(ov::ThemeId::Blue);
```

Everything the UI shows (record card, HUD tiles, notifications, gallery)
reads the same public state, so backend and UI never drift apart.

### Building a custom host
`main_win32_dx11.cpp` is deliberately thin: create a window, initialise
ImGui, call `app.Render(t)` once per frame. To embed the overlay **in your
recorder's own window/process**, reuse the same three calls inside your
existing loop — the app draws into the current ImGui viewport and never
touches the OS.

---

## Views

1. **Main overlay** — Gallery tile + mic/camera/settings row, three feature
   cards (Instant Replay / Record / Screenshot) with slide-down sub-menus,
   recording timer, capture feedback.
2. **Settings home** — General, Keyboard shortcuts (live rebind: "Press
   key…"), Recordings, HUD, Audio, Video capture.
3. **General** — theme colour dropdown (red/blue/green), startup & system
   toggles.
4. **HUD** — live preview box, corner + size sliders, alignment, per-tile
   indicators; the HUD widget renders at the real screen corner.
5. **Audio** — system/mic sliders, mic source, track mode (locked while
   recording, with warning).
6. **Recordings** — paths + browse (locked while recording).
7. **Video capture** — replay length + disk estimate, quality/resolution/
   format/FPS dropdowns, bitrate slider, auto-segment (time/size inputs) —
   all locked with the exact `.locked-control` dim while recording.
8. **Gallery** — filter chips, capture cards, delete, and the full media
   player modal (simulated playback, seekbar, volume/mute, prev/next,
   folder/delete).
9. **Notifications** — the authentic 2-stage slide animation (accent rect →
   black text rect, snap-open when re-triggered).

### Known deviations (deliberate)
* The HTML is `bg-transparent` (it floats over a game); the standalone demo
  draws a solid `#0e1116` "game" behind the UI instead.
* `filter: grayscale(35%)` of the locked state is approximated by the opacity
  blend only.
* Font rendering is ImGui grayscale anti-aliasing rather than the browser's
  sub-pixel AA.

---

## Build

```bat
cmake -B build -S . -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release
```

* **MSVC**: works out of the box (links `d3d11`, `dxgi`, `d3dcompiler`).
* **MinGW-w64**: also supported (adds `-municode` automatically).
* The build copies `assets/fonts` next to the executable automatically.
* The app + toolkit compile on any platform (`ovui` + `overlay_app` are pure
  C++); only the `overlay` executable needs Windows.

## Fonts & licenses

* `assets/fonts/Inter-*.ttf` — SIL Open Font License 1.1 (see
  `LICENSE-Inter.txt`).
* `assets/fonts/RobotoMono-Medium.ttf` — SIL Open Font License 1.1 (see
  `LICENSE-RobotoMono.txt`).
* Vendored Dear ImGui v1.93.0 — MIT (see `imgui/LICENSE.txt`).
