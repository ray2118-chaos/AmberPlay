// ============================================================================
//  ovui/Fonts.h — Inter (300–700 rasterised as 4 weights) + Roboto Mono.
//  PART OF THE REUSABLE UI TOOLKIT.
//  Since Dear ImGui 1.92 a font renders at ANY pixel size, so text is drawn by
//  passing the CSS pixel size * DPI scale to AddText()/CalcTextSizeA().
// ============================================================================
#pragma once
#include <imgui.h>

namespace ov {

// Rasterise the font set. Call after ImGui::CreateContext, before first frame.
//   uiScale: DPI scale (1.0 = exact CSS px mapping)
//   fontDir: directory containing Inter-*.ttf / RobotoMono-Medium.ttf
// Returns false when fonts could not be loaded (app falls back to Proggy).
bool LoadOverlayFonts(float uiScale, const char* fontDir);

// Font provider installed into the widget toolkit (ov::SetFontProvider).
ImFont* OverlayFontFor(float logicalPx, int weight, bool mono);

} // namespace ov
