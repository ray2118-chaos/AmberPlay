// ============================================================================
//  ovui/Fonts.cpp — Inter + Roboto Mono loader (UTF-8 safe & RAM-optimized)
// ============================================================================
#include "Fonts.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

namespace ov {

static ImFont* g_FRegular  = nullptr;
static ImFont* g_FMedium   = nullptr;
static ImFont* g_FSemiBold = nullptr;
static ImFont* g_FBold     = nullptr;
static ImFont* g_FMono     = nullptr;
static bool    g_Loaded    = false;

static ImFont* LoadFontUtf8(ImGuiIO& io, const char* utf8Path, float sizePx, const ImFontConfig& baseCfg, const ImWchar* ranges)
{
    FILE* f = nullptr;
#ifdef _WIN32
    int wlen = MultiByteToWideChar(CP_UTF8, 0, utf8Path, -1, nullptr, 0);
    if (wlen > 0)
    {
        std::wstring wp(wlen, L'\0');
        MultiByteToWideChar(CP_UTF8, 0, utf8Path, -1, &wp[0], wlen);
        f = _wfopen(wp.c_str(), L"rb");
    }
#else
    f = fopen(utf8Path, "rb");
#endif
    if (!f) return nullptr;

    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (sz <= 0) { fclose(f); return nullptr; }

    void* data = IM_ALLOC((size_t)sz);
    if (!data) { fclose(f); return nullptr; }
    size_t readBytes = fread(data, 1, (size_t)sz, f);
    fclose(f);
    if (readBytes != (size_t)sz) { IM_FREE(data); return nullptr; }

    ImFontConfig cfg = baseCfg;
    cfg.FontDataOwnedByAtlas = true; // ImGui frees data when atlas is cleared/destroyed
    return io.Fonts->AddFontFromMemoryTTF(data, (int)sz, sizePx, &cfg, ranges);
}

bool LoadOverlayFonts(float uiScale, const char* fontDir)
{
    ImGuiIO& io = ImGui::GetIO();
    io.Fonts->Clear();
    static const ImWchar ranges[] = {
        0x0020, 0x007E,      // Basic Latin
        0x00A0, 0x00FF,      // Latin-1 (bullet etc.)
        0x2013, 0x2014,      // dashes
        0x2018, 0x2019, 0x201C, 0x201D, // quotes
        0x2022, 0x2022,      // bullet (•)
        0x25B6, 0x25B6,      // ▶ (play glyph, gallery text)
        0x2026, 0x2026,      // ellipsis
        0
    };

    // Oversample 1x1 + PixelSnapH reduces font atlas CPU/GPU memory by ~4x while keeping glyphs sharp
    ImFontConfig cfg;
    cfg.OversampleH = 1;
    cfg.OversampleV = 1;
    cfg.PixelSnapH = true;

    const float basePx = 13.0f * (uiScale > 0.05f ? uiScale : 1.0f);
    char path[1024];

    snprintf(path, sizeof(path), "%s/Inter-Regular.ttf", fontDir);
    g_FRegular = LoadFontUtf8(io, path, basePx, cfg, ranges);
    snprintf(path, sizeof(path), "%s/Inter-Medium.ttf", fontDir);
    g_FMedium = LoadFontUtf8(io, path, basePx, cfg, ranges);
    snprintf(path, sizeof(path), "%s/Inter-SemiBold.ttf", fontDir);
    g_FSemiBold = LoadFontUtf8(io, path, basePx, cfg, ranges);
    snprintf(path, sizeof(path), "%s/Inter-Bold.ttf", fontDir);
    g_FBold = LoadFontUtf8(io, path, basePx, cfg, ranges);
    snprintf(path, sizeof(path), "%s/RobotoMono-Medium.ttf", fontDir);
    g_FMono = LoadFontUtf8(io, path, basePx, cfg, ranges);

    if (g_FRegular == nullptr)
    {
        io.Fonts->AddFontDefault();
        g_Loaded = false;
        return false;
    }
    if (g_FMedium == nullptr)   g_FMedium = g_FRegular;
    if (g_FSemiBold == nullptr) g_FSemiBold = g_FMedium;
    if (g_FBold == nullptr)     g_FBold = g_FSemiBold;
    if (g_FMono == nullptr)     g_FMono = g_FRegular;
    g_Loaded = true;
    return true;
}

ImFont* OverlayFontFor(float logicalPx, int weight, bool mono)
{
    (void)logicalPx;
    if (!g_Loaded) return nullptr;
    if (mono) return g_FMono;
    if (weight <= 400) return g_FRegular;
    if (weight <= 500) return g_FMedium;
    if (weight <= 600) return g_FSemiBold;
    return g_FBold;
}

} // namespace ov
