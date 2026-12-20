// ============================================================================
//  overlay/OverlayGalleryView.cpp — gallery grid + the media player modal
//  (920px box: header, 16:9 simulated viewport with prev/next/play, seekbar,
//  timecode, speaker + volume, folder/delete actions).
// ============================================================================
#include "OverlayApp.h"
#include "GalleryMediaManager.h"
#include <cmath>
#include <cstdio>
#include <filesystem>
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shellapi.h>

#ifdef DrawText
#undef DrawText
#endif

#ifndef IM_PI
#define IM_PI 3.14159265358979323846f
#endif

namespace ov {

// ---------------------------------------------------------------------------
// Gallery grid
// ---------------------------------------------------------------------------
void OverlayApp::SubGallery(float contentW)
{
    // Auto-prune any clips or screenshots that were deleted externally in Windows Explorer
    galleryItems.erase(std::remove_if(galleryItems.begin(), galleryItems.end(), [](const GalleryItem& it) {
        std::error_code e;
        return !it.filePath.empty() && !std::filesystem::exists(std::filesystem::u8path(it.filePath), e);
    }), galleryItems.end());

    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImVec2 origin = ImGui::GetCursorScreenPos();
    float y = origin.y;

    // ---- header: "Gallery" + filter buttons ----
    {
        DrawText(dl, ImVec2(origin.x, y + (S(30.0f) - S(15.0f * 1.21f)) * 0.5f), "Gallery", 15.0f, pal.TextWhite, 700);
        const char* names[3] = { "All", "Videos", "Screenshots" };
        float bx = origin.x + contentW;
        for (int i = 2; i >= 0; i--)          // right-aligned row
        {
            bool sel = (galleryFilter == i);
            float bw = TextSize(names[i], 12.0f, sel ? 600 : 400).x + S(24.0f);
            bx -= bw;
            BtnVisuals v;
            v.bg = pal.TileBg;
            v.borderTh = sel ? S(2.0f) : S(1.0f);
            v.border = sel ? pal.Accent : pal.BorderSubtle;
            v.borderHover = pal.Accent;
            LabelSpec l;
            l.text = names[i];
            l.px = 12.0f;
            l.color = sel ? pal.TextWhite : pal.TextGray300;
            l.weight = sel ? 600 : 400;
            char id[24];
            snprintf(id, sizeof(id), "galf%d", i);
            if (FlatBtn(id, ImVec2(bx, y), ImVec2(bw, S(30.0f)), v, &l))
                galleryFilter = i;
            bx -= S(6.0f);                    // space-x-1.5
        }
        y += S(30.0f) + S(16.0f);             // header bottom + mb-4
    }

    // ---- grid (2 cols, gap-12) ----
    float gap = S(12.0f);
    float cardW = (contentW - gap) * 0.5f;

    // filter
    std::vector<const GalleryItem*> filtered;
    for (const GalleryItem& it : galleryItems)
        if (galleryFilter == 0 || (galleryFilter == 1 && it.isVideo) || (galleryFilter == 2 && !it.isVideo))
            filtered.push_back(&it);

    if (filtered.empty())
    {
        float boxH = S(48.0f) * 2.0f + S(19.5f);
        DashedRect(dl, ImVec2(origin.x, y), ImVec2(origin.x + contentW, y + boxH), pal.BorderSubtle, S(1.0f));
        DrawTextIn(dl, ImVec2(origin.x, y), ImVec2(origin.x + contentW, y + boxH),
                   "No captures in this category yet. Click Record or Screenshot to add items.",
                   13.0f, pal.Text82, ImVec2(0.5f, 0.5f));
        return;
    }

    const float previewH = S(92.0f);
    const float cardH = S(12.0f) + previewH + S(8.0f) + S(18.75f) + S(2.0f) + S(15.75f) +
                        S(10.0f) + S(1.0f) + S(8.0f) + S(24.5f) + S(12.0f);
    for (size_t k = 0; k < filtered.size(); k++)
    {
        const GalleryItem* it = filtered[k];
        int col = (int)(k % 2);
        int row = (int)(k / 2);
        float cx = origin.x + (float)col * (cardW + gap);
        float cy = y + (float)row * (cardH + gap);

        // card bg
        BtnVisuals cardV;
        cardV.bg = pal.GalleryCardBg;
        cardV.borderTh = S(1.0f);
        cardV.border = pal.BorderSubtle;
        cardV.borderHover = pal.Accent;
        char id[32];
        snprintf(id, sizeof(id), "galcard%llu", (unsigned long long)it->id);
        FlatBtn(id, ImVec2(cx, cy), ImVec2(cardW, cardH), cardV, nullptr, false);

        // preview box (clickable)
        {
            ImVec2 pb(cx + S(12.0f), cy + S(12.0f));
            ImVec2 pe(pb.x + cardW - S(24.0f), pb.y + previewH);
            BtnVisuals pv;
            pv.bg = pal.ThumbBg;
            pv.borderTh = S(1.0f);
            pv.border = pal.BorderWhite10;
            pv.borderHover = pal.Accent;
            snprintf(id, sizeof(id), "galprev%llu", (unsigned long long)it->id);
            if (FlatBtn(id, pb, ImVec2(pe.x - pb.x, previewH), pv))
            {
                mediaModal.open = true;
                mediaModal.activeItemId = it->id;
                mediaModal.isPlaying = false;
                mediaModal.currentSec = 0.0;
                mediaModal.totalSec = (it->durationSec > 0) ? it->durationSec : 15;
                CloseDropdowns();
                CloseCardSubmenus();
                selPopup.open = false;
                if (it->isVideo)
                {
                    GalleryMediaManager::GetVideoPlayer().Open(it->filePath, GalleryMediaManager::GetDevice(), GalleryMediaManager::GetContext());
                    GalleryMediaManager::GetVideoPlayer().SetVolume(mediaModal.volume, mediaModal.isMuted);
                    if (GalleryMediaManager::GetVideoPlayer().GetDuration() > 0)
                        mediaModal.totalSec = GalleryMediaManager::GetVideoPlayer().GetDuration();
                }
                if (host) host->OpenMediaModal(it->id);
            }

            // Draw actual thumbnail image if available
            ID3D11ShaderResourceView* thumb = GalleryMediaManager::GetThumbnail(it->filePath, it->isVideo);
            if (thumb)
            {
                dl->AddImage((ImTextureID)thumb, pb, pe);
                // bottom dark vignette gradient so text is easily readable
                dl->AddRectFilledMultiColor(ImVec2(pb.x, pe.y - S(26.0f)), pe,
                                            IM_COL32(0, 0, 0, 0), IM_COL32(0, 0, 0, 0),
                                            IM_COL32(0, 0, 0, 190), IM_COL32(0, 0, 0, 190));
            }
            // duration / format badge (top-left)
            {
                const char* badge = it->duration[0] ? it->duration : (it->isVideo ? "--:--" : "IMG");
                float bw = TextSize(badge, 9.5f, 700).x + S(12.0f);
                float bh = S(9.5f * 1.5f) + S(4.0f);
                dl->AddRectFilled(ImVec2(pb.x + S(6.0f), pb.y + S(6.0f)),
                                  ImVec2(pb.x + S(6.0f) + bw, pb.y + S(6.0f) + bh),
                                  it->isVideo ? pal.Accent : pal.GrayBtnBg);
                DrawText(dl, ImVec2(pb.x + S(12.0f), pb.y + S(6.0f) + (bh - S(9.5f * 1.21f)) * 0.5f),
                         badge, 9.5f, it->isVideo ? pal.TextWhite : pal.TextGray200, 700);
            }
            // centre label
            float ccy = (pb.y + pe.y) * 0.5f;
            const char* label = it->isVideo ? "Play Clip" : "View Screenshot";
            float lw = S(8.0f) + (it->isVideo ? S(9.0f) : S(13.0f)) + TextSize(label, 11.5f, 400, true).x;
            float lx = (pb.x + pe.x - lw) * 0.5f;
            if (it->isVideo)
            {
                icons::PlayGlyph(dl, ImVec2(lx, ccy - S(5.5f)), S(11.0f), pal.TextGray300);
                lx += S(9.0f) + S(8.0f);
            }
            else
            {
                icons::Magnifier(dl, ImVec2(lx, ccy - S(6.5f)), S(13.0f), pal.TextGray300);
                lx += S(13.0f) + S(8.0f);
            }
            DrawText(dl, ImVec2(lx, ccy - S(11.5f * 1.21f) * 0.5f), label, 11.5f, pal.TextGray300, 400, true);
        }

        // title + meta
        float ty = cy + S(12.0f) + previewH + S(8.0f);
        DrawTextEllipsis(dl, ImVec2(cx + S(12.0f), ty + (S(18.75f) - S(12.5f * 1.21f)) * 0.5f),
                         cardW - S(24.0f), it->title, 12.5f, pal.TextWhite, 600);
        DrawText(dl, ImVec2(cx + S(12.0f), ty + S(18.75f) + S(2.0f) + (S(15.75f) - S(10.5f * 1.21f)) * 0.5f),
                 it->meta, 10.5f, pal.Text8d);

        // footer
        float fy = cy + cardH - S(12.0f) - S(24.5f);
        dl->AddRectFilled(ImVec2(cx + S(12.0f), fy), ImVec2(cx + cardW - S(12.0f), fy + S(1.0f)), pal.BorderWhite10);
        char left[80];
        snprintf(left, sizeof(left), "%s • %s", it->size, it->timestamp);
        DrawText(dl, ImVec2(cx + S(12.0f), fy + (S(24.5f) - S(11.0f * 1.21f)) * 0.5f), left, 11.0f, pal.Text82);
        {
            float dbw = TextSize("Delete", 11.0f).x + S(16.0f);
            float dbx = cx + cardW - S(12.0f) - dbw;
            BtnVisuals dv;
            dv.bg = pal.PanelBg;
            dv.borderTh = S(1.0f);
            dv.border = pal.BorderSubtle;
            dv.borderHover = pal.Accent;
            LabelSpec dlbl;
            dlbl.text = "Delete";
            dlbl.px = 11.0f;
            dlbl.color = pal.TextGray400;
            snprintf(id, sizeof(id), "galdel%llu", (unsigned long long)it->id);
            if (FlatBtn(id, ImVec2(dbx, fy), ImVec2(dbw, S(24.5f)), dv, &dlbl))
            {
                std::string pathToDelete = it->filePath;
                uint64_t delId = it->id;
                if (host)
                {
                    host->DeleteGalleryItem(delId);
                }
                else
                {
                    std::error_code ec;
                    if (!pathToDelete.empty())
                    {
                        std::filesystem::remove(std::filesystem::u8path(pathToDelete), ec);
                        GalleryMediaManager::InvalidateThumbnail(pathToDelete);
                    }
                    for (size_t q = 0; q < galleryItems.size(); q++)
                        if (galleryItems[q].id == delId) { galleryItems.erase(galleryItems.begin() + (long)q); break; }
                }
                EnqueueNotification("Deleted file permanently", NotifIcon::Record);
                break; // galleryItems modified — stop iterating invalidated pointers!
            }
        }
    }
}

// ---------------------------------------------------------------------------
// Media player modal
// ---------------------------------------------------------------------------
static void FormatMMSS(int totalSec, char* out, int outSize)
{
    int m = totalSec / 60, s = totalSec % 60;
    snprintf(out, outSize, "%02d:%02d", m, s);
}

void OverlayApp::RenderMediaModal(ImVec2 ws)
{
    // fullscreen top-level window (must draw above the panel's scroll child)
    ImGui::SetNextWindowPos(ImVec2(0, 0));
    ImGui::SetNextWindowSize(ws);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    // NOTE: no NoBringToFrontOnFocus/NoFocusOnAppearing here — the window must
    // stack ABOVE the panel's scroll child (it is opened from inside it).
    ImGuiWindowFlags wf = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
                          ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse |
                          ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBackground;
    ImGui::SetNextWindowFocus();
    ImGui::Begin("##MediaModal", nullptr, wf);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const GalleryItem* it = nullptr;
    for (const GalleryItem& g : galleryItems) if (g.id == mediaModal.activeItemId) { it = &g; break; }
    if (!it) { mediaModal.open = false; ImGui::End(); ImGui::PopStyleVar(); return; }

    // Keyboard Shortcuts for Media Modal:
    if (it->isVideo && ImGui::IsKeyPressed(ImGuiKey_Space, false))
    {
        InOverlayVideoPlayer& player = GalleryMediaManager::GetVideoPlayer();
        player.TogglePlay();
        mediaModal.isPlaying = player.IsPlaying();
    }
    if (ImGui::IsKeyPressed(ImGuiKey_Escape, false))
    {
        GalleryMediaManager::GetVideoPlayer().Close();
        mediaModal.open = false;
        mediaModal.isPlaying = false;
    }
    if (it->isVideo && ImGui::IsKeyPressed(ImGuiKey_LeftArrow, true))
    {
        InOverlayVideoPlayer& player = GalleryMediaManager::GetVideoPlayer();
        mediaModal.currentSec = std::max(0.0, mediaModal.currentSec - 5.0);
        player.Seek(mediaModal.currentSec);
    }
    if (it->isVideo && ImGui::IsKeyPressed(ImGuiKey_RightArrow, true))
    {
        InOverlayVideoPlayer& player = GalleryMediaManager::GetVideoPlayer();
        mediaModal.currentSec = std::min(mediaModal.totalSec, mediaModal.currentSec + 5.0);
        player.Seek(mediaModal.currentSec);
    }

    // ---- backdrop + box ----
    dl->AddRectFilled(ImVec2(0, 0), ws, pal.ModalDim);          // bg-black/80
    float boxW = S(920.0f);
    float viewportW = boxW - S(48.0f);
    float headerH = S(44.75f);
    float viewportH = S(487.375f);                       // browser-measured
    float boxH = S(16.0f) + headerH + S(12.0f) + viewportH + S(12.0f) + S(4.0f) + S(32.0f) + S(14.0f);
    float bx = (ws.x - boxW) * 0.5f;
    float by = (ws.y - boxH) * 0.5f;
    dl->AddRectFilled(ImVec2(bx, by), ImVec2(bx + boxW, by + boxH), pal.MediaBoxBg);
    CrispBorder(dl, ImVec2(bx, by), ImVec2(boxW, boxH), S(1.0f), pal.BorderWhite10);

    // ---- header ----
    {
        float hx = bx + S(24.0f), hy = by + S(16.0f);
        // type icon + app name
        if (it->isVideo)
            icons::Clapperboard(dl, ImVec2(hx, hy + S(1.75f)), S(16.0f), pal.TextGray300, pal.MediaBoxBg);
        else
            icons::PhotoImage(dl, ImVec2(hx, hy + S(1.75f)), S(16.0f), pal.TextGray300, pal.MediaBoxBg);
        DrawText(dl, ImVec2(hx + S(16.0f) + S(8.0f), hy + (S(19.5f) - S(13.0f * 1.21f)) * 0.5f),
                 it->app, 13.0f, pal.TextGray300, 500);
        // filename
        DrawTextEllipsis(dl, ImVec2(hx, hy + S(19.5f) + S(4.0f) + (S(19.5f) - S(13.0f * 1.21f)) * 0.5f),
                         boxW - S(48.0f) - S(180.0f), it->title, 13.0f, pal.TextGray300, 400, false, -0.2f);
        // close X (top-right)
        {
            float cxr = bx + boxW - S(24.0f) - S(20.0f);
            BtnVisuals v;  // invisible hit area
            ImGui::PushID("mmClose");
            ImGui::SetCursorScreenPos(ImVec2(cxr, hy - S(2.0f)));
            ImGui::InvisibleButton("x", ImVec2(S(20.0f), S(20.0f)));
            bool hov = ImGui::IsItemHovered();
            if (hov && ImGui::IsMouseReleased(0)) {
                GalleryMediaManager::GetVideoPlayer().Close();
                mediaModal.open = false;
                mediaModal.isPlaying = false;
            }
            icons::CloseX(dl, ImVec2(cxr + S(2.0f), hy), S(16.0f), hov ? pal.TextWhite : pal.Text9a, 2.0f);
            ImGui::PopID();
        }
        // resolution | size  (browser order: resolution, divider, size)
        {
            float sw = TextSize(it->size, 12.5f).x;
            float rw = TextSize(it->resolution, 12.5f).x;
            float ry = hy + S(20.0f) + S(6.0f) + (S(18.75f) - S(12.5f * 1.21f)) * 0.5f;
            float sx = bx + boxW - S(24.0f) - sw;
            float barX = sx - S(12.0f);
            float rx = barX - S(12.0f) - rw;
            DrawText(dl, ImVec2(rx, ry), it->resolution, 12.5f, pal.Text9a);
            DrawText(dl, ImVec2(barX - S(2.0f), ry), "|", 12.5f, WithAlpha(pal.TextWhite, 64));
            DrawText(dl, ImVec2(sx, ry), it->size, 12.5f, pal.Text9a);
        }
    }

    // ---- 16:9 viewport ----
    float vx = bx + S(24.0f), vy = by + S(16.0f) + headerH + S(12.0f);
    // canvas letterboxes inside the viewport (object-contain)
    float canvasW = viewportW - S(5.5625f);
    float canvasH = canvasW * 9.0f / 16.0f;
    float cvx = vx + (viewportW - canvasW) * 0.5f;
    float cvy = vy + (viewportH - canvasH) * 0.5f;
    {
        dl->AddRectFilled(ImVec2(vx, vy), ImVec2(vx + viewportW, vy + viewportH), pal.ViewportBg);
        CrispBorder(dl, ImVec2(vx, vy), ImVec2(viewportW, viewportH), S(1.0f), pal.BorderWhite5);

        // ---- Native Media Viewport (Direct3D 11 Video Player / Image Viewer) ----
        dl->PushClipRect(ImVec2(vx + S(1.0f), vy + S(1.0f)), ImVec2(vx + viewportW - S(1.0f), vy + viewportH - S(1.0f)), true);

        InOverlayVideoPlayer& player = GalleryMediaManager::GetVideoPlayer();
        ID3D11ShaderResourceView* mediaTexture = nullptr;
        int mediaW = 1920, mediaH = 1080;

        if (it->isVideo)
        {
            if (player.GetCurrentFile() != it->filePath)
            {
                player.Open(it->filePath, GalleryMediaManager::GetDevice(), GalleryMediaManager::GetContext());
                if (player.GetDuration() > 0)
                    mediaModal.totalSec = player.GetDuration();
                else if (it->durationSec > 0)
                    mediaModal.totalSec = it->durationSec;
            }
            player.Update();
            mediaModal.currentSec = player.GetCurrentTime();
            mediaModal.isPlaying = player.IsPlaying();

            mediaTexture = player.GetTexture();
            mediaW = player.GetWidth();
            mediaH = player.GetHeight();
        }
        else
        {
            mediaTexture = GalleryMediaManager::GetFullImage(it->filePath, &mediaW, &mediaH);
        }

        if (mediaTexture && mediaW > 0 && mediaH > 0)
        {
            float mediaAspect = (float)mediaW / (float)mediaH;
            float vpAspect = viewportW / viewportH;
            float drawW, drawH, drawX, drawY;
            if (mediaAspect > vpAspect)
            {
                drawW = viewportW;
                drawH = viewportW / mediaAspect;
                drawX = vx;
                drawY = vy + (viewportH - drawH) * 0.5f;
            }
            else
            {
                drawH = viewportH;
                drawW = viewportH * mediaAspect;
                drawX = vx + (viewportW - drawW) * 0.5f;
                drawY = vy;
            }
            dl->AddImage((ImTextureID)mediaTexture, ImVec2(drawX, drawY), ImVec2(drawX + drawW, drawY + drawH));
        }
        else
        {
            DrawTextIn(dl, ImVec2(vx, vy), ImVec2(vx + viewportW, vy + viewportH),
                       it->isVideo ? "Loading Video Frame..." : "Loading Screenshot...",
                       14.0f, pal.Text82, ImVec2(0.5f, 0.5f));
        }

        // click viewport toggles play/pause for video
        if (it->isVideo)
        {
            ImGui::SetCursorScreenPos(ImVec2(vx, vy));
            ImGui::PushID("mmViewport");
            ImGui::InvisibleButton("vp", ImVec2(viewportW, viewportH));
            if (ImGui::IsItemHovered() && ImGui::IsMouseReleased(0))
            {
                player.TogglePlay();
                mediaModal.isPlaying = player.IsPlaying();
            }
            ImGui::PopID();
        }

        // prev / next circular buttons
        {
            ImGui::PushID("mmNav");
            struct Nav { int dir; float cx; };
            Nav navs[2] = { { -1, vx + S(14.0f) + S(16.0f) }, { 1, vx + viewportW - S(14.0f) - S(16.0f) } };
            for (int i = 0; i < 2; i++)
            {
                ImVec2 cp(navs[i].cx - S(16.0f), vy + viewportH * 0.5f - S(16.0f));
                ImGui::SetCursorScreenPos(cp);
                ImGui::InvisibleButton(navs[i].dir < 0 ? "prev" : "next", ImVec2(S(32.0f), S(32.0f)));
                bool hov = ImGui::IsItemHovered();
                bool clk = hov && ImGui::IsMouseReleased(0);
                dl->AddCircleFilled(ImVec2(navs[i].cx, vy + viewportH * 0.5f), S(16.0f),
                                    WithAlpha(IM_COL32_BLACK, hov ? 204 : 153), 24);
                ImU32 chc = hov ? pal.TextWhite : WithAlpha(pal.TextWhite, 217);
                if (navs[i].dir < 0)
                    icons::ChevronLeft(dl, ImVec2(navs[i].cx, vy + viewportH * 0.5f), S(16.0f), chc);
                else
                    icons::ChevronRight(dl, ImVec2(navs[i].cx, vy + viewportH * 0.5f), S(16.0f), chc);
                if (clk)
                {
                    std::vector<const GalleryItem*> filtered;
                    for (const GalleryItem& g : galleryItems)
                        if (galleryFilter == 0 || (galleryFilter == 1 && g.isVideo) || (galleryFilter == 2 && !g.isVideo))
                            filtered.push_back(&g);
                    if (!filtered.empty())
                    {
                        int cur = 0;
                        for (size_t q = 0; q < filtered.size(); q++) if (filtered[q]->id == it->id) { cur = (int)q; break; }
                        int nxt = (cur + navs[i].dir + (int)filtered.size()) % (int)filtered.size();
                        player.Close();
                        mediaModal.activeItemId = filtered[nxt]->id;
                        mediaModal.isPlaying = false;
                        mediaModal.currentSec = 0.0;
                        mediaModal.totalSec = (filtered[nxt]->durationSec > 0) ? filtered[nxt]->durationSec : 15;
                    }
                }
            }
            ImGui::PopID();
        }

        // center play/pause visual indicator (videos only)
        if (it->isVideo)
        {
            ImVec2 centerPos(vx + viewportW * 0.5f, vy + viewportH * 0.5f);
            float radius = S(28.0f);
            ImVec2 mpos = ImGui::GetIO().MousePos;
            float dx = mpos.x - centerPos.x;
            float dy = mpos.y - centerPos.y;
            bool isCenterHovered = (dx * dx + dy * dy <= radius * radius);
            bool isVpHovered = ImGui::IsMouseHoveringRect(ImVec2(vx, vy), ImVec2(vx + viewportW, vy + viewportH));

            if (!player.IsPlaying() || isVpHovered)
            {
                dl->AddCircleFilled(centerPos, radius,
                                    WithAlpha(IM_COL32_BLACK, isCenterHovered ? 220 : 160), 32);
                if (player.IsPlaying())
                    icons::PauseBars(dl, ImVec2(centerPos.x - S(10.0f), centerPos.y - S(10.0f)), S(20.0f), pal.TextWhite);
                else
                    icons::PlayTriangle(dl, ImVec2(centerPos.x - S(8.0f), centerPos.y - S(10.0f)), S(20.0f), pal.TextWhite);
            }
        }
    }

    dl->PopClipRect();

    // ---- bottom control bar (h-32, mt-12 pt-4) ----
    {
        float barY = vy + viewportH + S(12.0f) + S(4.0f);
        float cy = barY + S(16.0f);
        float x = bx + S(24.0f);
        float rightX = bx + boxW - S(24.0f);

        if (it->isVideo)
        {
            // play/pause icon
            ImGui::PushID("mmBarPlay");
            ImGui::SetCursorScreenPos(ImVec2(x, cy - S(8.0f)));
            ImGui::InvisibleButton("bp", ImVec2(S(16.0f), S(16.0f)));
            bool hov = ImGui::IsItemHovered();
            if (hov && ImGui::IsMouseReleased(0))
            {
                InOverlayVideoPlayer& player = GalleryMediaManager::GetVideoPlayer();
                player.TogglePlay();
                mediaModal.isPlaying = player.IsPlaying();
            }
            ImU32 pc = hov ? pal.TextWhite : pal.TextGray300;
            if (mediaModal.isPlaying)
                icons::PauseBars(dl, ImVec2(x, cy - S(8.0f)), S(16.0f), pc);
            else
                icons::PlayTriangle(dl, ImVec2(x, cy - S(8.0f)), S(16.0f), pc);
            ImGui::PopID();
            x += S(16.0f) + S(14.0f);

            // seekbar (flex-1 up to the timecode)
            char tc[32];
            FormatMMSS((int)mediaModal.currentSec, tc, sizeof(tc));
            FormatMMSS((int)(mediaModal.totalSec + 0.5), tc + 6, sizeof(tc) - 6);
            tc[5] = ' ';
            float tcW = TextSize(tc, 12.0f, 400, true).x + S(4.0f);
            float volW = S(96.0f);
            float rightGroupW = S(16.0f) + S(8.0f) + volW;                  // speaker + volume
            float barEnd = rightX - (S(17.0f) + S(14.0f) + S(17.0f)) - S(14.0f);
            float scrubW = barEnd - x - tcW - rightGroupW - S(14.0f) - S(4.0f) - S(8.0f);
            float t01 = (mediaModal.totalSec > 0.0) ? (float)(mediaModal.currentSec / mediaModal.totalSec) : 0.0f;
            if (PlayerSlider("scrub", ImVec2(x, cy - S(8.0f)), scrubW, &t01, pal.PlayerTrack, pal.Accent))
            {
                mediaModal.currentSec = t01 * mediaModal.totalSec;
                InOverlayVideoPlayer& player = GalleryMediaManager::GetVideoPlayer();
                player.Seek(mediaModal.currentSec);
            }
            x += scrubW + S(4.0f);
            DrawText(dl, ImVec2(x, cy - S(12.0f * 1.21f) * 0.5f), tc, 12.0f, pal.TextGray300, 400, true, -0.2f);
            x += tcW + S(4.0f);

            // speaker + volume
            {
                float sx = x + S(4.0f);
                ImGui::PushID("mmMute");
                ImGui::SetCursorScreenPos(ImVec2(sx, cy - S(8.0f)));
                ImGui::InvisibleButton("mute", ImVec2(S(16.0f), S(16.0f)));
                bool hov2 = ImGui::IsItemHovered();
                if (hov2 && ImGui::IsMouseReleased(0))
                {
                    mediaModal.isMuted = !mediaModal.isMuted;
                    if (mediaModal.isMuted) mediaModal.volume = 0;
                    else if (mediaModal.volume == 0) mediaModal.volume = 100;
                    GalleryMediaManager::GetVideoPlayer().SetVolume(mediaModal.volume, mediaModal.isMuted);
                    if (host) host->SetPlayerVolume(mediaModal.volume);
                }
                ImU32 sc = hov2 ? pal.TextWhite : pal.TextGray300;
                if (mediaModal.isMuted || mediaModal.volume == 0)
                    icons::SpeakerMuted(dl, ImVec2(sx, cy - S(8.0f)), S(16.0f), sc);
                else
                    icons::Speaker(dl, ImVec2(sx, cy - S(8.0f)), S(16.0f), sc);
                ImGui::PopID();
                float v01 = mediaModal.isMuted ? 0.0f : (float)mediaModal.volume / 100.0f;
                float vx0 = sx + S(16.0f) + S(8.0f);
                if (PlayerSlider("mvol", ImVec2(vx0, cy - S(8.0f)), volW, &v01, pal.PlayerTrack, pal.Accent))
                {
                    mediaModal.volume = (int)(v01 * 100.0f + 0.5f);
                    mediaModal.isMuted = mediaModal.volume == 0;
                    GalleryMediaManager::GetVideoPlayer().SetVolume(mediaModal.volume, mediaModal.isMuted);
                    if (host) host->SetPlayerVolume(mediaModal.volume);
                }
            }
        }
        else
        {
            DrawText(dl, ImVec2(x, cy - S(12.0f * 1.21f) * 0.5f), "Screenshot preview", 12.0f, pal.Text8d);
        }

        // right: folder + trash
        {
            const uint64_t curItemId = it->id;
            const std::string curFilePath = it->filePath;
            float tx = rightX - S(17.0f);
            ImGui::PushID("mmTrash");
            ImGui::SetCursorScreenPos(ImVec2(tx, cy - S(8.5f)));
            ImGui::InvisibleButton("trash", ImVec2(S(17.0f), S(17.0f)));
            bool hov = ImGui::IsItemHovered();
            if (hov && ImGui::IsMouseReleased(0))
            {
                GalleryMediaManager::GetVideoPlayer().Close();
                mediaModal.open = false;
                mediaModal.isPlaying = false;
                if (host)
                {
                    host->DeleteGalleryItem(curItemId);
                }
                else
                {
                    std::error_code ec;
                    if (!curFilePath.empty())
                    {
                        std::filesystem::remove(std::filesystem::u8path(curFilePath), ec);
                        GalleryMediaManager::InvalidateThumbnail(curFilePath);
                    }
                    for (size_t q = 0; q < galleryItems.size(); q++)
                        if (galleryItems[q].id == curItemId) { galleryItems.erase(galleryItems.begin() + (long)q); break; }
                }
                EnqueueNotification("Deleted file permanently", NotifIcon::Record);
            }
            icons::Trash(dl, ImVec2(tx, cy - S(8.5f)), S(17.0f), hov ? pal.TextWhite : pal.TextGray300);
            ImGui::PopID();

            float fx = tx - S(14.0f) - S(17.0f);
            ImGui::PushID("mmFolder");
            ImGui::SetCursorScreenPos(ImVec2(fx, cy - S(8.5f)));
            ImGui::InvisibleButton("folder", ImVec2(S(17.0f), S(17.0f)));
            bool hov2 = ImGui::IsItemHovered();
            if (hov2 && ImGui::IsMouseReleased(0))
            {
                if (host) host->OpenFileLocation(curItemId);
                EnqueueNotification("Opened folder in Explorer", NotifIcon::Record);
            }
            icons::FolderOpen(dl, ImVec2(fx, cy - S(8.5f)), S(17.0f), hov2 ? pal.TextWhite : pal.TextGray300);
            ImGui::PopID();
        }
    }
    ImGui::End();
    ImGui::PopStyleVar();
}

} // namespace ov
