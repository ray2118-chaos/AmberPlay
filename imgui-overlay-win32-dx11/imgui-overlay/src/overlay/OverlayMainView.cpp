// ============================================================================
//  overlay/OverlayMainView.cpp — VIEW 1: the main overlay
//  Left column: Gallery button (258x124) + mic/camera/settings row (3x84).
//  Right: Instant Replay / Record / Screenshot cards (220x220) with
//  slide-down sub-menus.
// ============================================================================
#include "OverlayApp.h"
#include <cstdio>

namespace ov {

// ---------------------------------------------------------------------------
// Main overlay view
// ---------------------------------------------------------------------------
void OverlayApp::RenderMainView(ImVec2 ws)
{
    ImDrawList* dl = ImGui::GetWindowDrawList();

    // ---- layout: max-w-1040 px-4 pt-48, flex row justify-center gap-24 ----
    float maxW = (ws.x < S(1040.0f)) ? ws.x : S(1040.0f);
    float contentBox = maxW - S(32.0f);
    float childrenW = S(258.0f) + S(24.0f) + S(220.0f) * 3.0f + S(16.0f) * 2.0f;
    float lead = (contentBox - childrenW) * 0.5f;
    if (lead < 0.0f) lead = 0.0f;
    float x0 = (ws.x - maxW) * 0.5f + S(16.0f) + lead;
    float y0 = S(48.0f);
    float leftW = S(258.0f);

    // ========================= left column =========================
    // --- Gallery button (258x124) ---
    {
        BtnVisuals v;
        v.bg = pal.CardBg;
        v.bgHover = pal.CardBgHover2;
        v.borderTh = S(2.0f);
        v.border = IM_COL32(0, 0, 0, 0);          // border-transparent
        v.borderHover = pal.Accent;               // accent-border-hover
        if (FlatBtn("galleryBtn", ImVec2(x0, y0), ImVec2(leftW, S(124.0f)), v))
            SwitchView(View::Gallery);

        float iconSize = S(48.0f);
        char badge[24];
        int n = (int)galleryItems.size();
        snprintf(badge, sizeof(badge), "%d %s", n, n == 1 ? "item" : "items");
        // text column: "Gallery" line box 20px*1.5, badge line box 11.5*1.5
        float titleLineH = S(30.0f), badgeLineH = S(17.25f);
        float textBlockH = titleLineH + badgeLineH;
        ImVec2 tsz = TextSize("Gallery", 20.0f, 700, false, -0.5f);
        ImVec2 bsz = TextSize(badge, 11.5f);
        float textW = tsz.x > bsz.x ? tsz.x : bsz.x;
        float groupW = iconSize + S(16.0f) + textW;
        float gx = x0 + (leftW - groupW) * 0.5f;
        float cy = y0 + S(62.0f);                 // (124 - 0)/2, block is 95.25 tall -> centred
        // icon centred on the text block
        float blockTop = cy - textBlockH * 0.5f;
        icons::Gallery(dl, ImVec2(gx, cy - iconSize * 0.5f), iconSize, pal.TextWhite,
                       IM_COL32(0x08, 0x08, 0x0a, 255), true);
        DrawText(dl, ImVec2(gx + iconSize + S(16.0f), blockTop + (titleLineH - S(20.0f * 1.21f)) * 0.5f),
                 "Gallery", 20.0f, pal.TextWhite, 700, false, -0.5f);
        DrawText(dl, ImVec2(gx + iconSize + S(16.0f), blockTop + titleLineH + (badgeLineH - S(11.5f * 1.21f)) * 0.5f),
                 badge, 11.5f, pal.Text7c);
    }

    // --- utility row: mic / cam / settings (3x 84px, gap 3) ---
    {
        float rowY = y0 + S(124.0f) + S(12.0f);
        float btnW = S(84.0f);

        // microphone
        ImVec2 mPos(x0, rowY);
        micBtnMin = mPos;
        micBtnMax = ImVec2(x0 + btnW, rowY + S(84.0f));
        {
            BtnVisuals v;
            v.bg = pal.CardBg;
            v.bgHover = pal.UtilityHover;
            if (FlatBtn("micBtn", mPos, ImVec2(btnW, S(84.0f)), v))
            {
                bool wasOpen = micDropdownOpen;
                CloseDropdowns();
                micDropdownOpen = !wasOpen;
            }
            if (micMode != MicMode::Off)
                dl->AddRectFilled(mPos, ImVec2(mPos.x + btnW, mPos.y + S(3.5f)), pal.Accent); // micTopBar
            icons::Mic(dl, ImVec2(mPos.x + (btnW - S(36.0f)) * 0.5f, mPos.y + (S(84.0f) - S(36.0f)) * 0.5f),
                       S(36.0f), pal.TextWhite, IM_COL32(0x08, 0x08, 0x0a, 255),
                       micMode == MicMode::Off, 4.0f, 2.0f, true);
        }

        // camera
        ImVec2 cPos(x0 + btnW + S(3.0f), rowY);
        camBtnMin = cPos;
        camBtnMax = ImVec2(cPos.x + btnW, rowY + S(84.0f));
        {
            BtnVisuals v;
            v.bg = pal.CardBg;
            v.bgHover = pal.UtilityHover;
            if (FlatBtn("camBtn", cPos, ImVec2(btnW, S(84.0f)), v))
            {
                bool wasOpen = camDropdownOpen;
                CloseDropdowns();
                camDropdownOpen = !wasOpen;
            }
            if (cameraOn || camDropdownOpen)
                dl->AddRectFilled(cPos, ImVec2(cPos.x + btnW, cPos.y + S(3.5f)), pal.Accent);  // camTopBar
            icons::CameraMain(dl, ImVec2(cPos.x + (btnW - S(40.0f)) * 0.5f, cPos.y + (S(84.0f) - S(40.0f)) * 0.5f),
                              S(40.0f), pal.TextWhite, IM_COL32(0x08, 0x08, 0x0a, 255), !cameraOn);
        }

        // settings gear
        ImVec2 gPos(x0 + 2.0f * (btnW + S(3.0f)), rowY);
        {
            BtnVisuals v;
            v.bg = pal.CardBg;
            v.bgHover = pal.UtilityHover;
            v.borderTh = S(2.0f);
            v.border = IM_COL32(0, 0, 0, 0);
            v.borderHover = pal.Accent;
            if (FlatBtn("gearBtn", gPos, ImVec2(btnW, S(84.0f)), v))
                SwitchView(View::Settings);
            icons::Gear(dl, ImVec2(gPos.x + (btnW - S(36.0f)) * 0.5f, gPos.y + (S(84.0f) - S(36.0f)) * 0.5f),
                        S(36.0f), pal.TextWhite);
        }
    }

    // ========================= 3 feature cards =========================
    float cardsX = x0 + leftW + S(24.0f);
    float cardGap = S(16.0f);
    float cardW = S(220.0f), cardH = S(220.0f);
    for (int i = 0; i < 3; i++)
    {
        ImVec2 pos(cardsX + (float)i * (cardW + cardGap), y0);
        cardMin[i] = pos;
        cardMax[i] = ImVec2(pos.x + cardW, pos.y + cardH);
        BtnVisuals v;
        v.bg = pal.CardBg;
        v.bgHover = pal.CardBgHover;
        v.borderTh = S(2.0f);
        v.border = IM_COL32(0, 0, 0, 0);
        v.borderHover = pal.Accent;
        char id[32];
        snprintf(id, sizeof(id), "card%d", i);
        bool clicked = FlatBtn(id, pos, ImVec2(cardW, cardH), v);
        if (i == 0 && clicked)                       // toggleCardSubmenu('instantReplay')
        {
            bool wasOpen = replaySubmenuOpen;
            CloseCardSubmenus();
            CloseDropdowns();
            replaySubmenuOpen = !wasOpen;
        }
        if (i == 1 && clicked)
        {
            bool wasOpen = recordSubmenuOpen;
            CloseCardSubmenus();
            CloseDropdowns();
            recordSubmenuOpen = !wasOpen;
        }
        if (i == 2 && clicked) { CloseCardSubmenus(); CloseDropdowns(); TriggerScreenshot(); }

        // ---- top bar (3.5px accent) while the card's submenu is open ----
        if ((i == 0 && replaySubmenuOpen) || (i == 1 && recordSubmenuOpen))
            dl->AddRectFilled(pos, ImVec2(pos.x + cardW, pos.y + S(3.5f)), pal.Accent);

        // ---- text uses CSS line boxes (1.5 line-height) ----
        // content box is inset by the 2px border (box-sizing: border-box)
        float titleLineTop = pos.y + S(18.0f);                 // 2px border + py-4
        float titleLineH = S(28.5f);                           // 19px * 1.5
        float titleGlyphY = titleLineTop + (titleLineH - S(19.0f * 1.21f)) * 0.5f;
        const char* t = (i == 0) ? "Instant Replay" : (i == 1) ? "Record" : "Screenshot";
        DrawTextIn(dl, ImVec2(pos.x, titleGlyphY), ImVec2(pos.x + cardW, titleGlyphY + titleLineH),
                   t, 19.0f, pal.TextWhite, ImVec2(0.5f, 0.0f), 700, false, -0.475f);
        // shortcut label (11.5px #7c8084, -mt-0.5)
        float subLineTop = titleLineTop + titleLineH - S(2.0f);
        float subLineH = S(17.25f);                            // 11.5 * 1.5
        float subGlyphY = subLineTop + (subLineH - S(11.5f * 1.21f)) * 0.5f;
        DrawTextIn(dl, ImVec2(pos.x, subGlyphY), ImVec2(pos.x + cardW, subGlyphY + subLineH),
                   shortcuts[i == 0 ? 5 : (i == 1 ? 4 : 3)].combo, 11.5f, pal.Text7c,
                   ImVec2(0.5f, 0.0f), 400, false, 0.0f);
        float titleBottom = subLineTop + subLineH;

        // status line box: bottom = cardH - pb-16
        float statusLineH = (i == 1) ? S(22.5f) : S(23.25f);   // 15px / 15.5px * 1.5
        float statusLineBottom = pos.y + cardH - S(18.0f);     // 2px border + pb-4
        float statusGlyphH = (i == 1) ? S(15.0f * 1.21f) : S(15.5f * 1.21f);
        float statusY = statusLineBottom - statusLineH;
        float statusGlyphY = statusY + (statusLineH - statusGlyphH) * 0.5f;

        char status[64];
        ImU32 statusCol = pal.Text78;
        int statusWeight = 400;
        bool mono = false;
        float tracking = 0.0f;
        if (i == 0)
        {
            if (isInstantReplay)
            {
                snprintf(status, sizeof(status), "On • %d min", videoConfig.replayLengthMins);
                statusCol = pal.Accent; statusWeight = 600;
            }
            else snprintf(status, sizeof(status), "Off");
        }
        else if (i == 1)
        {
            if (isRecording)
            {
                mono = true;
                statusCol = pal.Accent;
                statusWeight = 600;
                tracking = -0.4f;
                char tbuf[16];
                FormatHHMMSS((int)recordingSeconds, tbuf, sizeof(tbuf));
                snprintf(status, sizeof(status), isPaused ? "Paused • %s" : "Recording • %s", tbuf);
            }
            else
            {
                statusCol = pal.Text78;
                statusWeight = 400;
                mono = false;
                snprintf(status, sizeof(status), "Off");
            }
        }
        else
        {
            snprintf(status, sizeof(status), "Capture");
            if (screenshotFlashT > 0.0) { statusCol = pal.Accent; statusWeight = 600; }
        }
        DrawTextIn(dl, ImVec2(pos.x, statusGlyphY), ImVec2(pos.x + cardW, statusGlyphY + statusLineH),
                   status, (i == 1) ? 15.0f : 15.5f, statusCol, ImVec2(0.5f, 0.0f),
                   statusWeight, mono, tracking);

        // icon (my-auto: centred between the title block and the status line)
        float iconCy = (titleBottom + statusY) * 0.5f;
        ImU32 iconCol = pal.TextWhite;
        if (i == 0 && isInstantReplay) iconCol = pal.Accent;
        if (i == 1 && isRecording)     iconCol = pal.Accent;   // accent-text base class while recording
        if (i == 2 && screenshotFlashT > 0.0) iconCol = pal.Accent;
        if (i == 0)
            icons::Replay(dl, ImVec2(pos.x + (cardW - S(94.0f)) * 0.5f, iconCy - S(47.0f)), S(94.0f), iconCol, 9.0f, false);
        else if (i == 1)
            icons::Record100(dl, ImVec2(pos.x + (cardW - S(94.0f)) * 0.5f, iconCy - S(47.0f)), S(94.0f), iconCol, 9.0f);
        else
            icons::Screenshot(dl, ImVec2(pos.x + (cardW - S(86.0f)) * 0.5f, iconCy - S(43.0f)), S(86.0f),
                              iconCol, IM_COL32(0x08, 0x08, 0x0a, 255));
    }

    // ---- slide-down sub-menus ----
    if (replaySubmenuOpen)
    {
        ImVec2 sp(cardMin[0].x, cardMax[0].y);
        subMin[0] = sp;
        subMax[0] = ImVec2(sp.x + cardW, sp.y + S(46.0f) * 3.0f + S(1.0f));
        CardSubmenuInstantReplay(sp, cardW);
    }
    if (recordSubmenuOpen)
    {
        int rows = isRecording ? 3 : 2;
        ImVec2 sp(cardMin[1].x, cardMax[1].y);
        subMin[1] = sp;
        subMax[1] = ImVec2(sp.x + cardW, sp.y + S(46.0f) * (float)rows + S(1.0f));
        CardSubmenuRecord(sp, cardW);
    }
    if (micDropdownOpen)
    {
        MicDropdown(micBtnMin, micBtnMax);
    }
    if (camDropdownOpen)
    {
        CamDropdown(camBtnMin, camBtnMax);
    }

    // ---- document click handler: outside click closes dropdowns + submenus ----
    if (ImGui::IsMouseClicked(0))
    {
        ImVec2 mp = ImGui::GetIO().MousePos;
        auto inBBox = [&](ImVec2 minP, ImVec2 maxP) {
            return mp.x >= minP.x && mp.x <= maxP.x && mp.y >= minP.y && mp.y <= maxP.y;
        };
        bool onMicDrop = micDropdownOpen && inBBox(micDropMin, micDropMax);
        bool onCamDrop = camDropdownOpen && inBBox(camDropMin, camDropMax);
        bool onUtility = inBBox(micBtnMin, micBtnMax) || inBBox(camBtnMin, camBtnMax) || onMicDrop || onCamDrop;
        bool onCards = inBBox(cardMin[0], cardMax[0]) || inBBox(cardMin[1], cardMax[1]);
        bool onSubs = (replaySubmenuOpen && inBBox(subMin[0], subMax[0])) ||
                      (recordSubmenuOpen && inBBox(subMin[1], subMax[1]));
        if (!onUtility && !onCards && !onSubs)
        {
            CloseDropdowns();
            CloseCardSubmenus();
        }
    }
}

// ---------------------------------------------------------------------------
// Instant Replay slide-down sub-menu: Save / Turn On|Off / Settings
// ---------------------------------------------------------------------------
void OverlayApp::CardSubmenuInstantReplay(ImVec2 pos, float w)
{
    ImDrawList* dl = ImGui::GetWindowDrawList();
    float rowH = S(46.0f);
    float totalH = rowH * 3.0f + S(1.0f);
    dl->AddRectFilled(pos, ImVec2(pos.x + w, pos.y + totalH), pal.DropdownBg);
    CrispBorder(dl, pos, ImVec2(w, totalH), S(1.0f), pal.BorderWhite10);

    // row 1: Save (locked while Instant Replay is off)
    {
        bool locked = !isInstantReplay;
        ImGui::PushID("replaySaveRow");
        ImGui::SetCursorScreenPos(pos);
        LockAlpha lock(locked);
        if (!locked) ImGui::InvisibleButton("r", ImVec2(w, rowH));
        else         ImGui::Dummy(ImVec2(w, rowH));
        bool hov = !locked && ImGui::IsItemHovered();
        if (hov && ImGui::IsMouseReleased(0))
        {
            int mins = videoConfig.replayLengthMins;
            CloseCardSubmenus();
            if (host)
            {
                host->SaveInstantReplay(mins);
            }
            else
            {
                char msg[96];
                snprintf(msg, sizeof(msg), "Saved last %d.0 min Instant Replay", mins);
                EnqueueNotification(msg, NotifIcon::Replay);
            }
        }
        if (hov) CrispBorder(dl, pos, ImVec2(w, rowH), S(2.0f), pal.Accent);
        DrawTextIn(dl, ImVec2(pos.x + S(16.0f), pos.y), ImVec2(pos.x + w * 0.5f, pos.y + rowH),
                   "Save", 15.0f, pal.TextWhite, ImVec2(0.0f, 0.5f));
        DrawTextIn(dl, ImVec2(pos.x + w * 0.5f, pos.y), ImVec2(pos.x + w - S(16.0f), pos.y + rowH),
                   shortcuts[6].combo, 11.5f, pal.Text7c, ImVec2(1.0f, 0.5f), 400, true);
        if (locked) LockedDim(dl, pos, ImVec2(pos.x + w, pos.y + rowH), pal.DropdownBg);
        ImGui::PopID();
    }

    // row 2: Turn On / Turn Off (2px accent border, like the HTML)
    {
        ImGui::PushID("replayToggleRow");
        ImVec2 rp(pos.x, pos.y + rowH);
        ImGui::SetCursorScreenPos(rp);
        ImGui::InvisibleButton("r", ImVec2(w, rowH));
        bool hov = ImGui::IsItemHovered();
        if (hov && ImGui::IsMouseReleased(0))
        {
            RequestInstantReplay(!isInstantReplay);
            CloseCardSubmenus();
        }
        CrispBorder(dl, rp, ImVec2(w, rowH), S(2.0f), pal.Accent);
        DrawTextIn(dl, ImVec2(rp.x + S(16.0f), rp.y), ImVec2(rp.x + w * 0.5f, rp.y + rowH),
                   isInstantReplay ? "Turn Off" : "Turn On", 15.0f, pal.TextWhite, ImVec2(0.0f, 0.5f));
        DrawTextIn(dl, ImVec2(rp.x + w * 0.5f, rp.y), ImVec2(rp.x + w - S(16.0f), rp.y + rowH),
                   shortcuts[5].combo, 11.5f, pal.Text7c, ImVec2(1.0f, 0.5f), 400, true);
        ImGui::PopID();
    }

    // divider + Settings row
    dl->AddRectFilled(ImVec2(pos.x, pos.y + rowH * 2.0f), ImVec2(pos.x + w, pos.y + rowH * 2.0f + S(1.0f)),
                      pal.BorderWhite15);
    {
        ImGui::PushID("replaySettingsRow");
        ImVec2 rp(pos.x, pos.y + rowH * 2.0f + S(1.0f));
        ImGui::SetCursorScreenPos(rp);
        ImGui::InvisibleButton("r", ImVec2(w, rowH));
        bool hov = ImGui::IsItemHovered();
        if (hov && ImGui::IsMouseReleased(0)) { CloseCardSubmenus(); SwitchView(View::Video); }
        if (hov) CrispBorder(dl, rp, ImVec2(w, rowH), S(2.0f), pal.Accent);
        DrawTextIn(dl, ImVec2(rp.x + S(16.0f), rp.y), ImVec2(rp.x + w, rp.y + rowH),
                   "Settings", 15.0f, pal.TextWhite, ImVec2(0.0f, 0.5f));
        ImGui::PopID();
    }
}

// ---------------------------------------------------------------------------
// Record slide-down sub-menu: Stop and Save|Start / Settings
// ---------------------------------------------------------------------------
void OverlayApp::CardSubmenuRecord(ImVec2 pos, float w)
{
    ImDrawList* dl = ImGui::GetWindowDrawList();
    float rowH = S(46.0f);
    int rows = isRecording ? 3 : 2;
    float totalH = rowH * (float)rows + S(1.0f);
    dl->AddRectFilled(pos, ImVec2(pos.x + w, pos.y + totalH), pal.DropdownBg);
    CrispBorder(dl, pos, ImVec2(w, totalH), S(1.0f), pal.BorderWhite10);

    // row 1: toggle recording (2px accent border)
    {
        ImGui::PushID("recordToggleRow");
        ImGui::SetCursorScreenPos(pos);
        ImGui::InvisibleButton("r", ImVec2(w, rowH));
        bool hov = ImGui::IsItemHovered();
        if (hov && ImGui::IsMouseReleased(0))
        {
            bool targetActive = !isRecording;
            if (host) host->ToggleRecording(targetActive);
            else      SetRecording(targetActive);
            CloseCardSubmenus();
        }
        CrispBorder(dl, pos, ImVec2(w, rowH), S(2.0f), pal.Accent);
        DrawTextIn(dl, ImVec2(pos.x + S(16.0f), pos.y), ImVec2(pos.x + w * 0.5f, pos.y + rowH),
                   isRecording ? "Stop and Save" : "Start", 15.0f, pal.TextWhite, ImVec2(0.0f, 0.5f));
        DrawTextIn(dl, ImVec2(pos.x + w * 0.5f, pos.y), ImVec2(pos.x + w - S(16.0f), pos.y + rowH),
                   shortcuts[4].combo, 11.5f, pal.Text7c, ImVec2(1.0f, 0.5f), 400, true);
        ImGui::PopID();
    }

    float nextY = pos.y + rowH;
    // row 2 (only while recording): Pause / Resume
    if (isRecording)
    {
        ImGui::PushID("recordPauseRow");
        ImVec2 rp(pos.x, nextY);
        ImGui::SetCursorScreenPos(rp);
        ImGui::InvisibleButton("r", ImVec2(w, rowH));
        bool hov = ImGui::IsItemHovered();
        if (hov && ImGui::IsMouseReleased(0))
        {
            bool targetPause = !isPaused;
            if (host) host->TogglePauseRecording(targetPause);
            else      SetPaused(targetPause);
            CloseCardSubmenus();
        }
        if (hov) CrispBorder(dl, rp, ImVec2(w, rowH), S(2.0f), pal.Accent);
        DrawTextIn(dl, ImVec2(rp.x + S(16.0f), rp.y), ImVec2(rp.x + w, rp.y + rowH),
                   isPaused ? "Resume" : "Pause", 15.0f, isPaused ? pal.Accent : pal.TextWhite, ImVec2(0.0f, 0.5f));
        ImGui::PopID();
        nextY += rowH;
    }

    // divider + Settings row
    dl->AddRectFilled(ImVec2(pos.x, nextY), ImVec2(pos.x + w, nextY + S(1.0f)),
                      pal.BorderWhite15);
    {
        ImGui::PushID("recordSettingsRow");
        ImVec2 rp(pos.x, nextY + S(1.0f));
        ImGui::SetCursorScreenPos(rp);
        ImGui::InvisibleButton("r", ImVec2(w, rowH));
        bool hov = ImGui::IsItemHovered();
        if (hov && ImGui::IsMouseReleased(0)) { CloseCardSubmenus(); SwitchView(View::Video); }
        if (hov) CrispBorder(dl, rp, ImVec2(w, rowH), S(2.0f), pal.Accent);
        DrawTextIn(dl, ImVec2(rp.x + S(16.0f), rp.y), ImVec2(rp.x + w, rp.y + rowH),
                   "Settings", 15.0f, pal.TextWhite, ImVec2(0.0f, 0.5f));
        ImGui::PopID();
    }
}

} // namespace ov
