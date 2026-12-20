// ============================================================================
//  ovui/Theme.h — theme system ("Red Edition" accent + full flat palette)
//  1:1 port of the CSS variables / Tailwind palette used by the overlay HTML.
//  PART OF THE REUSABLE UI TOOLKIT: no overlay-specific state lives here.
// ============================================================================
#pragma once
#include <imgui.h>
#include <cstdint>

#ifdef RGB
#undef RGB
#endif

namespace ov {

// ---------------------------------------------------------------------------
// Palette (hex values lifted directly from the HTML)
// ---------------------------------------------------------------------------
struct Palette
{
    // Accent (varies by theme)
    ImU32 Accent;        // --accent-color
    ImU32 AccentHover;   // --accent-hover
    const char* Name;    // "Red" / "Blue" / "Green"

    // Surfaces
    ImU32 AppBg;         // #0e1116  simulated game backdrop (solid dark)
    ImU32 BackdropDim;   // black @ 55%  (overlayBackdrop bg-black/55)
    ImU32 ModalDim;      // black @ 80%  (media modal backdrop bg-black/80)
    ImU32 CardBg;        // #08080a @ 95%  (bg-[#08080a]/95)
    ImU32 CardBgHover;   // #111317        (hover:bg-[#111317] feature cards)
    ImU32 CardBgHover2;  // #121316        (gallery button hover)
    ImU32 UtilityHover;  // #141619        (mic/cam/gear hover)
    ImU32 PanelBg;       // #1e2326  (center modal panel, --panel-bg)
    ImU32 DropdownBg;    // #060608  (mic/camera dropdown + card submenus)
    ImU32 LeftTileBg;    // #040405  (top-left floating tile)
    ImU32 ThumbBg;       // #0c0e11  (gallery tile thumbnail)
    ImU32 TileBg;        // #14171a  (generic dark tile / buttons)
    ImU32 TileBg2;       // #161a1d  (pref rows, input bg, replay box)
    ImU32 KeybindBg;     // #191d20  (shortcut buttons)
    ImU32 GrayBtnBg;     // #2e353b  (Back / Reset / close-preview / PNG badge)
    ImU32 GrayBtnHover;  // #3a4249
    ImU32 HudTileBg;     // #050505  (HUD icon tiles)
    ImU32 HudPreviewBg;  // #2b2b2b  (HUD preview screen)
    ImU32 NotifBlack;    // #080808  (notification text rectangle)
    ImU32 MediaBoxBg;    // #0d0f12  (gallery media modal box)
    ImU32 ViewportBg;    // #05070e  (media modal 16:9 viewport)
    ImU32 GalleryCardBg; // #14171a  (gallery grid card)

    // Lines / borders
    ImU32 BorderSubtle;  // #343b40  (most 1px borders)
    ImU32 BorderDark;    // #2d3338  (pref rows / replay box border)
    ImU32 BorderWhite10; // white @ 10%
    ImU32 BorderWhite15; // white @ 15%
    ImU32 BorderWhite5;  // white @ 5%  (media viewport border)
    ImU32 BorderSwatch;  // white @ 20%

    // Text
    ImU32 TextWhite;     // #ffffff
    ImU32 TextGray200;   // #e5e7eb (gray-200)
    ImU32 TextGray300;   // #d1d5db (gray-300 — media modal text)
    ImU32 TextGray400;   // #9ca3af (gray-400)
    ImU32 Text9a;        // #9aa0a6 (media modal muted)
    ImU32 TextCf;        // #cfd2d4 (labels)
    ImU32 TextB5;        // #b5b9bc (slider track + numerals)
    ImU32 Text92;        // #92989b (warning text)
    ImU32 Text8d;        // #8d9396 (meta text)
    ImU32 Text7c;        // #7c8084 (gallery badge / shortcuts)
    ImU32 Text78;        // #787c80 (card status)
    ImU32 Text82;        // #7c8285 (off / footer)
    ImU32 TextGray500;   // #6b7280 (gray-500 / search pill hint)
    ImU32 WarnAmber;     // #d99b26 (warning triangle)

    // Slider (tick-bar look, flat — zero glow)
    ImU32 SliderTrack;   // #b5b9bc (2px line)
    ImU32 SliderThumb;   // #d5d8da (8x15 thumb, radius 1)
    ImU32 SliderTick;    // #919699 (tick marks under the track)

    // Media player sliders (player-slider)
    ImU32 PlayerTrack;   // #4b4f54 (3px rounded track)

    // Scrollbar (custom-scroll)
    ImU32 ScrollThumb;      // #6c7275
    ImU32 ScrollThumbHover; // #91979a
};

// ---------------------------------------------------------------------------
// Themes (identical to state.themes in the HTML)
// ---------------------------------------------------------------------------
enum class ThemeId { Red = 0, Blue, Green };
using Theme = ThemeId;   // convenience alias

inline ImU32 RGB(int r, int g, int b)              { return IM_COL32(r, g, b, 255); }
inline ImU32 RGBA(int r, int g, int b, int a)      { return IM_COL32(r, g, b, a); }
inline ImU32 HexA(ImU32 rgb, int alpha)            { return (rgb & 0x00FFFFFF) | (ImU32(alpha) << 24); }
inline ImU32 WithAlpha(ImU32 c, int alpha)         { return (c & 0x00FFFFFF) | (ImU32(alpha) << 24); }

// Build the palette for the given theme.
inline Palette MakePalette(ThemeId theme)
{
    Palette p{};
    switch (theme)
    {
    case ThemeId::Blue:  p.Accent = RGB(0x00, 0xa8, 0xff); p.AccentHover = RGB(0x00, 0x8b, 0xd4); p.Name = "Blue";  break;
    case ThemeId::Green: p.Accent = RGB(0x76, 0xb9, 0x00); p.AccentHover = RGB(0x62, 0x99, 0x00); p.Name = "Green"; break;
    case ThemeId::Red:
    default:             p.Accent = RGB(0xe5, 0x25, 0x21); p.AccentHover = RGB(0xcc, 0x1e, 0x1a); p.Name = "Red";   break;
    }

    p.AppBg        = RGB(0x0e, 0x11, 0x16);
    p.BackdropDim  = RGBA(0, 0, 0, 140);              // black/55
    p.ModalDim     = RGBA(0, 0, 0, 204);              // black/80
    p.CardBg       = RGBA(0x08, 0x08, 0x0a, 242);     // #08080a/95
    p.CardBgHover  = RGB(0x11, 0x13, 0x17);
    p.CardBgHover2 = RGB(0x12, 0x13, 0x16);
    p.UtilityHover = RGB(0x14, 0x16, 0x19);
    p.PanelBg      = RGB(0x1e, 0x23, 0x26);
    p.DropdownBg   = RGB(0x06, 0x06, 0x08);
    p.LeftTileBg   = RGB(0x04, 0x04, 0x05);
    p.ThumbBg      = RGB(0x0c, 0x0e, 0x11);
    p.TileBg       = RGB(0x14, 0x17, 0x1a);
    p.TileBg2      = RGB(0x16, 0x1a, 0x1d);
    p.KeybindBg    = RGB(0x19, 0x1d, 0x20);
    p.GrayBtnBg    = RGB(0x2e, 0x35, 0x3b);
    p.GrayBtnHover = RGB(0x3a, 0x42, 0x49);
    p.HudTileBg    = RGB(0x05, 0x05, 0x05);
    p.HudPreviewBg = RGB(0x2b, 0x2b, 0x2b);
    p.NotifBlack   = RGB(0x08, 0x08, 0x08);
    p.MediaBoxBg   = RGB(0x0d, 0x0f, 0x12);
    p.ViewportBg   = RGB(0x05, 0x07, 0x0e);
    p.GalleryCardBg= RGB(0x14, 0x17, 0x1a);

    p.BorderSubtle  = RGB(0x34, 0x3b, 0x40);
    p.BorderDark    = RGB(0x2d, 0x33, 0x38);
    p.BorderWhite10 = RGBA(255, 255, 255, 26);
    p.BorderWhite15 = RGBA(255, 255, 255, 38);
    p.BorderWhite5  = RGBA(255, 255, 255, 13);
    p.BorderSwatch  = RGBA(255, 255, 255, 51);

    p.TextWhite    = RGB(255, 255, 255);
    p.TextGray200  = RGB(0xe5, 0xe7, 0xeb);
    p.TextGray300  = RGB(0xd1, 0xd5, 0xdb);
    p.TextGray400  = RGB(0x9c, 0xa3, 0xaf);
    p.Text9a       = RGB(0x9a, 0xa0, 0xa6);
    p.TextCf       = RGB(0xcf, 0xd2, 0xd4);
    p.TextB5       = RGB(0xb5, 0xb9, 0xbc);
    p.Text92       = RGB(0x92, 0x98, 0x9b);
    p.Text8d       = RGB(0x8d, 0x93, 0x96);
    p.Text7c       = RGB(0x7c, 0x80, 0x84);
    p.Text78       = RGB(0x78, 0x7c, 0x80);
    p.Text82       = RGB(0x7c, 0x82, 0x85);
    p.TextGray500  = RGB(0x6b, 0x72, 0x80);
    p.WarnAmber    = RGB(0xd9, 0x9b, 0x26);

    p.SliderTrack      = RGB(0xb5, 0xb9, 0xbc);
    p.SliderThumb      = RGB(0xd5, 0xd8, 0xda);
    p.SliderTick       = RGB(0x91, 0x96, 0x99);
    p.PlayerTrack      = RGB(0x4b, 0x4f, 0x54);
    p.ScrollThumb      = RGB(0x6c, 0x72, 0x75);
    p.ScrollThumbHover = RGB(0x91, 0x97, 0x9a);
    return p;
}

// Lerp two packed colors (per-channel, sRGB space — fine for 150ms hover fades)
inline ImU32 LerpColor(ImU32 a, ImU32 b, float t)
{
    t = t < 0.0f ? 0.0f : (t > 1.0f ? 1.0f : t);
    int ar = (a >> IM_COL32_R_SHIFT) & 0xFF, ag = (a >> IM_COL32_G_SHIFT) & 0xFF, ab = (a >> IM_COL32_B_SHIFT) & 0xFF, aa = (a >> IM_COL32_A_SHIFT) & 0xFF;
    int br = (b >> IM_COL32_R_SHIFT) & 0xFF, bg = (b >> IM_COL32_G_SHIFT) & 0xFF, bb = (b >> IM_COL32_B_SHIFT) & 0xFF, ba = (b >> IM_COL32_A_SHIFT) & 0xFF;
    return IM_COL32(
        (int)(ar + (br - ar) * t),
        (int)(ag + (bg - ag) * t),
        (int)(ab + (bb - ab) * t),
        (int)(aa + (ba - aa) * t));
}

// Packed colour -> ImVec4 (for ImGuiStyle colors)
inline ImVec4 ToVec4(ImU32 c)
{
    return ImVec4((float)((c >> IM_COL32_R_SHIFT) & 0xFF) / 255.0f,
                  (float)((c >> IM_COL32_G_SHIFT) & 0xFF) / 255.0f,
                  (float)((c >> IM_COL32_B_SHIFT) & 0xFF) / 255.0f,
                  (float)((c >> IM_COL32_A_SHIFT) & 0xFF) / 255.0f);
}

} // namespace ov
