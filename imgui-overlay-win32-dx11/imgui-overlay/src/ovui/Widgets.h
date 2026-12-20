// ============================================================================
//  ovui/Widgets.h — Flat "Red Edition" widget toolkit
//  (Tailwind-equivalent behaviour: transition-colors 150ms, flat zero-glow)
//  PART OF THE REUSABLE UI TOOLKIT: no overlay-specific state lives here.
// ============================================================================
#pragma once
#include <imgui.h>

#ifdef DrawText
#undef DrawText
#endif

namespace ov {

// ---------------------------------------------------------------------------
// Font registry — installed by the app at startup. Sizes are in logical CSS px;
// the registry is free to rasterise at a DPI-scaled size.
// weight: 400 regular, 500 medium, 600 semibold, 700 bold. mono = Roboto Mono.
// ---------------------------------------------------------------------------
using FontProviderFn = ImFont* (*)(float logicalPx, int weight, bool mono);
void      SetFontProvider(FontProviderFn fn);
void      SetWidgetScale(float s);   // DPI scale for internal widget metrics
ImFont*   Font(float px, int weight = 400, bool mono = false);
float     FontSize(float px, int weight = 400, bool mono = false); // actual rasterised px
// Pixel size to pass to AddText()/CalcTextSizeA()/PushFont().
// ImGui (1.92+) interprets the size as the font's ascent+descent span
// (1.21em for Inter, 1.3188em for Roboto Mono); CSS font-size is the EM size,
// so the request is scaled by the span factor to keep em-accurate metrics.
float     FontPx(float px, bool mono = false);

// ---------------------------------------------------------------------------
// Text helpers
// ---------------------------------------------------------------------------
ImVec2 TextSize(const char* text, float px, int weight = 400, bool mono = false, float tracking = 0.0f);
void   DrawText(ImDrawList* dl, ImVec2 topLeft, const char* text, float px, ImU32 col,
                int weight = 400, bool mono = false, float tracking = 0.0f);
// Draw inside a box (align: 0=left/top, .5=center, 1=right/bottom)
void   DrawTextIn(ImDrawList* dl, ImVec2 boxMin, ImVec2 boxMax, const char* text, float px, ImU32 col,
                  ImVec2 align, int weight = 400, bool mono = false, float tracking = 0.0f);
// Truncate with "..." like Tailwind's truncate
void   DrawTextEllipsis(ImDrawList* dl, ImVec2 topLeft, float maxWidth, const char* text, float px,
                        ImU32 col, int weight = 400, bool mono = false, float tracking = 0.0f);
// Draw text whose `pos` is the top of a 1.5em CSS line box (glyph box centred).
void   DrawLabelLine(ImDrawList* dl, ImVec2 pos, const char* text, float px, ImU32 col,
                     int weight = 400, bool mono = false);

// ---------------------------------------------------------------------------
// Hover fade (Tailwind transition-colors, 150ms). Call immediately after the
// item whose hover state drives the animation (e.g. InvisibleButton).
// ---------------------------------------------------------------------------
float HoverFade150();

// ---------------------------------------------------------------------------
// FlatButton — custom-drawn button at an absolute position
// ---------------------------------------------------------------------------
struct BtnVisuals
{
    ImU32   bg = 0;              // 0 -> no fill
    ImU32   bgHover = 0;         // bg lerps here over 150ms
    float   borderTh = 0.0f;     // 0 -> no border
    ImU32   border = 0;
    ImU32   borderHover = 0;     // border lerps here over 150ms (set = border for none)
    float   rounding = 0.0f;
};

struct LabelSpec
{
    const char* text = nullptr;
    float       px = 13.0f;
    int         weight = 400;
    bool        mono = false;
    ImU32       color = IM_COL32_WHITE;
    float       tracking = 0.0f;    // px added between glyphs (negative = tracking-tight)
    ImVec2      align = ImVec2(0.5f, 0.5f);
    ImVec2      padding = ImVec2(0.0f, 0.0f); // applied for left-aligned text
};

// Returns true on click (mouse released over the button).
bool FlatBtn(const char* id, ImVec2 pos, ImVec2 size, const BtnVisuals& v,
             const LabelSpec* label = nullptr, bool interactable = true);

// Non-interactive variant (pure visuals)
void DrawFlatPanel(ImDrawList* dl, ImVec2 pos, ImVec2 size, const BtnVisuals& v, const LabelSpec* label = nullptr);

// CSS-style border: fully inside the box, pixel-snapped (crisp 1px/2px lines)
void CrispBorder(ImDrawList* dl, ImVec2 pos, ImVec2 size, float thickness, ImU32 col, float rounding = 0.0f);

// ---------------------------------------------------------------------------
// TickSlider — the exact "tick-bar" range input from the HTML:
//   2px #b5b9bc track, 8x15 #d5d8da thumb (accent on hover), tick marks and
//   optional numerals / "Percent" caption underneath.
// ---------------------------------------------------------------------------
struct TickSliderSpec
{
    int         vmin = 0, vmax = 100, step = 1;
    float       baseline = 17.0f;            // track-centre offset: 17 in 16px-font
                                            // contexts (Audio/HUD), 14 in the video box
    int         tickCount = 11;              // tick marks (justify-between)
    const char* const* tickLabels = nullptr; // optional numerals row
    int         tickLabelCount = 0;
    const char* caption = nullptr;           // e.g. "Percent" (centered below)
    const int*  tickValues = nullptr;        // optional specific value mapping for ticks & labels
};
float TickSliderHeight(const TickSliderSpec& s);            // total height
float TickSliderTrackY();                                   // y of track centre from widget top
bool  TickSlider(const char* id, ImVec2 pos, float width, int* value, const TickSliderSpec& s,
                 ImU32 trackCol, ImU32 thumbCol, ImU32 accentCol, ImU32 tickCol, ImU32 numeralCol,
                 bool interactable = true);

// ---------------------------------------------------------------------------
// OnOff toggle (74x34 from the HTML General page)
// ---------------------------------------------------------------------------
bool OnOffToggle(const char* id, ImVec2 pos, bool on, ImU32 accent);

// ---------------------------------------------------------------------------
// Custom select (drop-down list) — two-phase: the closed control returns its
// popup rectangle; the app draws open popups later so they are never clipped.
// ---------------------------------------------------------------------------
struct SelectOption { const char* label; int value; };
struct SelectPopupState
{
    bool    open = false;
    int     which = 0;          // caller-defined select id
    ImVec2  rectMin = ImVec2(0, 0), rectMax = ImVec2(0, 0);
    int     hoveredIndex = -1;
};
// Returns true when clicked (app should open popup). outRect = popup rect.
bool SelectControl(const char* id, ImVec2 pos, ImVec2 size, const SelectOption* opts, int count,
                   int current, SelectPopupState* st, int which, ImU32 borderCol, ImU32 accentCol,
                   float textPx = 12.5f, bool interactable = true);
// Draws the open popup + returns the option clicked this frame (-1 = none).
int  DrawSelectPopup(ImDrawList* dl, const SelectOption* opts, int count, int current,
                     SelectPopupState* st, ImU32 accentCol, float textPx = 12.5f);

// ---------------------------------------------------------------------------
// Dashed rectangle (custom region overlay + gallery empty state)
// ---------------------------------------------------------------------------
void DashedRect(ImDrawList* dl, ImVec2 a, ImVec2 b, ImU32 col, float thickness,
                float dashLen = 7.0f, float gapLen = 5.0f);

// ---------------------------------------------------------------------------
// PlayerSlider — the media player seekbar / volume control (`player-slider`):
//   3px #4b4f54 track (radius 2) with an accent fill up to the value, and a
//   12px round accent thumb. The hit area is `hitH` tall (track centred).
// Returns true when the value changed. pct01 = value01 (0..1).
// ---------------------------------------------------------------------------
float PlayerSliderHeight();                          // recommended hit-area height
bool  PlayerSlider(const char* id, ImVec2 pos, float width, float* value01,
                   ImU32 trackCol, ImU32 accentCol, bool interactable = true,
                   float hitH = 16.0f);

// PositionSlider — continuous dotted slider with circular thumb (0.0 .. 1.0)
bool  PositionSlider(const char* id, ImVec2 pos, float width, float* value01,
                     ImU32 trackCol, ImU32 accentCol, bool interactable = true);

// Small number/text field (auto-segment value box): 1px border, mono text.
// Returns true when the content changed this frame.
bool ValueBox(const char* id, ImVec2 pos, ImVec2 size, char* buf, int bufSize,
              ImU32 bgCol, ImU32 borderCol, ImU32 textCol, float textPx);

// ---------------------------------------------------------------------------
// CSS easing: cubic-bezier(0.2, 0.8, 0.2, 1) used by the notification banner
// ---------------------------------------------------------------------------
float CssEase2020_8_02_1(float x);

// .locked-control visual: blends the finished content 42% into the backdrop by
// overlaying an opaque-ish backdrop-coloured rectangle (alpha = 1 - 0.42).
void LockedDim(ImDrawList* dl, ImVec2 a, ImVec2 b, ImU32 backdropCol);

// Locked-control group (opacity 0.42 like .locked-control)
struct LockAlpha
{
    bool active;
    LockAlpha(bool locked) : active(locked)
    { if (locked) ImGui::PushStyleVar(ImGuiStyleVar_Alpha, 0.42f); }
    ~LockAlpha() { if (active) ImGui::PopStyleVar(); }
};

} // namespace ov
