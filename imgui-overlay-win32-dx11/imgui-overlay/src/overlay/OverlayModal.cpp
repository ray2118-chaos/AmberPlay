// ============================================================================
//  overlay/OverlayModal.cpp — modal shell (left tile, Done/Back/Reset, center
//  panel) + Settings home / General / Keyboard shortcuts / Recordings views.
// ============================================================================
#include "OverlayApp.h"
#include <cstdio>

namespace ov {

// ===========================================================================
//  Modal shell
// ===========================================================================
void OverlayApp::RenderModalView(ImVec2 ws)
{
    ImDrawList* dl = ImGui::GetWindowDrawList();

    // ---- top-left floating tile (184x184, #040405) ----
    {
        ImVec2 lt(S(24.0f), 0.0f);
        ImVec2 lts(S(184.0f), S(184.0f));
        dl->AddRectFilled(lt, ImVec2(lt.x + lts.x, lt.y + lts.y), pal.LeftTileBg);
        const char* title = (view == View::Gallery) ? "Gallery" : "Settings";
        DrawTextIn(dl, ImVec2(lt.x, lt.y + S(16.0f)), ImVec2(lt.x + lts.x, lt.y + S(36.0f)), title,
                   15.0f, pal.TextWhite, ImVec2(0.5f, 0.5f), 700);
        if (view == View::Gallery)
            icons::Gallery(dl, ImVec2(lt.x + (lts.x - S(96.0f)) * 0.5f, lt.y + lts.y - S(16.0f) - S(12.0f) - S(96.0f)),
                           S(96.0f), pal.TextWhite, IM_COL32(0x04, 0x04, 0x05, 255), false);
        else
            icons::Gear(dl, ImVec2(lt.x + (lts.x - S(104.0f)) * 0.5f, lt.y + lts.y - S(16.0f) - S(12.0f) - S(104.0f)),
                        S(104.0f), pal.TextWhite);
    }

    // ---- top-right action buttons (186x62, space-y-12) ----
    {
        float bw = S(186.0f), bh = S(62.0f);
        float bx = ws.x - bw;
        bool showDone = (view == View::Settings || view == View::Gallery);
        bool showReset = (view == View::Shortcuts);
        int slot = 0;
        auto slotY = [&]() { return 0.0f + (float)slot * (bh + S(12.0f)); };
        if (showDone)
        {
            BtnVisuals v; v.bg = pal.Accent; v.bgHover = pal.AccentHover;
            LabelSpec l; l.text = "Done"; l.px = 15.0f; l.weight = 700; l.color = pal.TextWhite;
            if (FlatBtn("doneBtn", ImVec2(bx, slotY()), ImVec2(bw, bh), v, &l))
                SwitchView(View::Main);
            slot++;
        }
        else
        {
            BtnVisuals v; v.bg = pal.GrayBtnBg; v.bgHover = pal.GrayBtnHover;
            LabelSpec l; l.text = "Back"; l.px = 15.0f; l.color = pal.TextWhite;
            if (FlatBtn("backBtn", ImVec2(bx, slotY()), ImVec2(bw, bh), v, &l))
                HandleBack();
            slot++;
            if (showReset)
            {
                LabelSpec l2; l2.text = "Reset to defaults"; l2.px = 15.0f; l2.color = pal.TextWhite;
                if (FlatBtn("resetBtn", ImVec2(bx, slotY()), ImVec2(bw, bh), v, &l2))
                    ResetShortcutsToDefaults();
                slot++;
            }
        }
    }

    // ---- centre panel (max-w-554, full height, #1e2326 + 4px accent top bar) ----
    float pw = (ws.x < S(554.0f)) ? ws.x : S(554.0f);
    float px = (ws.x - pw) * 0.5f;
    dl->AddRectFilled(ImVec2(px, 0), ImVec2(px + pw, ws.y), pal.PanelBg);
    dl->AddRectFilled(ImVec2(px, 0), ImVec2(px + pw, S(4.0f)), pal.Accent);

    float padX = S(32.0f);
    float contentW = pw - padX * 2.0f;

    // h2 (each sub-view owns its own header + spacing)
    float headerH = 0.0f;
    float cursorY = S(36.0f);   // 4px accent border + pt-8 (32) — content starts at 36
    const char* h2 = nullptr;
    switch (view)
    {
    case View::Settings:   h2 = "Home";                headerH = S(20.0f); break;
    case View::General:    h2 = "General";             headerH = S(24.0f); break;
    case View::Shortcuts:  h2 = "Keyboard shortcuts";  headerH = S(16.0f); break;
    case View::Recordings: h2 = "Recordings";          headerH = S(20.0f); break;
    case View::Hud:        h2 = "HUD";                 headerH = S(16.0f); break;
    case View::Audio:      h2 = "Audio";               headerH = S(24.0f); break;
    case View::Video:      h2 = "Video capture";       headerH = S(12.0f); break;
    case View::Image:      h2 = "Image capture";       headerH = S(16.0f); break;
    default: break;
    }
    if (h2)
    {
        // 15px text in a 1.5 line-box (22.5px), glyph box ~= 1.21em centred
        DrawText(dl, ImVec2(px + padX, cursorY + (S(22.5f) - S(18.2f)) * 0.5f), h2, 15.0f, pal.TextWhite, 700);
        cursorY += S(22.5f) + headerH;
    }

    // scrollable child (custom-scroll: 6px thumb, styled via Init())
    float childH = ws.y - cursorY - S(24.0f);           // pb-24
    if (childH > S(20.0f))
    {
        ImGui::SetNextWindowPos(ImVec2(px + padX, cursorY));
        ImGui::PushStyleColor(ImGuiCol_ChildBg, IM_COL32(0, 0, 0, 0));
        ImGui::BeginChild("scrollArea", ImVec2(contentW, childH), ImGuiChildFlags_None, 0);
        ImGui::PopStyleColor();

        // scroll containers reserve right padding for the 6px custom scrollbar
        // (pr-2 = 8px, shortcuts uses pr-3 = 12px, recordings has no scroller)
        float prAdj = S(8.0f);
        if (view == View::Shortcuts)  prAdj = S(12.0f);
        if (view == View::Recordings) prAdj = 0.0f;
        switch (view)
        {
        case View::Settings:   SubSettingsHome(contentW - prAdj); break;
        case View::General:    SubGeneral(contentW - prAdj); break;
        case View::Shortcuts:  SubShortcuts(contentW - prAdj); break;
        case View::Recordings: SubRecordings(contentW - prAdj); break;
        case View::Hud:        SubHud(contentW - prAdj); break;
        case View::Audio:      SubAudio(contentW - prAdj); break;
        case View::Video:      SubVideo(contentW - prAdj); break;
        case View::Image:      SubImage(contentW - prAdj); break;
        case View::Gallery:    SubGallery(contentW - prAdj); break;
        default: break;
        }
        ImGui::EndChild();
    }
}

// ===========================================================================
//  SUB-VIEW: SETTINGS HOME
// ===========================================================================
void OverlayApp::SubSettingsHome(float contentW)
{
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImVec2 origin = ImGui::GetCursorScreenPos();
    struct Entry { int icon; const char* label; View target; };
    const Entry entries[7] = {
        { 0, "General",             View::General },
        { 1, "Keyboard shortcuts",  View::Shortcuts },
        { 2, "Recordings",          View::Recordings },
        { 3, "HUD",                 View::Hud },
        { 4, "Audio",               View::Audio },
        { 5, "Video capture",       View::Video },
        { 6, "Image",               View::Image },
    };
    float y = origin.y;
    for (int i = 0; i < 7; i++)
    {
        const Entry& e = entries[i];
        BtnVisuals v;
        v.borderTh = S(1.0f);
        v.border = pal.BorderSubtle;
        v.borderHover = pal.Accent;
        char id[32];
        snprintf(id, sizeof(id), "menu%d", i);
        if (FlatBtn(id, ImVec2(origin.x, y), ImVec2(contentW, S(52.0f)), v))
            SwitchView(e.target);
        // icon (24px) + label (14px)
        float iy = y + (S(52.0f) - S(24.0f)) * 0.5f;
        ImVec2 ip(origin.x + S(16.0f), iy);
        switch (e.icon)
        {
        case 0: icons::GeneralSliders(dl, ip, S(24.0f), pal.TextWhite, pal.PanelBg); break;
        case 1: icons::Keyboard(dl, ip, S(24.0f), pal.TextWhite, pal.PanelBg); break;
        case 2: icons::RecordingsMenu(dl, ip, S(24.0f), pal.TextWhite); break;
        case 3: icons::HudMenu(dl, ip, S(24.0f), pal.TextWhite); break;
        case 4: icons::AudioBars(dl, ip, S(24.0f), pal.TextWhite); break;
        case 5: icons::CameraTiny(dl, ip, S(24.0f), pal.TextWhite); break;
        case 6: icons::Screenshot(dl, ip, S(24.0f), pal.TextWhite, pal.PanelBg); break;
        }
        DrawTextIn(dl, ImVec2(origin.x + S(16.0f) + S(24.0f) + S(14.0f), y),
                   ImVec2(origin.x + contentW, y + S(52.0f)), e.label, 14.0f, pal.TextWhite,
                   ImVec2(0.0f, 0.5f));
        y += S(52.0f) + S(12.0f);
    }
}

// ===========================================================================
//  SUB-VIEW: GENERAL (theme colour select + startup + cursor prefs)
// ===========================================================================
void OverlayApp::SubGeneral(float contentW)
{
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImVec2 origin = ImGui::GetCursorScreenPos();
    float y = origin.y;

    static const SelectOption themeOpts[3] = { { "Red", 0 }, { "Blue", 1 }, { "Green", 2 } };

    // --- Theme colour select (grid-cols-12: 4 label / 8 control) ---
    {
        float labelW = contentW * (4.0f / 12.0f);
        float rowH = S(36.0f);
        float labelY = y + (rowH - S(LineH(13.5f))) * 0.5f;
        DrawText(dl, ImVec2(origin.x, labelY + (S(LineH(13.5f)) - S(13.5f * 1.21f)) * 0.5f),
                 "Theme colour:", 13.5f, pal.TextCf);
        char id[32];
        snprintf(id, sizeof(id), "selTheme");
        bool c = SelectControl(id, ImVec2(origin.x + labelW, y), ImVec2(contentW - labelW, rowH),
                               themeOpts, 3, (int)theme, &selPopup, SEL_THEME,
                               pal.Accent, pal.Accent, 13.5f);
        if (c && selectGuard == SEL_THEME) { selectGuard = 0; selPopup.open = false; }
        y += rowH + S(24.0f);                           // space-y-6
    }

    // --- preference sections ---
    struct Row { bool GeneralPrefs::*key; const char* label; };
    const struct { int padTop; const char* section; Row rows[4]; } sections[2] = {
        { 16, "Startup & System", {
            { &GeneralPrefs::startWithWindows, "Start with Windows" },
            { &GeneralPrefs::desktopCapture,   "Desktop capture" },
            { &GeneralPrefs::notifications,    "In-game slide notifications" },
            { &GeneralPrefs::gameSubfolders,   "Save captures in game subfolders" } } },
        { 8,  "Mouse cursor & capture visibility", {
            { &GeneralPrefs::captureCursor,    "Capture mouse cursor" },
            { &GeneralPrefs::excludeOverlay,   "Hide overlay from capture" },
            { nullptr, nullptr }, { nullptr, nullptr } } },
    };
    for (int s = 0; s < 2; s++)
    {
        dl->AddRectFilled(ImVec2(origin.x, y), ImVec2(origin.x + contentW, y + S(1.0f)), pal.BorderWhite10);
        y += S((float)sections[s].padTop);
        DrawText(dl, ImVec2(origin.x, y + (S(LineH(14.0f)) - S(14.0f * 1.21f)) * 0.5f),
                 sections[s].section, 14.0f, pal.TextWhite, 700);
        y += S(LineH(14.0f)) + S(8.0f);
        for (int r = 0; r < 4; r++)
        {
            if (!sections[s].rows[r].key) break;
            const Row& row = sections[s].rows[r];
            dl->AddRectFilled(ImVec2(origin.x, y), ImVec2(origin.x + contentW, y + S(58.0f)), pal.TileBg2);
            CrispBorder(dl, ImVec2(origin.x, y), ImVec2(contentW, S(58.0f)), S(1.0f), pal.BorderDark);
            DrawTextIn(dl, ImVec2(origin.x + S(16.0f), y), ImVec2(origin.x + contentW - S(90.0f), y + S(58.0f)),
                       row.label, 13.5f, pal.TextWhite, ImVec2(0.0f, 0.5f), 500);
            char id[32];
            snprintf(id, sizeof(id), "pref%d_%d", s, r);
            bool on = generalPrefs.*(row.key);
            if (OnOffToggle(id, ImVec2(origin.x + contentW - S(16.0f) - S(74.0f), y + S(12.0f)), on, pal.Accent))
            {
                generalPrefs.*(row.key) = !(generalPrefs.*(row.key));
                if (host) host->SetGeneralPref(row.label, generalPrefs.*(row.key));
                SaveConfig();
            }
            y += S(58.0f) + S(12.0f);
        }
        y += S(12.0f);
    }

    // --- About & Updates ---
    {
        dl->AddRectFilled(ImVec2(origin.x, y), ImVec2(origin.x + contentW, y + S(1.0f)), pal.BorderWhite10);
        y += S(16.0f);
        DrawText(dl, ImVec2(origin.x, y + (S(LineH(14.0f)) - S(14.0f * 1.21f)) * 0.5f),
                 "About & Updates", 14.0f, pal.TextWhite, 700);
        y += S(LineH(14.0f)) + S(10.0f);

        float boxH = S(68.0f) + (updateStatusText.empty() ? 0.0f : S(20.0f));
        dl->AddRectFilled(ImVec2(origin.x, y), ImVec2(origin.x + contentW, y + boxH), pal.TileBg2);
        CrispBorder(dl, ImVec2(origin.x, y), ImVec2(contentW, boxH), S(1.0f), pal.BorderDark);

        DrawText(dl, ImVec2(origin.x + S(16.0f), y + S(14.0f)),
                 "AmberPlay v" AMBERPLAY_VERSION, 13.5f, pal.TextWhite, 700);
        DrawText(dl, ImVec2(origin.x + S(16.0f), y + S(36.0f)),
                 "Publisher: reyansh", 11.5f, pal.Text82);

        float btnW = updateAvailable ? S(132.0f) : S(148.0f);
        float btnH = S(34.0f);
        float btnX = origin.x + contentW - S(16.0f) - btnW;
        float btnY = y + S(16.0f);

        BtnVisuals bv;
        bv.bg = updateAvailable ? pal.Accent : pal.PanelBg;
        bv.bgHover = updateAvailable ? pal.AccentHover : pal.GrayBtnBg;
        bv.borderTh = S(1.0f);
        bv.border = updateAvailable ? pal.Accent : pal.BorderSubtle;
        bv.borderHover = pal.Accent;
        LabelSpec bl;
        bl.text = updateCheckInProgress ? "Checking..." : (updateAvailable ? "Open Releases" : "Check for updates");
        bl.px = 12.0f;
        bl.weight = 600;
        bl.color = pal.TextWhite;
        if (FlatBtn("btnCheckUpdates", ImVec2(btnX, btnY), ImVec2(btnW, btnH), bv, &bl, !updateCheckInProgress))
        {
            if (updateAvailable)
            {
                if (host) host->OpenReleasesPage();
            }
            else
            {
                updateCheckInProgress = true;
                updateStatusText = "Checking GitHub Releases...";
                if (host) host->CheckForUpdates();
            }
        }

        if (!updateStatusText.empty())
        {
            ImU32 sc = updateAvailable ? pal.Accent : pal.Text82;
            DrawText(dl, ImVec2(origin.x + S(16.0f), y + S(58.0f)),
                     updateStatusText.c_str(), 11.5f, sc);
        }
        y += boxH + S(12.0f);
    }
}

// ===========================================================================
//  SUB-VIEW: KEYBOARD SHORTCUTS
// ===========================================================================
void OverlayApp::SubShortcuts(float contentW)
{
    ImVec2 origin = ImGui::GetCursorScreenPos();
    float y = origin.y;

    struct Bind { int idx; const char* label; bool dynamic; };
    const struct { const char* section; Bind binds[3]; int count; } sections[3] = {
        { "General", { {0, "Open/close in-game overlay", false}, {1, "Activate push-to-talk", false},
                       {2, "Toggle microphone on/off", false} }, 3 },
        { "Capture", { {3, "Save a screenshot to the Gallery", false},
                       {-1, nullptr, false}, {-1, nullptr, false} }, 1 },
        { "Record",  { {4, "Toggle Recording on/off", false}, {5, "Toggle Instant Replay on/off", false},
                       {6, "", true} }, 3 },
    };
    for (int s = 0; s < 3; s++)
    {
        DrawLabelLine(ImGui::GetWindowDrawList(), ImVec2(origin.x, y), sections[s].section, 13.5f, pal.TextWhite, 700);
        y += S(LineH(13.5f)) + S(10.0f);
        for (int b = 0; b < sections[s].count; b++)
        {
            const Bind& bd = sections[s].binds[b];
            int idx = bd.idx;
            bool active = (activeKeybind == idx);
            BtnVisuals v;
            v.bg = pal.KeybindBg;
            v.borderTh = active ? S(2.0f) : S(1.0f);
            v.border = active ? pal.Accent : pal.BorderSubtle;
            v.borderHover = pal.Accent;
            LabelSpec l;
            l.px = 13.5f;
            l.color = pal.TextWhite;
            l.align = ImVec2(0.0f, 0.5f);
            l.padding = ImVec2(S(14.0f), 0.0f);
            l.text = active ? "Press key..." : shortcuts[idx].combo;
            char id[32];
            snprintf(id, sizeof(id), "bind%d", idx);
            ImVec2 bpos(origin.x, y);
            if (FlatBtn(id, bpos, ImVec2(S(142.0f), S(42.0f)), v, &l))
            {
                snprintf(keybindPrevious, sizeof(keybindPrevious), "%s", shortcuts[idx].combo);
                activeKeybind = idx;
                keybindTouched = true;
            }
            char desc[96];
            if (bd.dynamic)
                snprintf(desc, sizeof(desc), "Save the last %.1f minutes recorded", (float)videoConfig.replayLengthMins);
            else
                snprintf(desc, sizeof(desc), "%s", bd.label);
            DrawTextIn(ImGui::GetWindowDrawList(), ImVec2(origin.x + S(142.0f) + S(16.0f), y),
                       ImVec2(origin.x + contentW, y + S(42.0f)), desc, 13.5f, pal.TextWhite, ImVec2(0.0f, 0.5f));
            y += S(42.0f) + S(10.0f);
        }
        y += S(14.0f);
    }
}

// ===========================================================================
//  SUB-VIEW: RECORDINGS
// ===========================================================================
void OverlayApp::SubRecordings(float contentW)
{
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImVec2 origin = ImGui::GetCursorScreenPos();
    float y = origin.y;

    if (Locked())
    {
        WarningRow(dl, ImVec2(origin.x, y), S(24.0f), "Stop recording to change these settings.", 13.0f, contentW);
        y += S(24.0f) + S(24.0f);
    }

    LockAlpha lock(Locked());
    float wrapY0 = y;
    struct Path { char* buf; const char* label; int focusFlag; };
    const Path paths[2] = {
        { tempPath,  "Temporary files:", 1 },
        { videoPath, "Videos:",          2 },
    };
    for (int i = 0; i < 2; i++)
    {
        DrawLabelLine(dl, ImVec2(origin.x, y), paths[i].label, 13.5f, pal.TextCf);
        y += S(LineH(13.5f)) + S(8.0f);

        float inputW = contentW - S(34.0f) - S(8.0f);
        ImGui::PushStyleColor(ImGuiCol_FrameBg, pal.TileBg2);
        ImGui::PushStyleColor(ImGuiCol_FrameBgHovered, pal.TileBg2);
        ImGui::PushStyleColor(ImGuiCol_FrameBgActive, pal.TileBg2);
        ImGui::PushStyleColor(ImGuiCol_Text, pal.TextWhite);
        ImGui::PushStyleColor(ImGuiCol_Border, pal.BorderSubtle);
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(S(12.0f), S(10.0f)));
        ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1.0f * scale);
        ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 0.0f);
        ImGui::SetNextItemWidth(inputW);
        ImGui::SetCursorScreenPos(ImVec2(origin.x, y));
        char id[32];
        snprintf(id, sizeof(id), "##path%d", i);
        ImGuiInputTextFlags itf = Locked() ? ImGuiInputTextFlags_ReadOnly : 0;
        ImGui::PushFont(Font(13.0f), FontPx(13.0f));
        if (ImGui::InputText(id, paths[i].buf, 256, itf))
        {
            SaveConfig();
        }
        if (ImGui::IsItemDeactivatedAfterEdit())
        {
            SaveConfig();
        }
        ImGui::PopFont();
        if (focusRequest == paths[i].focusFlag)
        {
            ImGui::SetKeyboardFocusHere(-1);
            focusRequest = 0;
        }
        ImGui::PopStyleVar(3);
        ImGui::PopStyleColor(5);

        // "..." browse button (34x34)
        BtnVisuals bv;
        bv.bg = pal.PanelBg;
        bv.borderTh = S(1.0f);
        bv.border = pal.BorderSubtle;
        bv.borderHover = pal.Accent;
        LabelSpec bl;
        bl.text = "...";
        bl.px = 11.0f;
        bl.color = pal.TextWhite;
        snprintf(id, sizeof(id), "browse%d", i);
        if (FlatBtn(id, ImVec2(origin.x + inputW + S(8.0f), y), ImVec2(S(34.0f), S(34.0f)), bv, &bl))
        {
            if (!Locked())
            {
                if (host) host->BrowseFolder(i == 0 ? "temp" : "videos");
                char msg[64];
                snprintf(msg, sizeof(msg), "Select %s folder", i == 0 ? "Temporary" : "Videos");
                EnqueueNotification(msg, NotifIcon::Record);
            }
        }
        y += S(34.0f) + S(24.0f);
    }
    if (Locked()) LockedDim(dl, ImVec2(origin.x, wrapY0), ImVec2(origin.x + contentW, y - S(24.0f)), pal.PanelBg);
}

} // namespace ov
