// ============================================================================
//  icons.h — Procedural vector replicas of every SVG icon in overlaygui.html
//  (no image assets; everything is drawn with ImDrawList primitives)
// ============================================================================
#pragma once
#include <imgui.h>

namespace ov::icons {

// ---- Shared helpers --------------------------------------------------------
// Filled ring segment (annulus piece). a0 < a1, span <= PI for convexity.
void RingSegment(ImDrawList* dl, ImVec2 c, float r0, float r1, float a0, float a1, ImU32 col);
// Stroked circular arc (butt caps, like stroke-linecap="butt"/"round" covered by other shapes)
void ArcStroke(ImDrawList* dl, ImVec2 c, float r, float a0, float a1, float thickness, ImU32 col, int segments = 24);
void Quad(ImDrawList* dl, ImVec2 a, ImVec2 b, ImVec2 c, ImVec2 d, ImU32 col);

// ---- Application icons -----------------------------------------------------
// Gallery / film-reel icon (viewBox 64x64). `slats`=the 3 diagonal white slats
// variant used by the main Gallery button. `dark` = cutout colour (button bg).
void Gallery(ImDrawList* dl, ImVec2 p, float size, ImU32 white, ImU32 dark, bool slats);

// Microphone (viewBox 24x24). slashed = "off" variant with the double slash.
// baseRect = the little rounded base bar (present except in the "Always on" dropdown icon).
void Mic(ImDrawList* dl, ImVec2 p, float size, ImU32 white, ImU32 dark, bool slashed,
         float darkSlashW = 4.0f, float whiteSlashW = 2.0f, bool baseRect = true);

// Push-to-talk mic + hotkey bracket (viewBox 28x24, used in mic dropdown)
void MicPtt(ImDrawList* dl, ImVec2 p, float size, ImU32 white);

// Cameras
void CameraMain(ImDrawList* dl, ImVec2 p, float size, ImU32 white, ImU32 dark, bool slashed);   // viewBox 32x32 (main overlay)
void CameraSmall(ImDrawList* dl, ImVec2 p, float size, ImU32 white);                             // viewBox 28x20 (dropdown)
void CameraTiny(ImDrawList* dl, ImVec2 p, float size, ImU32 white);                              // viewBox 24x24 (HUD tile / video menu)

// Settings gear (viewBox 24x24, Material-style 8 teeth)
void Gear(ImDrawList* dl, ImVec2 p, float size, ImU32 white);

// Instant Replay — dot + two C arcs + two arrowheads (viewBox 100x100)
void Replay(ImDrawList* dl, ImVec2 p, float size, ImU32 col, float stroke = 9.0f, bool hudVariant = false);

// Record — dot + near-full ring + start bubble + arrowhead
void Record100(ImDrawList* dl, ImVec2 p, float size, ImU32 col, float stroke = 9.0f); // main card
void Record64(ImDrawList* dl, ImVec2 p, float size, ImU32 col, float stroke = 6.0f);  // HUD tile + notification

// Screenshot — rounded frame + two mountains (viewBox 100x100)
void Screenshot(ImDrawList* dl, ImVec2 p, float size, ImU32 col, ImU32 dark);

// Settings-home menu icons (viewBox 24x24)
void GeneralSliders(ImDrawList* dl, ImVec2 p, float size, ImU32 white, ImU32 cutout);
void Keyboard(ImDrawList* dl, ImVec2 p, float size, ImU32 white, ImU32 cutout);
void RecordingsMenu(ImDrawList* dl, ImVec2 p, float size, ImU32 white);
void HudMenu(ImDrawList* dl, ImVec2 p, float size, ImU32 white);
void AudioBars(ImDrawList* dl, ImVec2 p, float size, ImU32 white);

// Warning triangle with exclamation (viewBox 24x24)
void WarningTriangle(ImDrawList* dl, ImVec2 p, float size, ImU32 amber, ImU32 cutout);

// HUD status tiles (drawn inside 32x32 tiles)
void TilePerf(ImDrawList* dl, ImVec2 p, float size, ImU32 accent, ImU32 dark); // bar chart
// Record/Replay/Mic/Camera tiles reuse Record64/Replay/Mic/CameraTiny.

// Small glyphs
void PlayGlyph(ImDrawList* dl, ImVec2 p, float h, ImU32 col);     // "▶"
void Magnifier(ImDrawList* dl, ImVec2 p, float size, ImU32 col);  // "🔍"
void ChevronDown(ImDrawList* dl, ImVec2 c, float size, ImU32 col, float thickness = 1.6f);

// ---- Gallery media-modal icons ---------------------------------------------
void Clapperboard(ImDrawList* dl, ImVec2 p, float size, ImU32 col, ImU32 cutout); // video type icon
void PhotoImage(ImDrawList* dl, ImVec2 p, float size, ImU32 col, ImU32 cutout);   // screenshot type icon
void FolderOpen(ImDrawList* dl, ImVec2 p, float size, ImU32 col, float thickness = 1.8f);
void Trash(ImDrawList* dl, ImVec2 p, float size, ImU32 col, float thickness = 1.8f);
void CloseX(ImDrawList* dl, ImVec2 p, float size, ImU32 col, float thickness = 2.0f);
void Speaker(ImDrawList* dl, ImVec2 p, float size, ImU32 col, float thickness = 2.0f);
void SpeakerMuted(ImDrawList* dl, ImVec2 p, float size, ImU32 col, float thickness = 2.0f);
void ChevronLeft(ImDrawList* dl, ImVec2 c, float size, ImU32 col, float thickness = 2.2f);
void ChevronRight(ImDrawList* dl, ImVec2 c, float size, ImU32 col, float thickness = 2.2f);
void PlayTriangle(ImDrawList* dl, ImVec2 p, float size, ImU32 col);   // viewBox 24 filled
void PauseBars(ImDrawList* dl, ImVec2 p, float size, ImU32 col);      // viewBox 24 filled
void CameraSmallOff(ImDrawList* dl, ImVec2 p, float w, ImU32 white, ImU32 dark); // 28x24 slashed (cam dropdown "Off")

} // namespace ov::icons
