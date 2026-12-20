// ============================================================================
//  overlay/OverlayHud.cpp — the persistent corner HUD widget (live + preview)
//  Reusable piece: a stack of status tiles (Record / Instant Replay /
//  Microphone / Camera) pinned to any screen corner.
// ============================================================================
#include "OverlayApp.h"

namespace ov {

ImVec2 OverlayApp::HudStackSize(int tileSizePx, bool vertical, float gapPx) const
{
    int n = 0;
    if (hudConfig.showRec) n++;
    if (hudConfig.showReplay) n++;
    if (hudConfig.showMic) n++;
    if (hudConfig.showCam) n++;
    if (n == 0) return ImVec2(0, 0);
    float tile = S((float)tileSizePx), gap = S(gapPx);
    return vertical ? ImVec2(tile, tile * n + gap * (n - 1))
                    : ImVec2(tile * n + gap * (n - 1), tile);
}

void OverlayApp::HudTiles(ImDrawList* dl, ImVec2 stackMin, int tileSizePx, bool vertical,
                          float gapPx, bool forPreview)
{
    float tile = S((float)tileSizePx);
    float gap  = S(gapPx);
    float radius = (float)((tileSizePx * 15 + 50) / 100);   // max(2, round(size*0.15))
    if (radius < 2) radius = 2;
    int   iconPx = (tileSizePx * 58 + 50) / 100;            // round(size*0.58)
    float icon  = S((float)iconPx);

    ImVec2 p = stackMin;
    auto step = [&](ImVec2& pos)
    {
        if (vertical) pos.y += tile + gap; else pos.x += tile + gap;
    };
    auto tileBg = [&](ImVec2 pos)
    {
        dl->AddRectFilled(pos, ImVec2(pos.x + tile, pos.y + tile), pal.HudTileBg, S(radius));
    };

    if (hudConfig.showRec)
    {
        tileBg(p);
        icons::Record64(dl, ImVec2(p.x + (tile - icon) * 0.5f, p.y + (tile - icon) * 0.5f), icon,
                        isRecording ? pal.Accent : pal.TextWhite, 6.0f);
        step(p);
    }
    if (hudConfig.showReplay)
    {
        tileBg(p);
        icons::Replay(dl, ImVec2(p.x + (tile - icon) * 0.5f, p.y + (tile - icon) * 0.5f), icon,
                      isInstantReplay ? pal.Accent : pal.TextWhite, 10.0f, true);
        step(p);
    }
    if (hudConfig.showMic)
    {
        tileBg(p);
        bool isMuted = systemSoundOnly || (micMode == MicMode::Off) || (micMode == MicMode::Ptt && !pttActive);
        ImU32 micColor = (!systemSoundOnly && (micMode == MicMode::AlwaysOn || (micMode == MicMode::Ptt && pttActive)))
                             ? pal.Accent : pal.Text82;
        icons::Mic(dl, ImVec2(p.x + (tile - icon) * 0.5f, p.y + (tile - icon) * 0.5f), icon,
                   micColor, pal.HudTileBg, isMuted, 4.0f, 2.0f, false);
        step(p);
    }
    if (hudConfig.showCam)
    {
        tileBg(p);
        ImU32 camColor = cameraOn ? pal.Accent : pal.Text82;
        icons::CameraMain(dl, ImVec2(p.x + (tile - icon) * 0.5f, p.y + (tile - icon) * 0.5f), icon,
                          camColor, pal.HudTileBg, !cameraOn);
        step(p);
    }
    (void)forPreview;
}

// Live widget: positioned smoothly anywhere on screen via posX & posY (0..100%)
void OverlayApp::RenderHudWidget(ImVec2 ws)
{
    if (!hudConfig.enabled) return;
    float gap = S(4.0f);
    ImVec2 stackSize = HudStackSize(hudConfig.size, hudConfig.vertical, 4.0f);
    if (stackSize.x <= 0.0f && stackSize.y <= 0.0f) return;
    ImDrawList* dl = ImGui::GetWindowDrawList();

    float fx = (float)hudConfig.posX / 100.0f;
    float fy = (float)hudConfig.posY / 100.0f;
    float availW = ws.x - stackSize.x;
    float availH = ws.y - stackSize.y;
    if (availW < 0.0f) availW = 0.0f;
    if (availH < 0.0f) availH = 0.0f;

    ImVec2 pos(availW * fx, availH * fy);
    HudTiles(dl, pos, hudConfig.size, hudConfig.vertical, 4.0f, false);
    (void)gap;
}

} // namespace ov

