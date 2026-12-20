// ============================================================================
//  ovui/Anim.h — easing curves + hover fades (header-only)
//  PART OF THE REUSABLE UI TOOLKIT.
// ============================================================================
#pragma once
#include <imgui.h>

namespace ov {

inline float Clamp01(float v) { return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v); }

// CSS cubic-bezier(0.2, 0.8, 0.2, 1) — used by the notification banner.
float CssEase2020_8_02_1(float x);

// Tailwind transition-colors (150ms) for the item drawn last.
float HoverFade150();

// Rect-based hover fade (for panels whose children steal item hover).
float RectHoverFade(ImGuiID id, ImVec2 a, ImVec2 b);

// CSS text lines live in 1.5em line boxes; the glyph box (~1.21em) is centred.
inline float LineH(float px) { return px * 1.5f; }

} // namespace ov
