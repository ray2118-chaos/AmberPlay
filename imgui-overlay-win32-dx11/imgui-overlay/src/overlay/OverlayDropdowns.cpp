// ============================================================================
//  overlay/OverlayDropdowns.cpp — mic/camera dropdown menus + the shared
//  <select> popup plane (drawn as top-level windows so nothing clips them).
// ============================================================================
#include "OverlayApp.h"
#include <cstdio>

namespace ov {

// ---------------------------------------------------------------------------
// Mic dropdown (258px wide, opens 2px below the mic button)
// ---------------------------------------------------------------------------
void OverlayApp::MicDropdown(ImVec2 btnMin, ImVec2 btnMax)
{
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImVec2 dp(btnMin.x, btnMax.y + S(2.0f));
    ImVec2 ds(S(258.0f), S(46.0f) * 4.0f + S(1.0f));
    micDropMin = dp;
    micDropMax = ImVec2(dp.x + ds.x, dp.y + ds.y);

    dl->AddRectFilled(dp, micDropMax, pal.DropdownBg);
    CrispBorder(dl, dp, ds, S(1.0f), pal.BorderWhite10);
    struct Opt { MicMode mode; const char* label; const char* id; int icon; };
    const Opt opts[3] = { { MicMode::Ptt, "Push-to-talk", "micPtt", 0 },
                          { MicMode::AlwaysOn, "Always on", "micAlways", 1 },
                          { MicMode::Off, "Off", "micOff", 2 } };
    for (int i = 0; i < 3; i++)
    {
        ImVec2 rp(dp.x, dp.y + S(46.0f) * (float)i);
        bool sel = (micMode == opts[i].mode);
        ImGui::PushID(opts[i].id);
        ImGui::SetCursorScreenPos(rp);
        bool btnClk = ImGui::InvisibleButton("row", ImVec2(ds.x, S(46.0f)));
        bool hov = ImGui::IsItemHovered();
        bool clk = btnClk || (hov && ImGui::IsMouseReleased(0));
        if (sel || hov)
            CrispBorder(dl, rp, ImVec2(ds.x, S(46.0f)), S(2.5f), pal.Accent);
        // icon (24px) + text 16px
        ImVec2 ip(rp.x + S(14.0f), rp.y + (S(46.0f) - S(24.0f)) * 0.5f);
        if (opts[i].icon == 0)
            icons::MicPtt(dl, ip, S(24.0f), pal.TextWhite);
        else if (opts[i].icon == 1)
            icons::Mic(dl, ip, S(24.0f), pal.TextWhite, IM_COL32(0, 0, 0, 0), false, 4.0f, 2.0f, false);
        else
            icons::Mic(dl, ip, S(24.0f), pal.TextWhite, pal.DropdownBg, true, 4.0f, 2.0f, true);
        DrawTextIn(dl, ImVec2(rp.x + S(14.0f) + S(24.0f) + S(12.0f), rp.y),
                   ImVec2(rp.x + ds.x, rp.y + S(46.0f)), opts[i].label, 16.0f, pal.TextWhite, ImVec2(0.0f, 0.5f));
        if (clk)
        {
            SetMicMode(opts[i].mode);
            CloseDropdowns();
        }
        ImGui::PopID();
    }
    // divider + Settings row
    dl->AddRectFilled(ImVec2(dp.x, dp.y + S(46.0f) * 3.0f), ImVec2(dp.x + ds.x, dp.y + S(46.0f) * 3.0f + S(1.0f)),
                      pal.BorderWhite15);
    ImVec2 rp(dp.x, dp.y + S(46.0f) * 3.0f + S(1.0f));
    ImGui::PushID("micSettings");
    ImGui::SetCursorScreenPos(rp);
    bool btnClk = ImGui::InvisibleButton("row", ImVec2(ds.x, S(46.0f)));
    bool hov = ImGui::IsItemHovered();
    bool clk = btnClk || (hov && ImGui::IsMouseReleased(0));
    if (hov)
        CrispBorder(dl, rp, ImVec2(ds.x, S(46.0f)), S(2.5f), pal.Accent);
    DrawTextIn(dl, ImVec2(rp.x + S(42.0f), rp.y), ImVec2(rp.x + ds.x, rp.y + S(46.0f)),
               "Settings", 16.0f, pal.TextWhite, ImVec2(0.0f, 0.5f));
    if (clk)
    {
        CloseDropdowns();
        SwitchView(View::Audio);
    }
    ImGui::PopID();
}

// ---------------------------------------------------------------------------
// Camera dropdown (195px wide, On / Off)
// ---------------------------------------------------------------------------
void OverlayApp::CamDropdown(ImVec2 btnMin, ImVec2 btnMax)
{
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImVec2 dp(btnMin.x, btnMax.y + S(2.0f));
    ImVec2 ds(S(195.0f), S(46.0f) * 2.0f + S(1.0f));
    camDropMin = dp;
    camDropMax = ImVec2(dp.x + ds.x, dp.y + ds.y);

    dl->AddRectFilled(dp, camDropMax, pal.DropdownBg);
    CrispBorder(dl, dp, ds, S(1.0f), pal.BorderWhite10);
    for (int i = 0; i < 2; i++)
    {
        bool sel = (i == 0) ? cameraOn : !cameraOn;
        ImVec2 rp(dp.x, dp.y + S(46.0f) * (float)i);
        ImGui::PushID(i == 0 ? "camOn" : "camOff");
        ImGui::SetCursorScreenPos(rp);
        bool btnClk = ImGui::InvisibleButton("row", ImVec2(ds.x, S(46.0f)));
        bool hov = ImGui::IsItemHovered();
        bool clk = btnClk || (hov && ImGui::IsMouseReleased(0));
        if (sel || hov)
            CrispBorder(dl, rp, ImVec2(ds.x, S(46.0f)), S(2.5f), pal.Accent);
        ImVec2 ip(rp.x + S(14.0f), rp.y + (S(46.0f) - S(20.0f)) * 0.5f);
        if (i == 0)
            icons::CameraSmall(dl, ip, S(24.0f), pal.TextWhite);
        else
            icons::CameraSmallOff(dl, ip, S(24.0f), pal.TextWhite, pal.DropdownBg);
        DrawTextIn(dl, ImVec2(rp.x + S(14.0f) + S(24.0f) + S(12.0f), rp.y),
                   ImVec2(rp.x + ds.x, rp.y + S(46.0f)), i == 0 ? "On" : "Off", 16.0f,
                   pal.TextWhite, ImVec2(0.0f, 0.5f));
        if (clk)
        {
            SetCamera(i == 0, true);
            CloseDropdowns();
        }
        ImGui::PopID();
    }
}

// ---------------------------------------------------------------------------
// Shared select popup plane
// ---------------------------------------------------------------------------
void OverlayApp::RenderSelectPopups(ImVec2 ws)
{
    (void)ws;
    if (!overlayVisible)
    {
        selPopup.open = false;
        CloseDropdowns();
        CloseCardSubmenus();
        return;
    }

    // ---- <select> popups ----
    if (!selPopup.open) return;

    static const SelectOption themeOpts[3]  = { { "Red", 0 }, { "Blue", 1 }, { "Green", 2 } };
    static const SelectOption alignOpts[2]  = { { "Vertical", 0 }, { "Horizontal", 1 } };
    static const SelectOption audioCodecOpts[5] = {
        { "AAC (Standard, 192 kbps)", 0 },
        { "Opus (Low Latency, 160 kbps)", 1 },
        { "FLAC (Lossless Audio)", 2 },
        { "MP3 (Legacy, 192 kbps)", 3 },
        { "PCM (Uncompressed 16-bit)", 4 }
    };
    static const SelectOption presetOpts[4] = { { "Low (15 Mbps)", 0 }, { "Medium (30 Mbps)", 1 },
                                                { "High (50 Mbps)", 2 }, { "Custom", 3 } };
    static const SelectOption resOpts[5]    = { { "In-game (Native)", 0 }, { "2160p 4K UHD", 1 },
                                                { "1440p QHD", 2 }, { "1080p Full HD", 3 }, { "720p HD", 4 } };
    static const SelectOption codecOpts[4]  = {
        { "HEVC (H.265)", 0 },
        { "H.264 (AVC)", 1 },
        { "AV1 (Next-Gen)", 2 },
        { "VP9 (WebM / Web)", 3 }
    };
    static const SelectOption fpsOpts[4]    = { { "30 FPS", 30 }, { "60 FPS", 60 }, { "120 FPS", 120 }, { "144 FPS", 144 } };
    static const SelectOption timeUnitOpts[3] = { { "hrs", 0 }, { "min", 1 }, { "sec", 2 } };
    static const SelectOption sizeUnitOpts[2] = { { "MB", 0 }, { "GB", 1 } };
    static const SelectOption capSourceOpts[3] = {
        { "Entire Monitor (WGC - Best FPS / dGPU)", 2 },
        { "Entire Monitor (DXGI - Win10 no border)", 0 },
        { "Specific Window (WGC Game/App)", 1 }
    };
    static const SelectOption encoderOpts[4] = {
        { "Auto (Prefer dGPU / NVENC)", 0 },
        { "AMD AMF (Radeon)", 1 },
        { "NVIDIA NVENC (GeForce)", 2 },
        { "Intel Quick Sync (QSV)", 3 }
    };
    static const SelectOption rateControlOpts[3] = {
        { "VBR (Variable Bitrate)", 0 },
        { "CBR (Constant Bitrate)", 1 },
        { "CQP (Constant Quality)", 2 }
    };
    static const SelectOption containerOpts[5] = {
        { "MP4 (Standard)", 0 },
        { "MKV (Crash-proof)", 1 },
        { "MOV (QuickTime / Editing)", 2 },
        { "WebM (VP9/AV1 + Opus)", 3 },
        { "TS (MPEG-TS Stream)", 4 }
    };
    static const SelectOption colorRangeOpts[2] = {
        { "Limited (16-235)", 0 },
        { "Full RGB (0-255)", 1 }
    };
    static const SelectOption imgFmtOpts[3] = {
        { "PNG (Lossless, High Quality)", 0 },
        { "JPEG (Compressed, Compact)", 1 },
        { "BMP (Uncompressed Bitmap)", 2 }
    };
    static const SelectOption imgCapModeOpts[2] = {
        { "Full Screen (Entire Display)", 0 },
        { "Interactive Region (Sniper Crop Tool)", 1 }
    };
    static const SelectOption segModeOpts[3] = { { "Off", 0 }, { "Time", 1 }, { "Size", 2 } };
    const SelectOption* dynamicTrackSrcOpts = audioSourceSelectOpts.empty() ? nullptr : audioSourceSelectOpts.data();
    int dynamicTrackSrcCount = (int)audioSourceSelectOpts.size();
    static const SelectOption fallbackTrackSrcOpt = { "System Audio (All Speakers)", 0 };
    if (dynamicTrackSrcCount == 0)
    {
        dynamicTrackSrcOpts = &fallbackTrackSrcOpt;
        dynamicTrackSrcCount = 1;
    }
    const SelectOption* dynamicWinOpts = windowOptions.empty() ? nullptr : windowOptions.data();
    int dynamicWinCount = (int)windowOptions.size();
    static const SelectOption fallbackWinOpt = { "(No open game or window)", 0 };
    if (dynamicWinCount == 0)
    {
        dynamicWinOpts = &fallbackWinOpt;
        dynamicWinCount = 1;
    }
    const SelectOption* dynamicMonOpts = monitorOptions.empty() ? nullptr : monitorOptions.data();
    int dynamicMonCount = (int)monitorOptions.size();
    static const SelectOption fallbackMonOpt = { "Primary Display (Auto)", -1 };
    if (dynamicMonCount == 0)
    {
        dynamicMonOpts = &fallbackMonOpt;
        dynamicMonCount = 1;
    }

    int clicked = -1;
    switch (selPopup.which)
    {
    case SEL_THEME:       clicked = DrawSelectPopup(ImGui::GetBackgroundDrawList(), themeOpts, 3, (int)theme, &selPopup, pal.Accent, 13.5f); break;
    case SEL_HUDALIGN:    clicked = DrawSelectPopup(ImGui::GetBackgroundDrawList(), alignOpts, 2, hudConfig.vertical ? 0 : 1, &selPopup, pal.Accent, 13.5f); break;
    case SEL_AUDIOCODEC:  clicked = DrawSelectPopup(ImGui::GetBackgroundDrawList(), audioCodecOpts, 5, (int)audioCodec, &selPopup, pal.Accent, 12.5f); break;
    case SEL_PRESET:      clicked = DrawSelectPopup(ImGui::GetBackgroundDrawList(), presetOpts, 4, (int)videoConfig.preset, &selPopup, pal.Accent, 13.0f); break;
    case SEL_RES:         clicked = DrawSelectPopup(ImGui::GetBackgroundDrawList(), resOpts, 5, videoConfig.resolutionIdx, &selPopup, pal.Accent, 12.5f); break;
    case SEL_CODEC:
    {
        int cIdx = 0;
        if (strcmp(videoConfig.codec, "H.264") == 0) cIdx = 1;
        else if (strcmp(videoConfig.codec, "AV1") == 0) cIdx = 2;
        else if (strcmp(videoConfig.codec, "VP9") == 0) cIdx = 3;
        clicked = DrawSelectPopup(ImGui::GetBackgroundDrawList(), codecOpts, 4, cIdx, &selPopup, pal.Accent, 12.5f);
        break;
    }
    case SEL_FPS:         clicked = DrawSelectPopup(ImGui::GetBackgroundDrawList(), fpsOpts, 4, videoConfig.fps, &selPopup, pal.Accent, 13.0f); break;
    case SEL_SEGTIME_UNIT:clicked = DrawSelectPopup(ImGui::GetBackgroundDrawList(), timeUnitOpts, 3, videoConfig.segTimeUnit, &selPopup, pal.Accent, 13.0f); break;
    case SEL_SEGSIZE_UNIT:clicked = DrawSelectPopup(ImGui::GetBackgroundDrawList(), sizeUnitOpts, 2, videoConfig.segSizeUnit, &selPopup, pal.Accent, 13.0f); break;
    case SEL_CAPSOURCE:   clicked = DrawSelectPopup(ImGui::GetBackgroundDrawList(), capSourceOpts, 3, (int)videoConfig.captureSource, &selPopup, pal.Accent, 12.5f); break;
    case SEL_ENCODER:     clicked = DrawSelectPopup(ImGui::GetBackgroundDrawList(), encoderOpts, 4, videoConfig.encoderBackend, &selPopup, pal.Accent, 12.5f); break;
    case SEL_MONITOR:     clicked = DrawSelectPopup(ImGui::GetBackgroundDrawList(), dynamicMonOpts, dynamicMonCount, videoConfig.monitorIndex, &selPopup, pal.Accent, 12.0f); break;
    case SEL_WINDOWTARGET:clicked = DrawSelectPopup(ImGui::GetBackgroundDrawList(), dynamicWinOpts, dynamicWinCount, windowSelectIdx, &selPopup, pal.Accent, 12.0f); break;
    case SEL_RATECONTROL: clicked = DrawSelectPopup(ImGui::GetBackgroundDrawList(), rateControlOpts, 3, (int)videoConfig.rateControl, &selPopup, pal.Accent, 12.5f); break;
    case SEL_CONTAINER:   clicked = DrawSelectPopup(ImGui::GetBackgroundDrawList(), containerOpts, 5, (int)videoConfig.containerType, &selPopup, pal.Accent, 12.5f); break;
    case SEL_COLORRANGE:  clicked = DrawSelectPopup(ImGui::GetBackgroundDrawList(), colorRangeOpts, 2, (int)videoConfig.colorRange, &selPopup, pal.Accent, 12.5f); break;
    case SEL_IMGFORMAT:   clicked = DrawSelectPopup(ImGui::GetBackgroundDrawList(), imgFmtOpts, 3, (int)imageConfig.format, &selPopup, pal.Accent, 12.5f); break;
    case SEL_IMGCAPMODE:  clicked = DrawSelectPopup(ImGui::GetBackgroundDrawList(), imgCapModeOpts, 2, imageConfig.captureMode, &selPopup, pal.Accent, 12.5f); break;
    case SEL_AUTOSEGMENT: clicked = DrawSelectPopup(ImGui::GetBackgroundDrawList(), segModeOpts, 3, (int)videoConfig.autoSegment, &selPopup, pal.Accent, 13.0f); break;
    case SEL_TRACKSRC1:
    case SEL_TRACKSRC2:
    case SEL_TRACKSRC3:
    case SEL_TRACKSRC4:
    case SEL_TRACKSRC5:
    case SEL_TRACKSRC6:
    {
        int tIdx = selPopup.which - SEL_TRACKSRC1;
        int curVal = (tIdx >= 0 && tIdx < (int)audioTracks.size()) ? audioTracks[tIdx].sourceIdx : 0;
        clicked = DrawSelectPopup(ImGui::GetBackgroundDrawList(), dynamicTrackSrcOpts, dynamicTrackSrcCount, curVal, &selPopup, pal.Accent, 12.0f);
        break;
    }
    }
    if (clicked < 0) return;

    switch (selPopup.which)
    {
    case SEL_THEME:
    {
        ThemeId t = (ThemeId)clicked;
        theme = t;
        char msg[64];
        snprintf(msg, sizeof(msg), "%s theme applied", MakePalette(t).Name);
        EnqueueNotification(msg, NotifIcon::Record);
        if (host) host->SetTheme(t == ThemeId::Red ? "red" : t == ThemeId::Blue ? "blue" : "green", "#e52521");
        break;
    }
    case SEL_HUDALIGN:
        hudConfig.vertical = (clicked == 0);
        if (host) host->SetHudConfig(hudConfig);
        break;
    case SEL_AUDIOCODEC:
    {
        static const char* aNames[5] = { "aac", "opus", "flac", "mp3", "pcm" };
        audioCodec = (AudioCodecType)clicked;
        if (host && clicked >= 0 && clicked < 5) host->SetAudioConfig("audioCodec", aNames[clicked]);
        SaveConfig();
        break;
    }
    case SEL_PRESET:
    {
        videoConfig.preset = (Quality)clicked;
        static const int presetBitrates[4] = { 15, 30, 50, -1 };
        if (presetBitrates[clicked] > 0)
        {
            videoConfig.bitrateMbps = presetBitrates[clicked];
            RecalcDiskSpace();
        }
        if (host) host->SetVideoConfig(videoConfig);
        break;
    }
    case SEL_RES:
    {
        videoConfig.resolutionIdx = clicked;
        static const char* resMeta[5] = { "In-game", "2160p 4K", "1440p QHD", "1080p HD", "720p HD" };
        videoConfig.resolution = resMeta[clicked];
        if (host) host->SetVideoConfig(videoConfig);
        break;
    }
    case SEL_CODEC:
        if (clicked == 0) videoConfig.codec = "HEVC";
        else if (clicked == 1) videoConfig.codec = "H.264";
        else if (clicked == 2) videoConfig.codec = "AV1";
        else videoConfig.codec = "VP9";
        if (host) host->SetVideoConfig(videoConfig);
        break;
    case SEL_FPS:
        videoConfig.fps = fpsOpts[clicked].value;
        if (host) host->SetVideoConfig(videoConfig);
        break;
    case SEL_SEGTIME_UNIT:
        videoConfig.segTimeUnit = clicked;
        if (host) host->SetVideoConfig(videoConfig);
        break;
    case SEL_SEGSIZE_UNIT:
        videoConfig.segSizeUnit = clicked;
        if (host) host->SetVideoConfig(videoConfig);
        break;
    case SEL_CAPSOURCE:
        videoConfig.captureSource = (CaptureSourceType)capSourceOpts[clicked].value;
        if (videoConfig.captureSource == CaptureSourceType::Window)
            RefreshWindowList();
        else
            RefreshMonitorList();
        if (host) host->SetVideoConfig(videoConfig);
        break;
    case SEL_ENCODER:
        videoConfig.encoderBackend = encoderOpts[clicked].value;
        if (host) host->SetVideoConfig(videoConfig);
        break;
    case SEL_MONITOR:
        monitorSelectIdx = clicked;
        if (clicked >= 0 && clicked < (int)monitorList.size())
            videoConfig.monitorIndex = monitorList[clicked].index;
        if (host) host->SetVideoConfig(videoConfig);
        break;
    case SEL_WINDOWTARGET:
        windowSelectIdx = clicked;
        if (clicked >= 0 && clicked < (int)windowList.size())
        {
            videoConfig.targetWindowHwnd = windowList[clicked].hwnd;
            snprintf(videoConfig.targetWindowName, sizeof(videoConfig.targetWindowName), "%s", windowList[clicked].title.c_str());
        }
        if (host) host->SetVideoConfig(videoConfig);
        break;
    case SEL_RATECONTROL:
        videoConfig.rateControl = (RateControlMode)clicked;
        if (host) host->SetVideoConfig(videoConfig);
        break;
    case SEL_CONTAINER:
        videoConfig.containerType = (ContainerType)clicked;
        if (host) host->SetVideoConfig(videoConfig);
        break;
    case SEL_COLORRANGE:
        videoConfig.colorRange = (ColorRangeMode)clicked;
        if (host) host->SetVideoConfig(videoConfig);
        break;
    case SEL_IMGFORMAT:
        imageConfig.format = (ImageFormat)clicked;
        if (host) host->SetImageConfig(imageConfig);
        break;
    case SEL_IMGCAPMODE:
        imageConfig.captureMode = clicked;
        if (host) host->SetImageConfig(imageConfig);
        break;
    case SEL_AUTOSEGMENT:
        videoConfig.autoSegment = (SegmentMode)clicked;
        if (host) host->SetVideoConfig(videoConfig);
        break;
    case SEL_TRACKSRC1:
    case SEL_TRACKSRC2:
    case SEL_TRACKSRC3:
    case SEL_TRACKSRC4:
    case SEL_TRACKSRC5:
    case SEL_TRACKSRC6:
    {
        int tIdx = selPopup.which - SEL_TRACKSRC1;
        if (tIdx >= 0 && tIdx < (int)audioTracks.size() &&
            clicked >= 0 && clicked < (int)audioSourceList.size())
        {
            const AudioSourceOption& opt = audioSourceList[clicked];
            audioTracks[tIdx].sourceIdx = clicked;
            audioTracks[tIdx].type = opt.type;
            audioTracks[tIdx].pid = opt.pid;
            snprintf(audioTracks[tIdx].id, sizeof(audioTracks[tIdx].id), "%s", opt.id.c_str());
            snprintf(audioTracks[tIdx].name, sizeof(audioTracks[tIdx].name), "%s", opt.shortLabel.c_str());
        }
        break;
    }
    }
    selPopup.open = false;
    SaveConfig();
}

} // namespace ov
