// ============================================================================
//  overlay/OverlayCaptureViews.cpp — HUD / Audio / Video-capture settings
//  views of the modal panel (dropdown-ified controls, tick-bar sliders,
//  auto-segment card).
// ============================================================================
#include "OverlayApp.h"
#include <cstdio>
#include <cstdlib>

namespace ov {

// ---------------------------------------------------------------------------
// grid-cols-12 helper: 4 label cols + 8 control cols, items-center
// ---------------------------------------------------------------------------
static void Grid48(float contentW, float* labelW, float* ctrlW)
{
    *labelW = contentW * (4.0f / 12.0f);
    *ctrlW  = contentW - *labelW;
}
static void Grid39(float contentW, float* labelW, float* ctrlW)
{
    *labelW = contentW * (3.0f / 12.0f);
    *ctrlW  = contentW - *labelW;
}

// ===========================================================================
//  SUB-VIEW: HUD (preview + corner/size sliders + alignment + indicators)
// ===========================================================================
void OverlayApp::SubHud(float contentW)
{
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImVec2 origin = ImGui::GetCursorScreenPos();
    float y = origin.y;

    // --- 1. Preview ---
    DrawText(dl, ImVec2(origin.x, y + (S(LineH(13.5f)) - S(13.5f * 1.21f)) * 0.5f),
             "Preview", 13.5f, pal.TextB5, 700);
    y += S(LineH(13.5f)) + S(8.0f);
    {
        ImVec2 bmin(origin.x, y), bmax(origin.x + contentW, y + S(212.0f));
        dl->AddRectFilled(bmin, bmax, pal.HudPreviewBg, S(5.0f));
        dl->AddRect(bmin, bmax, pal.BorderWhite10, S(5.0f), 0, S(1.0f));
        if (hudConfig.enabled)
        {
            int previewTile = (hudConfig.size * 78 + 50) / 100;       // round(size*0.78)
            if (previewTile < 10) previewTile = 10;
            ImVec2 stack = HudStackSize(previewTile, hudConfig.vertical, 4.0f);
            if (stack.x > 0.0f)
            {
                float fx = (float)hudConfig.posX / 100.0f, fy = (float)hudConfig.posY / 100.0f;
                float availW = (bmax.x - bmin.x) - stack.x;
                float availH = (bmax.y - bmin.y) - stack.y;
                if (availW < 0.0f) availW = 0.0f;
                if (availH < 0.0f) availH = 0.0f;
                ImVec2 pos(bmin.x + availW * fx, bmin.y + availH * fy);
                HudTiles(dl, pos, previewTile, hudConfig.vertical, 4.0f, true);
            }
        }
        y += S(212.0f) + S(20.0f);                                    // space-y-5
    }

    // --- 2. Position & size sliders ---
    {
        static const char* sizeLabels[5] = { "12px", "24px", "36px", "48px", "56px" };
        static const int sizeTickValues[5] = { 12, 24, 36, 48, 56 };
        y += S(4.0f);

        // --- Show HUD widget toggle ---
        {
            float rowH = S(34.0f);
            float labelY = y + (rowH - S(LineH(13.5f))) * 0.5f;
            DrawText(dl, ImVec2(origin.x, labelY + (S(LineH(13.5f)) - S(13.5f * 1.21f)) * 0.5f),
                     "Show HUD widget", 13.5f, pal.TextWhite, 700);
            if (OnOffToggle("hudEnableToggle", ImVec2(origin.x + contentW - S(74.0f), y), hudConfig.enabled, pal.Accent))
            {
                hudConfig.enabled = !hudConfig.enabled;
                if (host) host->SetHudConfig(hudConfig);
                SaveConfig();
            }
            y += rowH + S(16.0f);
        }

        // --- Horizontal position ---
        {
            float rowH = S(LineH(13.5f));
            DrawText(dl, ImVec2(origin.x, y + (rowH - S(13.5f * 1.21f)) * 0.5f),
                     "Horizontal position", 13.5f, pal.TextWhite, 600);
            y += rowH + S(10.0f);

            float valBoxW = S(48.0f);
            float sliderW = contentW - valBoxW - S(16.0f);

            float t = (float)hudConfig.posX / 100.0f;
            if (PositionSlider("hudPosX", ImVec2(origin.x, y), sliderW, &t, pal.SliderTrack, pal.Accent))
            {
                hudConfig.posX = (int)(t * 100.0f + 0.5f);
                if (host) host->SetHudConfig(hudConfig);
                SaveConfig();
            }

            // Numeric value display on the right with bottom underline (matching user screenshot)
            char numStr[16];
            snprintf(numStr, sizeof(numStr), "%d", hudConfig.posX);
            float numW = TextSize(numStr, 13.0f, 600).x;
            float nx = origin.x + contentW - valBoxW;
            DrawText(dl, ImVec2(nx + (valBoxW - numW) * 0.5f, y + S(1.0f)), numStr, 13.0f, pal.TextWhite, 600);
            dl->AddLine(ImVec2(nx, y + S(18.0f)), ImVec2(nx + valBoxW, y + S(18.0f)), pal.BorderSubtle, S(1.0f));

            y += S(22.0f) + S(16.0f);
        }

        // --- Vertical position ---
        {
            float rowH = S(LineH(13.5f));
            DrawText(dl, ImVec2(origin.x, y + (rowH - S(13.5f * 1.21f)) * 0.5f),
                     "Vertical position", 13.5f, pal.TextWhite, 600);
            y += rowH + S(10.0f);

            float valBoxW = S(48.0f);
            float sliderW = contentW - valBoxW - S(16.0f);

            float t = (float)hudConfig.posY / 100.0f;
            if (PositionSlider("hudPosY", ImVec2(origin.x, y), sliderW, &t, pal.SliderTrack, pal.Accent))
            {
                hudConfig.posY = (int)(t * 100.0f + 0.5f);
                if (host) host->SetHudConfig(hudConfig);
                SaveConfig();
            }

            char numStr[16];
            snprintf(numStr, sizeof(numStr), "%d", hudConfig.posY);
            float numW = TextSize(numStr, 13.0f, 600).x;
            float nx = origin.x + contentW - valBoxW;
            DrawText(dl, ImVec2(nx + (valBoxW - numW) * 0.5f, y + S(1.0f)), numStr, 13.0f, pal.TextWhite, 600);
            dl->AddLine(ImVec2(nx, y + S(18.0f)), ImVec2(nx + valBoxW, y + S(18.0f)), pal.BorderSubtle, S(1.0f));

            y += S(22.0f) + S(16.0f);
        }

        // --- HUD size ---
        {
            float rowH = S(LineH(13.5f));
            DrawText(dl, ImVec2(origin.x, y + (rowH - S(13.5f * 1.21f)) * 0.5f), "HUD size:", 13.5f, pal.TextWhite, 700);
            char val[16];
            snprintf(val, sizeof(val), "%d px", hudConfig.size);
            float vw = TextSize(val, 12.5f, 600, true).x;
            DrawText(dl, ImVec2(origin.x + contentW - vw, y + (rowH - S(12.5f * 1.21f)) * 0.5f),
                     val, 12.5f, pal.Accent, 600, true);
            y += rowH + S(8.0f);

            TickSliderSpec spec;
            spec.vmin = 12; spec.vmax = 56; spec.step = 2; spec.tickCount = 5;
            spec.tickValues = sizeTickValues;
            spec.baseline = 17.0f;
            spec.tickLabels = sizeLabels;
            spec.tickLabelCount = 5;
            int sizeV = hudConfig.size;
            if (TickSlider("hudSize", ImVec2(origin.x, y), contentW, &sizeV, spec,
                           pal.SliderTrack, pal.SliderThumb, pal.Accent, pal.SliderTick, pal.TextB5))
            {
                hudConfig.size = sizeV;
                if (host) host->SetHudConfig(hudConfig);
                SaveConfig();
            }
            y += S(spec.baseline + 16.0f + 15.75f) + S(20.0f);
        }
        y += S(4.0f);                                                 // alignment block pt-1
    }

    // --- 3. Alignment select ---
    {
        static const SelectOption alignOpts[2] = { { "Vertical", 0 }, { "Horizontal", 1 } };
        float labelW, ctrlW;
        Grid48(contentW, &labelW, &ctrlW);
        float rowH = S(36.0f);
        float labelY = y + (rowH - S(LineH(13.5f))) * 0.5f;
        DrawText(dl, ImVec2(origin.x, labelY + (S(LineH(13.5f)) - S(13.5f * 1.21f)) * 0.5f),
                 "Alignment:", 13.5f, pal.TextWhite, 700);
        bool c = SelectControl("selAlign", ImVec2(origin.x + labelW, y), ImVec2(ctrlW, rowH),
                               alignOpts, 2, hudConfig.vertical ? 0 : 1, &selPopup, SEL_HUDALIGN,
                               pal.Accent, pal.Accent, 13.5f);
        if (c && selectGuard == SEL_HUDALIGN) { selectGuard = 0; selPopup.open = false; }
        y += rowH + S(20.0f);                                         // space-y-5
    }

    // --- 4. Indicators (2x2) ---
    {
        DrawText(dl, ImVec2(origin.x, y + (S(LineH(13.5f)) - S(13.5f * 1.21f)) * 0.5f),
                 "Indicators", 13.5f, pal.TextWhite, 700);
        y += S(LineH(13.5f)) + S(8.0f);
        struct Ind { bool HudConfig::*key; const char* label; };
        const Ind inds[4] = {
            { &HudConfig::showRec,    "Record" },
            { &HudConfig::showReplay, "Instant Replay" },
            { &HudConfig::showMic,    "Microphone" },
            { &HudConfig::showCam,    "Camera" },
        };
        float gap = S(10.0f);
        float bw = (contentW - gap) * 0.5f;
        for (int i = 0; i < 4; i++)
        {
            float bx = origin.x + (float)(i % 2) * (bw + gap);
            float by = y + (float)(i / 2) * (S(40.0f) + gap);
            bool on = hudConfig.*(inds[i].key);
            BtnVisuals v;
            v.bg = pal.TileBg;
            v.borderTh = on ? S(2.0f) : S(1.0f);
            v.border = on ? pal.Accent : pal.BorderSubtle;
            v.borderHover = pal.Accent;
            char id[32];
            snprintf(id, sizeof(id), "ind%d", i);
            if (FlatBtn(id, ImVec2(bx, by), ImVec2(bw, S(40.0f)), v))
            {
                hudConfig.*(inds[i].key) = !on;
                if (host) host->SetHudConfig(hudConfig);
                SaveConfig();
            }
            DrawTextIn(dl, ImVec2(bx + S(12.0f), by), ImVec2(bx + bw - S(40.0f), by + S(40.0f)),
                       inds[i].label, 12.5f, on ? pal.TextWhite : pal.TextGray400, ImVec2(0.0f, 0.5f));
            DrawTextIn(dl, ImVec2(bx + bw - S(44.0f), by), ImVec2(bx + bw - S(12.0f), by + S(40.0f)),
                       on ? "ON" : "OFF", 11.0f, on ? pal.Accent : pal.TextGray500, ImVec2(1.0f, 0.5f),
                       on ? 700 : 400);
        }
    }
}

// ===========================================================================
//  SUB-VIEW: AUDIO (Unified Audio Tracks: System, Mics, & Running Apps)
// ===========================================================================
void OverlayApp::SubAudio(float contentW)
{
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImVec2 origin = ImGui::GetCursorScreenPos();
    float y = origin.y;

    static const char* numerals[11] = { "0","10","20","30","40","50","60","70","80","90","100" };
    TickSliderSpec spec;
    spec.vmin = 0; spec.vmax = 100; spec.step = 1;
    spec.tickCount = 11;
    spec.tickLabels = numerals;
    spec.tickLabelCount = 11;
    spec.caption = "Percent";
    spec.baseline = 17.0f;

    float labelW, ctrlW;
    Grid39(contentW, &labelW, &ctrlW);

    if (audioTracks.empty())
    {
        AudioTrackSlot def{};
        def.sourceIdx = 0;
        def.type = TrackSourceType::Desktop;
        snprintf(def.name, sizeof(def.name), "System Audio");
        def.volume = 100;
        def.muted = false;
        audioTracks.push_back(def);
    }

    // --- Header: Audio tracks (N / 6) + Refresh + Add Track ---
    {
        float headerH = S(30.0f);
        char hdr[48];
        snprintf(hdr, sizeof(hdr), "Audio tracks (%d / %d)", (int)audioTracks.size(), kMaxAudioTracks);
        DrawText(dl, ImVec2(origin.x, y + (headerH - S(14.0f * 1.21f)) * 0.5f),
                 hdr, 14.0f, pal.TextWhite, 700);

        float addBtnW = S(108.0f);
        float refBtnW = S(78.0f);
        float gap = S(8.0f);

        bool canAdd = !Locked() && ((int)audioTracks.size() < kMaxAudioTracks);
        BtnVisuals av;
        av.bg = canAdd ? pal.Accent : pal.TileBg;
        av.bgHover = canAdd ? pal.AccentHover : pal.TileBg;
        av.borderTh = S(1.0f);
        av.border = canAdd ? pal.Accent : pal.BorderSubtle;
        av.borderHover = canAdd ? pal.AccentHover : pal.BorderSubtle;
        LabelSpec al;
        al.text = (int)audioTracks.size() >= kMaxAudioTracks ? "Max 6" : "+ Add Track";
        al.px = 12.0f;
        al.weight = 600;
        al.color = canAdd ? pal.TextWhite : pal.Text82;
        if (FlatBtn("btnAddTrack", ImVec2(origin.x + contentW - addBtnW, y), ImVec2(addBtnW, headerH), av, &al, canAdd))
        {
            AudioTrackSlot slot{};
            slot.sourceIdx = 0;
            slot.type = TrackSourceType::Desktop;
            snprintf(slot.name, sizeof(slot.name), "System Audio");
            slot.volume = 100;
            slot.muted = false;
            audioTracks.push_back(slot);
            SaveConfig();
        }

        // Refresh button scans live running audio apps & connected microphones
        BtnVisuals rv;
        rv.bg = pal.TileBg2;
        rv.bgHover = pal.GrayBtnBg;
        rv.borderTh = S(1.0f);
        rv.border = pal.BorderSubtle;
        rv.borderHover = pal.Accent;
        LabelSpec rl;
        rl.text = "Refresh";
        rl.px = 11.5f;
        rl.weight = 600;
        rl.color = pal.TextCf;
        if (FlatBtn("btnRefreshAudio", ImVec2(origin.x + contentW - addBtnW - gap - refBtnW, y), ImVec2(refBtnW, headerH), rv, &rl, true))
        {
            RefreshAudioSources();
        }

        y += headerH + S(6.0f);
    }

    DrawText(dl, ImVec2(origin.x, y + (S(LineH(11.5f)) - S(11.5f * 1.21f)) * 0.5f),
             "Each track is recorded as a separate audio stream. Pick System Audio, a Microphone, or any running app.",
             11.5f, pal.Text82);
    y += S(LineH(11.5f)) + S(12.0f);

    if (Locked())
    {
        icons::WarningTriangle(dl, ImVec2(origin.x + S(4.0f), y + S(2.0f)), S(22.0f), pal.WarnAmber, IM_COL32(0, 0, 0, 0));
        WordWrap(dl, ImVec2(origin.x + S(34.0f), y), contentW - S(38.0f),
                 "Stop recording and Instant Replay to add, remove, or change audio track sources. Volume and Mute remain live.",
                 12.5f, pal.Text92, 2);
        y += S(12.5f * 1.375f * 2.0f) + S(10.0f);
    }

    // --- Track Cards (1..6) ---
    {
        const SelectOption* opts = audioSourceSelectOpts.empty() ? nullptr : audioSourceSelectOpts.data();
        int optCount = (int)audioSourceSelectOpts.size();
        static const SelectOption defaultOpt = { "System Audio (All Speakers)", 0 };
        if (optCount == 0)
        {
            opts = &defaultOpt;
            optCount = 1;
        }

        int removeIdx = -1;
        for (size_t t = 0; t < audioTracks.size(); ++t)
        {
            AudioTrackSlot& slot = audioTracks[t];
            float cardStartY = y;
            float cardPad = S(12.0f);
            float innerX = origin.x + cardPad;
            float innerW = contentW - cardPad * 2.0f;
            float iLabelW, iCtrlW;
            Grid39(innerW, &iLabelW, &iCtrlW);

            float topBarH = S(28.0f);
            float rowH = S(32.0f);
            bool appOffline = (slot.type == TrackSourceType::RunningApp && slot.sourceIdx < 0);
            float extraHintH = appOffline ? (S(LineH(11.0f)) + S(4.0f)) : 0.0f;
            float cardH = cardPad + topBarH + S(8.0f) + rowH + extraHintH + S(14.0f) +
                          TickSliderHeight(spec) + cardPad;

            dl->AddRectFilled(ImVec2(origin.x, cardStartY), ImVec2(origin.x + contentW, cardStartY + cardH), pal.TileBg2, S(4.0f));
            CrispBorder(dl, ImVec2(origin.x, cardStartY), ImVec2(contentW, cardH), S(1.0f), pal.BorderDark);

            y += cardPad;

            // Header: Track # badge + kind pill + Mute + Remove
            bool isMicTrack = (slot.type == TrackSourceType::Microphone);
            bool effectiveMuted = slot.muted || (isMicTrack && systemSoundOnly);

            char tTitle[32];
            snprintf(tTitle, sizeof(tTitle), "Track %d", (int)t + 1);
            float badgeW = S(58.0f);
            dl->AddRectFilled(ImVec2(innerX, y + S(3.0f)), ImVec2(innerX + badgeW, y + topBarH - S(3.0f)),
                              effectiveMuted ? pal.BorderSubtle : pal.Accent, S(3.0f));
            DrawTextIn(dl, ImVec2(innerX, y + S(3.0f)), ImVec2(innerX + badgeW, y + topBarH - S(3.0f)),
                       tTitle, 11.5f, pal.TextWhite, ImVec2(0.5f, 0.5f), 700);

            const char* kindTag = (slot.type == TrackSourceType::Desktop) ? "SYSTEM"
                                : (slot.type == TrackSourceType::Microphone) ? "MIC"
                                : "APP";
            DrawText(dl, ImVec2(innerX + badgeW + S(8.0f), y + (topBarH - S(11.0f * 1.21f)) * 0.5f),
                     kindTag, 11.0f, pal.Text82, 600);

            float rightCursor = innerX + innerW;
            if (audioTracks.size() > 1)
            {
                float rmW = S(68.0f);
                rightCursor -= rmW;
                BtnVisuals rmv;
                rmv.bg = pal.TileBg;
                rmv.bgHover = pal.GrayBtnBg;
                rmv.borderTh = S(1.0f);
                rmv.border = pal.BorderSubtle;
                rmv.borderHover = pal.Accent;
                LabelSpec rml; rml.text = "Remove"; rml.px = 11.0f; rml.color = pal.TextGray300;
                char rmId[32]; snprintf(rmId, sizeof(rmId), "rmTrack%zu", t);
                if (FlatBtn(rmId, ImVec2(rightCursor, y), ImVec2(rmW, topBarH), rmv, &rml, !Locked()))
                {
                    removeIdx = (int)t;
                }
                rightCursor -= S(8.0f);
            }

            {
                float mtW = S(68.0f);
                rightCursor -= mtW;
                BtnVisuals mv;
                mv.bg = slot.muted ? pal.Accent : pal.TileBg;
                mv.bgHover = slot.muted ? pal.AccentHover : pal.GrayBtnBg;
                mv.borderTh = S(1.0f);
                mv.border = slot.muted ? pal.Accent : pal.BorderSubtle;
                mv.borderHover = pal.Accent;
                LabelSpec ml; ml.text = slot.muted ? "Muted" : "Mute"; ml.px = 11.0f; ml.color = pal.TextWhite;
                char mtId[32]; snprintf(mtId, sizeof(mtId), "muteTrack%zu", t);
                if (FlatBtn(mtId, ImVec2(rightCursor, y), ImVec2(mtW, topBarH), mv, &ml, true))
                {
                    slot.muted = !slot.muted;
                    if (host) host->SetTrackState((int)t, slot.volume, slot.muted);
                    SaveConfig();
                }
            }

            y += topBarH + S(8.0f);

            // Source dropdown (System Audio / Microphones / Running Apps)
            int selId = SEL_TRACKSRC1 + (int)t;
            char selCtrlId[32]; snprintf(selCtrlId, sizeof(selCtrlId), "selTrackSrc%zu", t);
            DrawText(dl, ImVec2(innerX, y + (rowH - S(LineH(13.0f))) * 0.5f + (S(LineH(13.0f)) - S(13.0f * 1.21f)) * 0.5f),
                     "Source:", 13.0f, effectiveMuted ? pal.Text82 : pal.TextCf);

            int displayIdx = (slot.sourceIdx >= 0 && slot.sourceIdx < optCount) ? slot.sourceIdx : 0;
            bool c = SelectControl(selCtrlId, ImVec2(innerX + iLabelW, y), ImVec2(iCtrlW, rowH),
                                   opts, optCount, displayIdx, &selPopup, selId,
                                   pal.Accent, pal.Accent, 12.5f, !Locked());
            if (c && selectGuard == selId) { selectGuard = 0; selPopup.open = false; }
            y += rowH;

            if (appOffline)
            {
                char offMsg[192];
                snprintf(offMsg, sizeof(offMsg), "Saved app '%s' is not currently running with audio (click Refresh after launching it).",
                         slot.name);
                y += S(4.0f);
                DrawText(dl, ImVec2(innerX + iLabelW, y + (S(LineH(11.0f)) - S(11.0f * 1.21f)) * 0.5f),
                         offMsg, 11.0f, pal.WarnAmber);
                y += S(LineH(11.0f));
            }
            y += S(14.0f);

            // Volume slider (0..100%)
            bool sliderActive = !effectiveMuted;
            ImU32 sTextCol = sliderActive ? pal.TextCf : pal.Text82;
            ImU32 sTrkCol  = sliderActive ? pal.SliderTrack : pal.BorderSubtle;
            ImU32 sThmCol  = sliderActive ? pal.SliderThumb : pal.BorderSubtle;
            ImU32 sAccCol  = sliderActive ? pal.Accent : pal.BorderSubtle;
            ImU32 sNumCol  = sliderActive ? pal.TextB5 : pal.Text82;

            DrawText(dl, ImVec2(innerX, y + S(4.0f) + (S(LineH(13.0f)) - S(13.0f * 1.21f)) * 0.5f), "Volume:", 13.0f, sTextCol);
            char volId[32]; snprintf(volId, sizeof(volId), "slTrackVol%zu", t);
            if (TickSlider(volId, ImVec2(innerX + iLabelW, y), iCtrlW, &slot.volume, spec,
                           sTrkCol, sThmCol, sAccCol, pal.SliderTick, sNumCol, sliderActive))
            {
                if (host) host->SetTrackState((int)t, slot.volume, slot.muted);
                SaveConfig();
            }

            y = cardStartY + cardH + S(12.0f);
        }

        if (removeIdx >= 0 && removeIdx < (int)audioTracks.size() && audioTracks.size() > 1)
        {
            audioTracks.erase(audioTracks.begin() + removeIdx);
            SaveConfig();
        }
    }

    y += S(8.0f);

    // --- Quick global mic mute toggle ---
    {
        float rowH = S(34.0f);
        DrawText(dl, ImVec2(origin.x, y + (rowH - S(13.5f * 1.21f)) * 0.5f),
                 "Mute all microphone tracks:", 13.5f, pal.TextCf);
        float tw = S(74.0f);
        if (OnOffToggle("toggleSysSoundOnly", ImVec2(origin.x + contentW - tw, y), systemSoundOnly, pal.Accent))
        {
            SetSystemSoundOnly(!systemSoundOnly);
        }
        y += rowH + S(4.0f);
        DrawText(dl, ImVec2(origin.x, y + (S(LineH(11.5f)) - S(11.5f * 1.21f)) * 0.5f),
                 systemSoundOnly ? "All Microphone tracks are muted globally (PTT / System-only)."
                                 : "Microphone tracks follow their own Mute button and Push-to-Talk mode.",
                 11.5f, pal.Text82);
        y += S(LineH(11.5f)) + S(20.0f);
    }

    // --- Audio Codec ---
    {
        LockAlpha lock(Locked());
        float codecY0 = y;
        static const SelectOption codecOpts[5] = {
            { "AAC (Standard, 192 kbps)", 0 },
            { "Opus (Low Latency, 160 kbps)", 1 },
            { "FLAC (Lossless Audio)", 2 },
            { "MP3 (Legacy, 192 kbps)", 3 },
            { "PCM (Uncompressed 16-bit)", 4 }
        };
        float codecRowH = S(36.0f);
        float codecLabelY = y + (codecRowH - S(LineH(13.5f))) * 0.5f;
        DrawText(dl, ImVec2(origin.x, codecLabelY + (S(LineH(13.5f)) - S(13.5f * 1.21f)) * 0.5f),
                 "Audio codec:", 13.5f, pal.TextCf);
        int codecIdx = (int)audioCodec;
        bool cCodec = SelectControl("selAudioCodec", ImVec2(origin.x + labelW, y), ImVec2(ctrlW, codecRowH),
                                    codecOpts, 5, codecIdx, &selPopup, SEL_AUDIOCODEC,
                                    pal.Accent, pal.Accent, 13.0f, !Locked());
        if (cCodec && selectGuard == SEL_AUDIOCODEC) { selectGuard = 0; selPopup.open = false; }
        y += codecRowH + S(10.0f);
        const char* aDesc = "AAC is universally compatible across all video editors, players, and social media platforms.";
        if (codecIdx == 1) aDesc = "Opus delivers crystal-clear audio with superior voice compression and ultra-low latency (great for MKV/WebM).";
        else if (codecIdx == 2) aDesc = "FLAC captures bit-exact lossless audio compression (best paired with MKV).";
        else if (codecIdx == 3) aDesc = "MP3 provides wide compatibility with older media players and audio tools.";
        else if (codecIdx == 4) aDesc = "PCM stores raw uncompressed 48 kHz 16-bit audio with zero CPU overhead (best with MOV/MKV).";
        DrawText(dl, ImVec2(origin.x, y + (S(LineH(11.5f)) - S(11.5f * 1.21f)) * 0.5f),
                 aDesc, 11.5f, pal.Text82);
        if (Locked()) LockedDim(dl, ImVec2(origin.x, codecY0), ImVec2(origin.x + contentW, y + S(LineH(11.5f))), pal.PanelBg);
    }
}

// ===========================================================================
//  SUB-VIEW: VIDEO CAPTURE
// ===========================================================================
void OverlayApp::SubVideo(float contentW)
{
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImVec2 origin = ImGui::GetCursorScreenPos();
    float y = origin.y;

    // --- locked warning banner (bg #161a1d, 1px #343b40, p-12) ---
    if (Locked())
    {
        const char* msg;
        if (isInstantReplay && isRecording)
            msg = "Instant Replay and Recording are active. Turn both off to configure Instant Replay length, FPS, or bitrate.";
        else if (isInstantReplay)
            msg = "Turn off Instant Replay on the main overlay to adjust Instant Replay length and video settings.";
        else
            msg = "Stop recording on the main overlay to adjust Instant Replay length and video capture settings.";
        float textW = contentW - S(12.0f) * 2.0f - S(20.0f) - S(12.0f);
        float lines = 2.0f;                    // the locked messages wrap to 2 lines at 490px
        {
            ImFont* f = Font(12.5f);
            float w = f ? f->CalcTextSizeA(FontPx(12.5f), FLT_MAX, -1.0f, msg).x : 0.0f;
            lines = (w > textW) ? 2.0f : 1.0f;
        }
        float bh = S(12.0f) + lines * S(12.5f * 1.375f) + S(12.0f) + S(2.0f);
        dl->AddRectFilled(ImVec2(origin.x, y), ImVec2(origin.x + contentW, y + bh), pal.TileBg2);
        CrispBorder(dl, ImVec2(origin.x, y), ImVec2(contentW, bh), S(1.0f), pal.BorderSubtle);
        icons::WarningTriangle(dl, ImVec2(origin.x + S(12.0f), y + S(14.0f)), S(20.0f), pal.WarnAmber, pal.TileBg2);
        WordWrap(dl, ImVec2(origin.x + S(44.0f), y + S(12.0f)), textW, msg, 12.5f, pal.Text92, 2);
        y += bh + S(16.0f);                    // mb-4
    }

    LockAlpha lock(Locked());
    float ctrlY0 = y;                      // locked-control wrapper start (.locked-control)

    // --- Instant Replay length box (p-16, bg #161a1d, border #2d3338) ---
    {
        dl->AddRectFilled(ImVec2(origin.x, y), ImVec2(origin.x + contentW, y + S(151.3f)), pal.TileBg2);
        CrispBorder(dl, ImVec2(origin.x, y), ImVec2(contentW, S(151.3f)), S(1.0f), pal.BorderDark);
        float ix = origin.x + S(16.0f), iw = contentW - S(32.0f);
        DrawText(dl, ImVec2(ix, y + S(17.0f) + (S(20.25f) - S(13.5f * 1.21f)) * 0.5f),
                 "Instant Replay length:", 13.5f, pal.TextWhite, 700);
        {
            float tw = TextSize(replayLenLabel, 13.5f, 700).x;
            DrawText(dl, ImVec2(ix + iw - tw, y + S(17.0f) + (S(20.25f) - S(16.3f)) * 0.5f),
                     replayLenLabel, 13.5f, pal.Accent, 700);
        }
        static const int replayTickValues[5] = { 1, 5, 10, 15, 20 };
        static const char* labels[5] = { "1 min", "5 min", "10 min", "15 min", "20 min" };
        TickSliderSpec spec;
        spec.vmin = 1; spec.vmax = 20; spec.step = 1; spec.tickCount = 5;
        spec.baseline = 14.0f;
        spec.tickLabels = labels;
        spec.tickLabelCount = 5;
        spec.tickValues = replayTickValues;
        int mins = videoConfig.replayLengthMins;
        if (mins < 1) mins = 1;
        if (mins > 20) mins = 20;
        if (TickSlider("replayLen", ImVec2(ix, y + S(49.25f)), iw, &mins, spec,
                       pal.SliderTrack, pal.SliderThumb, pal.Accent, pal.SliderTick, pal.TextB5, !Locked()))
        {
            videoConfig.replayLengthMins = mins;
            RecalcDiskSpace();
            if (host) host->SetVideoConfig(videoConfig);
            SaveConfig();
        }
        dl->AddRectFilled(ImVec2(ix, y + S(105.25f)), ImVec2(ix + iw, y + S(106.25f)), pal.BorderWhite10);
        DrawText(dl, ImVec2(ix, y + S(116.25f) + (S(18.0f) - S(12.0f * 1.21f)) * 0.5f),
                 "Estimated disk space required:", 12.0f, pal.Text8d);
        {
            float dw = TextSize(diskLabel, 12.0f, 700, true).x;
            DrawText(dl, ImVec2(ix + iw - dw, y + S(116.25f) + (S(18.0f) - S(14.5f)) * 0.5f),
                     diskLabel, 12.0f, pal.TextWhite, 700, true);
        }
        y += S(151.3f) + S(16.0f);             // space-y-4
    }

    // --- Capture source select (WGC dGPU Display / DXGI Display / Specific Window) ---
    {
        static const SelectOption capSourceOpts[3] = {
            { "Entire Monitor (WGC - Best FPS / dGPU)", 2 },
            { "Entire Monitor (DXGI - Win10 no border)", 0 },
            { "Specific Window (WGC Game/App)", 1 }
        };
        float labelW, ctrlW;
        Grid48(contentW, &labelW, &ctrlW);
        float rowH = S(36.0f);
        float labelY = y + (rowH - S(LineH(13.5f))) * 0.5f;
        DrawText(dl, ImVec2(origin.x, labelY + (S(LineH(13.5f)) - S(13.5f * 1.21f)) * 0.5f),
                 "Capture source:", 13.5f, pal.TextCf);
        bool c = SelectControl("selCapSource", ImVec2(origin.x + labelW, y), ImVec2(ctrlW, rowH),
                               capSourceOpts, 3, (int)videoConfig.captureSource, &selPopup, SEL_CAPSOURCE,
                               pal.Accent, pal.Accent, 12.5f, !Locked());
        if (c && selectGuard == SEL_CAPSOURCE) { selectGuard = 0; selPopup.open = false; }
        y += rowH + S(16.0f);

        // Hardware encoder selector (Auto prefers dedicated GPU / NVENC on muxless laptops)
        {
            static const SelectOption encOpts[4] = {
                { "Auto (Prefer dGPU / NVENC)", 0 },
                { "AMD AMF (Radeon)", 1 },
                { "NVIDIA NVENC (GeForce)", 2 },
                { "Intel Quick Sync (QSV)", 3 }
            };
            float encLabelY = y + (rowH - S(LineH(13.5f))) * 0.5f;
            DrawText(dl, ImVec2(origin.x, encLabelY + (S(LineH(13.5f)) - S(13.5f * 1.21f)) * 0.5f),
                     "GPU encoder:", 13.5f, pal.TextCf);
            bool ce = SelectControl("selEncoder", ImVec2(origin.x + labelW, y), ImVec2(ctrlW, rowH),
                                    encOpts, 4, videoConfig.encoderBackend, &selPopup, SEL_ENCODER,
                                    pal.Accent, pal.Accent, 12.5f, !Locked());
            if (ce && selectGuard == SEL_ENCODER) { selectGuard = 0; selPopup.open = false; }
            y += rowH + S(16.0f);
        }

        if (videoConfig.captureSource == CaptureSourceType::Display ||
            videoConfig.captureSource == CaptureSourceType::DisplayWgc)
        {
            float btnW = S(80.0f);
            float gap = S(8.0f);
            float monCtrlW = ctrlW - btnW - gap;

            float monLabelY = y + (rowH - S(LineH(13.5f))) * 0.5f;
            DrawText(dl, ImVec2(origin.x, monLabelY + (S(LineH(13.5f)) - S(13.5f * 1.21f)) * 0.5f),
                     "Display:", 13.5f, pal.TextCf);

            const SelectOption* dynamicMonOpts = monitorOptions.empty() ? nullptr : monitorOptions.data();
            int dynamicMonCount = (int)monitorOptions.size();
            static const SelectOption fallbackMonOpt = { "Primary Display (Auto)", -1 };
            if (dynamicMonCount == 0) { dynamicMonOpts = &fallbackMonOpt; dynamicMonCount = 1; }

            bool cm = SelectControl("selMonitor", ImVec2(origin.x + labelW, y), ImVec2(monCtrlW, rowH),
                                    dynamicMonOpts, dynamicMonCount, videoConfig.monitorIndex, &selPopup, SEL_MONITOR,
                                    pal.Accent, pal.Accent, 12.0f, !Locked());
            if (cm && selectGuard == SEL_MONITOR) { selectGuard = 0; selPopup.open = false; }

            ImVec2 refPos(origin.x + labelW + monCtrlW + gap, y);
            dl->AddRectFilled(refPos, ImVec2(refPos.x + btnW, refPos.y + rowH), pal.TileBg2);
            CrispBorder(dl, refPos, ImVec2(btnW, rowH), S(1.0f), pal.BorderDark);
            ImGui::SetCursorScreenPos(refPos);
            if (ImGui::InvisibleButton("btnRefMonitors", ImVec2(btnW, rowH)) && !Locked())
            {
                RefreshMonitorList();
            }
            bool hovRef = ImGui::IsItemHovered() && !Locked();
            if (hovRef)
                CrispBorder(dl, refPos, ImVec2(btnW, rowH), S(1.5f), pal.Accent);
            DrawTextIn(dl, refPos, ImVec2(refPos.x + btnW, refPos.y + rowH),
                       "Refresh", 12.5f, hovRef ? pal.Accent : pal.TextCf, ImVec2(0.5f, 0.5f), 600);

            y += rowH + S(16.0f);
        }

        if (videoConfig.captureSource == CaptureSourceType::Window)
        {
            float btnW = S(80.0f);
            float gap = S(8.0f);
            float winCtrlW = ctrlW - btnW - gap;

            float winLabelY = y + (rowH - S(LineH(13.5f))) * 0.5f;
            DrawText(dl, ImVec2(origin.x, winLabelY + (S(LineH(13.5f)) - S(13.5f * 1.21f)) * 0.5f),
                     "Target window:", 13.5f, pal.TextCf);

            const SelectOption* dynamicWinOpts = windowOptions.empty() ? nullptr : windowOptions.data();
            int dynamicWinCount = (int)windowOptions.size();
            static const SelectOption fallbackWinOpt = { "(No open game or window)", 0 };
            if (dynamicWinCount == 0) { dynamicWinOpts = &fallbackWinOpt; dynamicWinCount = 1; }

            bool cw = SelectControl("selWinTarget", ImVec2(origin.x + labelW, y), ImVec2(winCtrlW, rowH),
                                    dynamicWinOpts, dynamicWinCount, windowSelectIdx, &selPopup, SEL_WINDOWTARGET,
                                    pal.Accent, pal.Accent, 12.0f, !Locked());
            if (cw && selectGuard == SEL_WINDOWTARGET) { selectGuard = 0; selPopup.open = false; }

            // Refresh Button
            ImVec2 refPos(origin.x + labelW + winCtrlW + gap, y);
            dl->AddRectFilled(refPos, ImVec2(refPos.x + btnW, refPos.y + rowH), pal.TileBg2);
            CrispBorder(dl, refPos, ImVec2(btnW, rowH), S(1.0f), pal.BorderDark);
            ImGui::SetCursorScreenPos(refPos);
            if (ImGui::InvisibleButton("btnRefWindows", ImVec2(btnW, rowH)) && !Locked())
            {
                RefreshWindowList();
            }
            bool hovRef = ImGui::IsItemHovered() && !Locked();
            if (hovRef)
                CrispBorder(dl, refPos, ImVec2(btnW, rowH), S(1.5f), pal.Accent);
            DrawTextIn(dl, refPos, ImVec2(refPos.x + btnW, refPos.y + rowH),
                       "Refresh", 12.5f, hovRef ? pal.Accent : pal.TextCf, ImVec2(0.5f, 0.5f), 600);

            y += rowH + S(16.0f);
        }
    }

    // --- Quality select (4/8 grid) ---
    {
        static const SelectOption presetOpts[4] = { { "Low (15 Mbps)", 0 }, { "Medium (30 Mbps)", 1 },
                                                    { "High (50 Mbps)", 2 }, { "Custom", 3 } };
        float labelW, ctrlW;
        Grid48(contentW, &labelW, &ctrlW);
        float rowH = S(36.0f);
        float labelY = y + (rowH - S(LineH(13.5f))) * 0.5f;
        DrawText(dl, ImVec2(origin.x, labelY + (S(LineH(13.5f)) - S(13.5f * 1.21f)) * 0.5f),
                 "Quality:", 13.5f, pal.TextCf);
        bool c = SelectControl("selPreset", ImVec2(origin.x + labelW, y), ImVec2(ctrlW, rowH),
                               presetOpts, 4, (int)videoConfig.preset, &selPopup, SEL_PRESET,
                               pal.Accent, pal.Accent, 13.0f, !Locked());
        if (c && selectGuard == SEL_PRESET) { selectGuard = 0; selPopup.open = false; }
        y += rowH + S(16.0f);
    }

    // --- Resolution + Video format (2-col grid, gap-12) ---
    {
        static const SelectOption resOpts[5] = { { "In-game (Native)", 0 }, { "2160p 4K UHD", 1 },
                                                 { "1440p QHD", 2 }, { "1080p Full HD", 3 }, { "720p HD", 4 } };
        static const SelectOption codecOpts[4] = {
            { "HEVC (H.265)", 0 },
            { "H.264 (AVC)", 1 },
            { "AV1 (Next-Gen)", 2 },
            { "VP9 (WebM / Web)", 3 }
        };
        int curCodecIdx = 0;
        if (strcmp(videoConfig.codec, "H.264") == 0) curCodecIdx = 1;
        else if (strcmp(videoConfig.codec, "AV1") == 0) curCodecIdx = 2;
        else if (strcmp(videoConfig.codec, "VP9") == 0) curCodecIdx = 3;
        float gap = S(12.0f);
        float bw = (contentW - gap) * 0.5f;
        float blockH = S(LineH(13.5f)) + S(6.0f) + S(36.0f);
        DrawText(dl, ImVec2(origin.x, y + (S(LineH(13.5f)) - S(13.5f * 1.21f)) * 0.5f), "Resolution:", 13.5f, pal.TextCf);
        DrawText(dl, ImVec2(origin.x + bw + gap, y + (S(LineH(13.5f)) - S(13.5f * 1.21f)) * 0.5f), "Video format:", 13.5f, pal.TextCf);
        float selY = y + S(LineH(13.5f)) + S(6.0f);
        bool c1 = SelectControl("selRes", ImVec2(origin.x, selY), ImVec2(bw, S(36.0f)), resOpts, 5,
                                videoConfig.resolutionIdx, &selPopup, SEL_RES, pal.Accent, pal.Accent, 12.5f, !Locked());
        bool c2 = SelectControl("selCodec", ImVec2(origin.x + bw + gap, selY), ImVec2(bw, S(36.0f)), codecOpts, 4,
                                curCodecIdx, &selPopup, SEL_CODEC, pal.Accent, pal.Accent, 12.5f, !Locked());
        if (c1 && selectGuard == SEL_RES)   { selectGuard = 0; selPopup.open = false; }
        if (c2 && selectGuard == SEL_CODEC) { selectGuard = 0; selPopup.open = false; }
        y += blockH + S(16.0f);
    }

    // --- Frame rate + Rate control (2-col grid, gap-12) ---
    {
        static const SelectOption fpsOpts[4] = { { "30 FPS", 30 }, { "60 FPS", 60 }, { "120 FPS", 120 }, { "144 FPS", 144 } };
        static const SelectOption rcOpts[3] = {
            { "VBR (Variable)", 0 },
            { "CBR (Constant)", 1 },
            { "CQP (Quality)", 2 }
        };
        float gap = S(12.0f);
        float bw = (contentW - gap) * 0.5f;
        float blockH = S(LineH(13.5f)) + S(6.0f) + S(36.0f);
        DrawText(dl, ImVec2(origin.x, y + (S(LineH(13.5f)) - S(13.5f * 1.21f)) * 0.5f), "Frame rate:", 13.5f, pal.TextCf);
        DrawText(dl, ImVec2(origin.x + bw + gap, y + (S(LineH(13.5f)) - S(13.5f * 1.21f)) * 0.5f), "Rate control:", 13.5f, pal.TextCf);
        float selY = y + S(LineH(13.5f)) + S(6.0f);
        bool c1 = SelectControl("selFps", ImVec2(origin.x, selY), ImVec2(bw, S(36.0f)), fpsOpts, 4,
                                videoConfig.fps, &selPopup, SEL_FPS, pal.Accent, pal.Accent, 12.5f, !Locked());
        bool c2 = SelectControl("selRateCtrl", ImVec2(origin.x + bw + gap, selY), ImVec2(bw, S(36.0f)), rcOpts, 3,
                                (int)videoConfig.rateControl, &selPopup, SEL_RATECONTROL, pal.Accent, pal.Accent, 12.5f, !Locked());
        if (c1 && selectGuard == SEL_FPS)         { selectGuard = 0; selPopup.open = false; }
        if (c2 && selectGuard == SEL_RATECONTROL) { selectGuard = 0; selPopup.open = false; }
        y += blockH + S(16.0f);
    }

    // --- Bitrate / Constant Quality box (p-16) ---
    {
        bool isCqp = (videoConfig.rateControl == RateControlMode::CQP);
        dl->AddRectFilled(ImVec2(origin.x, y), ImVec2(origin.x + contentW, y + S(109.5f)), pal.TileBg2);
        CrispBorder(dl, ImVec2(origin.x, y), ImVec2(contentW, S(109.5f)), S(1.0f), pal.BorderDark);
        float ix = origin.x + S(16.0f), iw = contentW - S(32.0f);

        if (isCqp)
        {
            DrawText(dl, ImVec2(ix, y + S(17.0f) + (S(20.25f) - S(13.5f * 1.21f)) * 0.5f),
                     "Constant Quality (Target QP):", 13.5f, pal.TextWhite, 700);
            char qpStr[32];
            snprintf(qpStr, sizeof(qpStr), "%d QP", videoConfig.cqpQp);
            float tw = TextSize(qpStr, 13.5f, 700, true).x;
            DrawText(dl, ImVec2(ix + iw - tw, y + S(17.0f) + (S(20.25f) - S(16.3f)) * 0.5f),
                     qpStr, 13.5f, pal.Accent, 700, true);

            TickSliderSpec spec;
            spec.vmin = 14; spec.vmax = 34; spec.step = 1; spec.tickCount = 5;
            spec.baseline = 14.0f;
            static const char* qpLabels[5] = { "14 (Pristine)", "18", "23 (Default)", "28", "34 (Compact)" };
            spec.tickLabels = qpLabels;
            spec.tickLabelCount = 5;
            int qpVal = videoConfig.cqpQp;
            if (qpVal < 14) qpVal = 14;
            if (qpVal > 34) qpVal = 34;
            if (TickSlider("cqpQpSlider", ImVec2(ix, y + S(49.25f)), iw, &qpVal, spec,
                           pal.SliderTrack, pal.SliderThumb, pal.Accent, pal.SliderTick, pal.TextB5, !Locked()))
            {
                videoConfig.cqpQp = qpVal;
                videoConfig.preset = Quality::Custom;
                if (host) host->SetVideoConfig(videoConfig);
                SaveConfig();
            }
        }
        else
        {
            const char* rcTitle = (videoConfig.rateControl == RateControlMode::CBR) ? "Bitrate (Constant):" : "Bitrate (Variable target):";
            DrawText(dl, ImVec2(ix, y + S(17.0f) + (S(20.25f) - S(13.5f * 1.21f)) * 0.5f),
                     rcTitle, 13.5f, pal.TextWhite, 700);
            char mbps[24];
            snprintf(mbps, sizeof(mbps), "%d Mbps", videoConfig.bitrateMbps);
            float tw = TextSize(mbps, 13.5f, 700, true).x;
            DrawText(dl, ImVec2(ix + iw - tw, y + S(17.0f) + (S(20.25f) - S(16.3f)) * 0.5f),
                     mbps, 13.5f, pal.Accent, 700, true);

            TickSliderSpec spec;
            spec.vmin = 10; spec.vmax = 130; spec.step = 1; spec.tickCount = 7;
            spec.baseline = 14.0f;
            static const char* labels[7] = { "10", "30", "50", "70", "90", "110", "130 Mbps" };
            spec.tickLabels = labels;
            spec.tickLabelCount = 7;
            int mb = videoConfig.bitrateMbps;
            if (TickSlider("bitrate", ImVec2(ix, y + S(49.25f)), iw, &mb, spec,
                           pal.SliderTrack, pal.SliderThumb, pal.Accent, pal.SliderTick, pal.TextB5, !Locked()))
            {
                videoConfig.bitrateMbps = mb;
                videoConfig.preset = Quality::Custom;
                RecalcDiskSpace();
                if (host) host->SetVideoConfig(videoConfig);
                SaveConfig();
            }
        }
        y += S(109.5f) + S(16.0f);
    }

    // --- Container format + Color range (2-col grid, gap-12) ---
    {
        static const SelectOption containerOpts[5] = {
            { "MP4 (Standard)", 0 },
            { "MKV (Crash-proof)", 1 },
            { "MOV (QuickTime / Editing)", 2 },
            { "WebM (VP9/AV1 + Opus)", 3 },
            { "TS (MPEG-TS Stream)", 4 }
        };
        static const SelectOption rangeOpts[2] = {
            { "Limited (16-235)", 0 },
            { "Full RGB (0-255)", 1 }
        };
        float gap = S(12.0f);
        float bw = (contentW - gap) * 0.5f;
        float blockH = S(LineH(13.5f)) + S(6.0f) + S(36.0f);
        DrawText(dl, ImVec2(origin.x, y + (S(LineH(13.5f)) - S(13.5f * 1.21f)) * 0.5f), "Container format:", 13.5f, pal.TextCf);
        DrawText(dl, ImVec2(origin.x + bw + gap, y + (S(LineH(13.5f)) - S(13.5f * 1.21f)) * 0.5f), "Color range:", 13.5f, pal.TextCf);
        float selY = y + S(LineH(13.5f)) + S(6.0f);
        bool c1 = SelectControl("selContainer", ImVec2(origin.x, selY), ImVec2(bw, S(36.0f)), containerOpts, 5,
                                (int)videoConfig.containerType, &selPopup, SEL_CONTAINER, pal.Accent, pal.Accent, 12.5f, !Locked());
        bool c2 = SelectControl("selColorRange", ImVec2(origin.x + bw + gap, selY), ImVec2(bw, S(36.0f)), rangeOpts, 2,
                                (int)videoConfig.colorRange, &selPopup, SEL_COLORRANGE, pal.Accent, pal.Accent, 12.5f, !Locked());
        if (c1 && selectGuard == SEL_CONTAINER)  { selectGuard = 0; selPopup.open = false; }
        if (c2 && selectGuard == SEL_COLORRANGE) { selectGuard = 0; selPopup.open = false; }
        y += blockH + S(16.0f);
    }

    // --- Auto-segment box (p-14, space-y-12) ---
    {
        bool showTime = videoConfig.autoSegment == SegmentMode::Time;
        bool showSize = videoConfig.autoSegment == SegmentMode::Size;
        float innerY = y + S(1.0f) + S(14.0f);
        // browser-measured: 64px tall in Off mode; +47 when the input row shows
        float boxH = S(64.0f);
        if (showTime || showSize) boxH += S(10.0f) + S(1.0f) + S(36.0f);
        // select row (4/8 grid, label 13px semibold #cfd2d4, select h-34)
        {
            static const SelectOption segOpts[3] = { { "Off", 0 }, { "Time", 1 }, { "Size", 2 } };
            float labelW, ctrlW;
            Grid48(contentW, &labelW, &ctrlW);
            float rowH = S(34.0f);
            float labelY = innerY + (rowH - S(LineH(13.0f))) * 0.5f;
            DrawText(dl, ImVec2(origin.x + S(14.0f), labelY + (S(LineH(13.0f)) - S(13.0f * 1.21f)) * 0.5f),
                     "Auto-segment:", 13.0f, pal.TextCf, 600);
            bool c = SelectControl("selSeg", ImVec2(origin.x + S(14.0f) + labelW, innerY), ImVec2(contentW - S(28.0f) - labelW, rowH),
                                   segOpts, 3, (int)videoConfig.autoSegment, &selPopup, SEL_AUTOSEGMENT,
                                   pal.Accent, pal.Accent, 13.0f, !Locked());
            if (c && selectGuard == SEL_AUTOSEGMENT) { selectGuard = 0; selPopup.open = false; }
        }
        // input row
        if (showTime || showSize)
        {
            float ry = innerY + S(34.0f) + S(12.0f) + S(10.0f) + S(1.0f);
            dl->AddRectFilled(ImVec2(origin.x + S(14.0f), ry - S(11.0f)),
                              ImVec2(origin.x + contentW - S(14.0f), ry - S(10.0f)), pal.BorderWhite10);
            float unitW = S(130.0f);
            float inW = (contentW - S(28.0f)) - unitW - S(10.0f);
            char* buf = showTime ? segTimeBuf : segSizeBuf;
            ImVec2 vbPos(origin.x + S(14.0f), ry), vbSize(inW, S(36.0f));
            if (!Locked())
            {
                if (ValueBox(showTime ? "segTime" : "segSize", vbPos, vbSize, buf, 16,
                             RGB(0x0e, 0x10, 0x12), pal.BorderSubtle, pal.TextWhite, 13.0f))
                {
                    if (showTime) videoConfig.segTimeValue = std::max(1, atoi(buf));
                    else          videoConfig.segSizeValue = std::max(1, atoi(buf));
                    if (host) host->SetVideoConfig(videoConfig);
                }
            }
            else  // read-only value box (no item: keeps the locked look)
            {
                dl->AddRectFilled(vbPos, ImVec2(vbPos.x + vbSize.x, vbPos.y + vbSize.y), RGB(0x0e, 0x10, 0x12));
                CrispBorder(dl, vbPos, vbSize, S(1.0f), pal.BorderSubtle);
                DrawText(dl, ImVec2(vbPos.x + S(12.0f), vbPos.y + (vbSize.y - S(13.0f * 1.21f)) * 0.5f),
                         buf, 13.0f, pal.TextWhite, 400, true);
                ImGui::Dummy(vbSize);
            }
            // unit select
            if (showTime)
            {
                static const SelectOption unitOpts[3] = { { "hrs", 0 }, { "min", 1 }, { "sec", 2 } };
                bool c = SelectControl("segTimeUnit", ImVec2(origin.x + S(14.0f) + inW + S(10.0f), ry),
                                       ImVec2(unitW, S(36.0f)), unitOpts, 3, videoConfig.segTimeUnit,
                                       &selPopup, SEL_SEGTIME_UNIT, pal.Accent, pal.Accent, 13.0f, !Locked());
                if (c && selectGuard == SEL_SEGTIME_UNIT) { selectGuard = 0; selPopup.open = false; }
            }
            else
            {
                static const SelectOption unitOpts[2] = { { "MB", 0 }, { "GB", 1 } };
                bool c = SelectControl("segSizeUnit", ImVec2(origin.x + S(14.0f) + inW + S(10.0f), ry),
                                       ImVec2(unitW, S(36.0f)), unitOpts, 2, videoConfig.segSizeUnit,
                                       &selPopup, SEL_SEGSIZE_UNIT, pal.Accent, pal.Accent, 13.0f, !Locked());
                if (c && selectGuard == SEL_SEGSIZE_UNIT) { selectGuard = 0; selPopup.open = false; }
            }
        }
        y += boxH;
    }

    // .locked-control over the whole controls column
    if (Locked()) LockedDim(dl, ImVec2(origin.x, ctrlY0), ImVec2(origin.x + contentW, y), pal.PanelBg);
}

// ===========================================================================
//  SUB-VIEW: IMAGE CAPTURE
// ===========================================================================
void OverlayApp::SubImage(float contentW)
{
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImVec2 origin = ImGui::GetCursorScreenPos();
    float y = origin.y;

    float labelW, ctrlW;
    Grid39(contentW, &labelW, &ctrlW);

    // --- Image Format ---
    DrawText(dl, ImVec2(origin.x, y + (S(LineH(14.0f)) - S(14.0f * 1.21f)) * 0.5f),
             "Image format", 14.0f, pal.TextWhite, 700);
    y += S(LineH(14.0f)) + S(12.0f);

    static const SelectOption imgFmtOpts[3] = {
        { "PNG (Lossless, High Quality)", 0 },
        { "JPEG (Compressed, Compact)", 1 },
        { "BMP (Uncompressed Bitmap)", 2 }
    };
    float rowH = S(36.0f);
    DrawText(dl, ImVec2(origin.x, y + (rowH - S(LineH(13.5f))) * 0.5f), "Format:", 13.5f, pal.TextCf);
    bool cFmt = SelectControl("selImgFormat", ImVec2(origin.x + labelW, y), ImVec2(ctrlW, rowH),
                              imgFmtOpts, 3, (int)imageConfig.format, &selPopup, SEL_IMGFORMAT,
                              pal.Accent, pal.Accent, 13.0f, true);
    if (cFmt && selectGuard == SEL_IMGFORMAT) { selectGuard = 0; selPopup.open = false; }
    y += rowH + S(8.0f);

    const char* fmtDesc = "PNG captures lossless pixel-perfect frames with zero compression artifacts.";
    if (imageConfig.format == ImageFormat::JPG)
        fmtDesc = "JPEG provides lightweight file sizes ideal for Discord and instant sharing.";
    else if (imageConfig.format == ImageFormat::BMP)
        fmtDesc = "BMP saves uncompressed raw raster bitmaps.";
    DrawText(dl, ImVec2(origin.x, y + (S(LineH(11.5f)) - S(11.5f * 1.21f)) * 0.5f), fmtDesc, 11.5f, pal.Text82);
    y += S(LineH(11.5f)) + S(20.0f);

    // --- JPEG Quality Slider if JPEG is selected ---
    if (imageConfig.format == ImageFormat::JPG)
    {
        char qualLabel[32];
        snprintf(qualLabel, sizeof(qualLabel), "JPEG Quality: %d%%", imageConfig.jpgQuality);
        DrawText(dl, ImVec2(origin.x, y + (rowH - S(13.5f * 1.21f)) * 0.5f), qualLabel, 13.5f, pal.TextCf);
        float t = (float)(imageConfig.jpgQuality - 50) / 50.0f;
        if (PositionSlider("jpgQuality", ImVec2(origin.x + labelW, y + S(6.0f)), ctrlW, &t, pal.SliderTrack, pal.Accent))
        {
            imageConfig.jpgQuality = 50 + (int)(t * 50.0f + 0.5f);
            SaveConfig();
        }
        y += rowH + S(20.0f);
    }

    // --- Capture Mode ---
    DrawText(dl, ImVec2(origin.x, y + (S(LineH(14.0f)) - S(14.0f * 1.21f)) * 0.5f),
             "Capture mode", 14.0f, pal.TextWhite, 700);
    y += S(LineH(14.0f)) + S(12.0f);

    static const SelectOption capModeOpts[2] = {
        { "Full Screen (Entire Display)", 0 },
        { "Interactive Region (Sniper Crop Tool)", 1 }
    };
    DrawText(dl, ImVec2(origin.x, y + (rowH - S(LineH(13.5f))) * 0.5f), "Target:", 13.5f, pal.TextCf);
    bool cMode = SelectControl("selImgCapMode", ImVec2(origin.x + labelW, y), ImVec2(ctrlW, rowH),
                               capModeOpts, 2, imageConfig.captureMode, &selPopup, SEL_IMGCAPMODE,
                               pal.Accent, pal.Accent, 13.0f, true);
    if (cMode && selectGuard == SEL_IMGCAPMODE) { selectGuard = 0; selPopup.open = false; }
    y += rowH + S(8.0f);
    DrawText(dl, ImVec2(origin.x, y + (S(LineH(11.5f)) - S(11.5f * 1.21f)) * 0.5f),
             imageConfig.captureMode == 0
                 ? "Captures the entire active monitor display when triggered."
                 : "Dims the screen with sniper crosshairs to let you drag & select any custom rectangle.",
             11.5f, pal.Text82);
    y += S(LineH(11.5f)) + S(20.0f);

    // --- Interactive Sniper Trigger Button ---
    {
        BtnVisuals v;
        v.bg = pal.Accent;
        v.bgHover = pal.AccentHover;
        LabelSpec l;
        l.text = "Launch Interactive Region Sniper Now";
        l.px = 13.5f;
        l.weight = 700;
        l.color = pal.TextWhite;
        if (FlatBtn("btnLaunchSniper", ImVec2(origin.x, y), ImVec2(contentW, S(42.0f)), v, &l))
        {
            StartRegionSniper();
        }
        y += S(42.0f) + S(24.0f);
    }

    // --- Options: Clipboard, Cursor, Notification ---
    DrawText(dl, ImVec2(origin.x, y + (S(LineH(14.0f)) - S(14.0f * 1.21f)) * 0.5f),
             "Options", 14.0f, pal.TextWhite, 700);
    y += S(LineH(14.0f)) + S(14.0f);

    auto toggleRow = [&](const char* id, const char* label, bool& val, const char* desc) {
        float tRowH = S(32.0f);
        DrawText(dl, ImVec2(origin.x, y + (tRowH - S(13.5f * 1.21f)) * 0.5f), label, 13.5f, pal.TextCf);
        float tw = S(74.0f);
        if (OnOffToggle(id, ImVec2(origin.x + contentW - tw, y), val, pal.Accent))
        {
            val = !val;
            SaveConfig();
        }
        y += tRowH + S(2.0f);
        if (desc) {
            DrawText(dl, ImVec2(origin.x, y + (S(LineH(11.5f)) - S(11.5f * 1.21f)) * 0.5f), desc, 11.5f, pal.Text82);
            y += S(LineH(11.5f)) + S(12.0f);
        }
    };

    toggleRow("tglClip", "Auto-copy to Clipboard:", imageConfig.copyToClipboard,
              "Instantly pastes copied screenshot into Discord, WhatsApp, or editing tools via Ctrl+V.");
    toggleRow("tglCursor", "Capture Mouse Cursor:", imageConfig.captureCursor,
              "Includes the cursor pointer in the captured screenshot image.");
    toggleRow("tglFlash", "Screen Flash Effect:", imageConfig.flashScreen,
              "Plays an accent light pulse across the screen upon capture.");
    toggleRow("tglNotif", "Show Capture Toast:", imageConfig.showNotification,
              "Displays a notification banner when the screenshot is saved.");
}

} // namespace ov
