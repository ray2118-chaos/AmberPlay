// ============================================================================
//  overlay/OverlayApp.cpp — core: lifecycle, frame orchestration, hotkeys,
//  capture-flow state changes and the 2-stage notification timeline.
//  View rendering lives in OverlayMainView / OverlaySettingsViews /
//  OverlayCaptureViews / OverlayGalleryView / OverlayHud / OverlayNotification.
// ============================================================================
#include "OverlayApp.h"
#include "GalleryMediaManager.h"
#include <imgui.h>
#include <cmath>
#include <cstring>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <chrono>
#include <algorithm>
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shellapi.h>

#ifdef DrawText
#undef DrawText
#endif

namespace ov {

// ===========================================================================
//  Key name helper (keybind capture)
// ===========================================================================
static void KeyName(ImGuiKey k, char* out, size_t n)
{
    if (k >= ImGuiKey_A && k <= ImGuiKey_Z)      { snprintf(out, n, "%c", 'A' + (int)(k - ImGuiKey_A)); return; }
    if (k >= ImGuiKey_0 && k <= ImGuiKey_9)      { snprintf(out, n, "%c", '0' + (int)(k - ImGuiKey_0)); return; }
    if (k >= ImGuiKey_F1 && k <= ImGuiKey_F12)   { snprintf(out, n, "F%d", 1 + (int)(k - ImGuiKey_F1)); return; }
    switch (k)
    {
    case ImGuiKey_GraveAccent: snprintf(out, n, "`"); return;
    case ImGuiKey_Minus:       snprintf(out, n, "-"); return;
    case ImGuiKey_Equal:       snprintf(out, n, "="); return;
    case ImGuiKey_Comma:       snprintf(out, n, ","); return;
    case ImGuiKey_Period:      snprintf(out, n, "."); return;
    case ImGuiKey_Slash:       snprintf(out, n, "/"); return;
    case ImGuiKey_Semicolon:   snprintf(out, n, ";"); return;
    case ImGuiKey_Apostrophe:  snprintf(out, n, "'"); return;
    case ImGuiKey_LeftBracket: snprintf(out, n, "["); return;
    case ImGuiKey_RightBracket:snprintf(out, n, "]"); return;
    case ImGuiKey_Backslash:   snprintf(out, n, "\\"); return;
    case ImGuiKey_Space:       snprintf(out, n, "Space"); return;
    case ImGuiKey_Tab:         snprintf(out, n, "Tab"); return;
    case ImGuiKey_Enter:       snprintf(out, n, "Enter"); return;
    case ImGuiKey_Backspace:   snprintf(out, n, "Backspace"); return;
    case ImGuiKey_UpArrow:     snprintf(out, n, "Up"); return;
    case ImGuiKey_DownArrow:   snprintf(out, n, "Down"); return;
    case ImGuiKey_LeftArrow:   snprintf(out, n, "Left"); return;
    case ImGuiKey_RightArrow:  snprintf(out, n, "Right"); return;
    default:
        snprintf(out, n, "%s", ImGui::GetKeyName(k));
        return;
    }
}

static std::filesystem::path GetConfigFilePath()
{
    wchar_t appData[MAX_PATH] = L"";
    DWORD len = GetEnvironmentVariableW(L"APPDATA", appData, MAX_PATH);
    std::filesystem::path baseDir;
    if (len == 0 || appData[0] == L'\0')
    {
        wchar_t userProfile[MAX_PATH] = L"";
        GetEnvironmentVariableW(L"USERPROFILE", userProfile, MAX_PATH);
        baseDir = std::filesystem::path(userProfile) / L"AppData" / L"Roaming";
    }
    else
    {
        baseDir = std::filesystem::path(appData);
    }
    std::filesystem::path dir = baseDir / L"AmberPlay";
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    std::filesystem::path newPath = dir / L"settings.ini";
    return newPath;
}

void OverlayApp::SaveConfig()
{
    std::filesystem::path path = GetConfigFilePath();
    FILE* f = _wfopen(path.c_str(), L"w");
    if (!f) return;

    auto cleanIni = [](const char* s) -> std::string {
        std::string out;
        if (!s) return out;
        out.reserve(strlen(s));
        for (; *s; ++s) {
            if (*s != '\r' && *s != '\n') out.push_back(*s);
        }
        return out;
    };

    fprintf(f, "[General]\n");
    fprintf(f, "theme=%d\n", (int)theme);
    fprintf(f, "startWithWindows=%d\n", generalPrefs.startWithWindows ? 1 : 0);
    fprintf(f, "desktopCapture=%d\n", generalPrefs.desktopCapture ? 1 : 0);
    fprintf(f, "notifications=%d\n", generalPrefs.notifications ? 1 : 0);
    fprintf(f, "captureCursor=%d\n", generalPrefs.captureCursor ? 1 : 0);
    fprintf(f, "excludeOverlay=%d\n", generalPrefs.excludeOverlay ? 1 : 0);
    fprintf(f, "gameSubfolders=%d\n", generalPrefs.gameSubfolders ? 1 : 0);

    fprintf(f, "\n[Recordings]\n");
    fprintf(f, "videoPath=%s\n", cleanIni(videoPath).c_str());
    fprintf(f, "tempPath=%s\n", cleanIni(tempPath).c_str());

    fprintf(f, "\n[Video]\n");
    fprintf(f, "captureSource=%d\n", (int)videoConfig.captureSource);
    fprintf(f, "monitorIndex=%d\n", videoConfig.monitorIndex);
    fprintf(f, "targetWindowName=%s\n", cleanIni(videoConfig.targetWindowName).c_str());
    fprintf(f, "rateControl=%d\n", (int)videoConfig.rateControl);
    fprintf(f, "cqpQp=%d\n", videoConfig.cqpQp);
    fprintf(f, "containerType=%d\n", (int)videoConfig.containerType);
    fprintf(f, "colorRange=%d\n", (int)videoConfig.colorRange);
    fprintf(f, "preset=%d\n", (int)videoConfig.preset);
    fprintf(f, "resolutionIdx=%d\n", videoConfig.resolutionIdx);
    fprintf(f, "codec=%s\n", videoConfig.codec ? videoConfig.codec : "HEVC");
    fprintf(f, "encoderBackend=%d\n", videoConfig.encoderBackend);
    fprintf(f, "fps=%d\n", videoConfig.fps);
    fprintf(f, "bitrateMbps=%d\n", videoConfig.bitrateMbps);
    fprintf(f, "replayLengthMins=%d\n", videoConfig.replayLengthMins);
    fprintf(f, "autoSegment=%d\n", (int)videoConfig.autoSegment);
    fprintf(f, "segTimeValue=%d\n", videoConfig.segTimeValue);
    fprintf(f, "segTimeUnit=%d\n", videoConfig.segTimeUnit);
    fprintf(f, "segSizeValue=%d\n", videoConfig.segSizeValue);
    fprintf(f, "segSizeUnit=%d\n", videoConfig.segSizeUnit);

    fprintf(f, "\n[Audio]\n");
    fprintf(f, "micMode=%d\n", (int)micMode);
    fprintf(f, "lastActiveMicMode=%d\n", (int)lastActiveMicMode);
    fprintf(f, "systemSoundOnly=%d\n", systemSoundOnly ? 1 : 0);
    fprintf(f, "audioCodec=%d\n", (int)audioCodec);

    fprintf(f, "\n[HUD]\n");
    fprintf(f, "cornerIndex=%d\n", hudConfig.cornerIndex);
    fprintf(f, "posX=%d\n", hudConfig.posX);
    fprintf(f, "posY=%d\n", hudConfig.posY);
    fprintf(f, "enabled=%d\n", hudConfig.enabled ? 1 : 0);
    fprintf(f, "size=%d\n", hudConfig.size);
    fprintf(f, "vertical=%d\n", hudConfig.vertical ? 1 : 0);
    fprintf(f, "showRec=%d\n", hudConfig.showRec ? 1 : 0);
    fprintf(f, "showReplay=%d\n", hudConfig.showReplay ? 1 : 0);
    fprintf(f, "showMic=%d\n", hudConfig.showMic ? 1 : 0);
    fprintf(f, "showCam=%d\n", hudConfig.showCam ? 1 : 0);

    fprintf(f, "\n[Image]\n");
    fprintf(f, "format=%d\n", (int)imageConfig.format);
    fprintf(f, "jpgQuality=%d\n", imageConfig.jpgQuality);
    fprintf(f, "copyToClipboard=%d\n", imageConfig.copyToClipboard ? 1 : 0);
    fprintf(f, "captureCursor=%d\n", imageConfig.captureCursor ? 1 : 0);
    fprintf(f, "flashScreen=%d\n", imageConfig.flashScreen ? 1 : 0);
    fprintf(f, "showNotification=%d\n", imageConfig.showNotification ? 1 : 0);
    fprintf(f, "captureMode=%d\n", imageConfig.captureMode);

    fprintf(f, "\n[AudioTracks]\n");
    int tc = (int)audioTracks.size();
    if (tc > kMaxAudioTracks) tc = kMaxAudioTracks;
    fprintf(f, "count=%d\n", tc);
    for (int i = 0; i < tc; i++) {
        const AudioTrackSlot& t = audioTracks[i];
        fprintf(f, "track%d_type=%d\n", i + 1, (int)t.type);
        fprintf(f, "track%d_id=%s\n", i + 1, cleanIni(t.id).c_str());
        fprintf(f, "track%d_name=%s\n", i + 1, cleanIni(t.name).c_str());
        fprintf(f, "track%d_vol=%d\n", i + 1, t.volume);
        fprintf(f, "track%d_muted=%d\n", i + 1, t.muted ? 1 : 0);
    }

    fprintf(f, "\n[Shortcuts]\n");
    for (int i = 0; i < 7; i++)
    {
        fprintf(f, "%s=%s\n", shortcuts[i].bindId, cleanIni(shortcuts[i].combo).c_str());
    }

    fclose(f);
}

void OverlayApp::LoadConfig()
{
    std::filesystem::path path = GetConfigFilePath();
    FILE* f = _wfopen(path.c_str(), L"r");
    if (!f) return;

    char line[512];
    char currentSection[64] = "";

    while (fgets(line, sizeof(line), f))
    {
        char* p = line;
        while (*p == ' ' || *p == '\t') p++;
        char* end = p + strlen(p);
        while (end > p && (*(end - 1) == '\r' || *(end - 1) == '\n' || *(end - 1) == ' ' || *(end - 1) == '\t'))
        {
            end--;
            *end = '\0';
        }
        if (*p == '\0' || *p == '#' || *p == ';') continue;

        if (*p == '[' && end > p && *(end - 1) == ']')
        {
            *(end - 1) = '\0';
            snprintf(currentSection, sizeof(currentSection), "%s", p + 1);
            continue;
        }

        char* eq = strchr(p, '=');
        if (!eq) continue;
        *eq = '\0';
        char* key = p;
        char* val = eq + 1;

        char* kend = key + strlen(key);
        while (kend > key && (*(kend - 1) == ' ' || *(kend - 1) == '\t')) { kend--; *kend = '\0'; }
        while (*val == ' ' || *val == '\t') val++;

        if (strcmp(currentSection, "General") == 0)
        {
            if (strcmp(key, "theme") == 0) theme = (ThemeId)std::clamp(atoi(val), 0, 2);
            else if (strcmp(key, "startWithWindows") == 0) generalPrefs.startWithWindows = (atoi(val) != 0);
            else if (strcmp(key, "desktopCapture") == 0) generalPrefs.desktopCapture = (atoi(val) != 0);
            else if (strcmp(key, "notifications") == 0) generalPrefs.notifications = (atoi(val) != 0);
            else if (strcmp(key, "captureCursor") == 0) generalPrefs.captureCursor = (atoi(val) != 0);
            else if (strcmp(key, "excludeOverlay") == 0) generalPrefs.excludeOverlay = (atoi(val) != 0);
            else if (strcmp(key, "gameSubfolders") == 0) generalPrefs.gameSubfolders = (atoi(val) != 0);
        }
        else if (strcmp(currentSection, "Recordings") == 0)
        {
            if (strcmp(key, "videoPath") == 0 && val[0] != '\0') snprintf(videoPath, sizeof(videoPath), "%s", val);
            else if (strcmp(key, "tempPath") == 0 && val[0] != '\0') snprintf(tempPath, sizeof(tempPath), "%s", val);
        }
        else if (strcmp(currentSection, "Video") == 0)
        {
            if (strcmp(key, "preset") == 0) videoConfig.preset = (Quality)std::clamp(atoi(val), 0, 3);
            else if (strcmp(key, "resolutionIdx") == 0)
            {
                videoConfig.resolutionIdx = std::clamp(atoi(val), 0, 4);
                static const char* resMeta[5] = { "In-game", "2160p 4K", "1440p QHD", "1080p HD", "720p HD" };
                videoConfig.resolution = resMeta[videoConfig.resolutionIdx];
            }
            else if (strcmp(key, "codec") == 0)
            {
                if (strcmp(val, "H.264") == 0) videoConfig.codec = "H.264";
                else if (strcmp(val, "AV1") == 0) videoConfig.codec = "AV1";
                else if (strcmp(val, "VP9") == 0) videoConfig.codec = "VP9";
                else videoConfig.codec = "HEVC";
            }
            else if (strcmp(key, "fps") == 0)
            {
                int f = atoi(val);
                if (f == 30 || f == 60 || f == 120 || f == 144) videoConfig.fps = f;
            }
            else if (strcmp(key, "bitrateMbps") == 0) videoConfig.bitrateMbps = std::clamp(atoi(val), 10, 130);
            else if (strcmp(key, "replayLengthMins") == 0) videoConfig.replayLengthMins = std::clamp(atoi(val), 1, 20);
            else if (strcmp(key, "autoSegment") == 0) videoConfig.autoSegment = (SegmentMode)std::clamp(atoi(val), 0, 2);
            else if (strcmp(key, "segTimeValue") == 0) videoConfig.segTimeValue = std::max(1, atoi(val));
            else if (strcmp(key, "segTimeUnit") == 0) videoConfig.segTimeUnit = std::clamp(atoi(val), 0, 2);
            else if (strcmp(key, "segSizeValue") == 0) videoConfig.segSizeValue = std::max(1, atoi(val));
            else if (strcmp(key, "segSizeUnit") == 0) videoConfig.segSizeUnit = std::clamp(atoi(val), 0, 1);
            else if (strcmp(key, "captureSource") == 0) videoConfig.captureSource = (CaptureSourceType)std::clamp(atoi(val), 0, 2);
            else if (strcmp(key, "encoderBackend") == 0) videoConfig.encoderBackend = std::clamp(atoi(val), 0, 3);
            else if (strcmp(key, "monitorIndex") == 0) videoConfig.monitorIndex = std::clamp(atoi(val), -1, 16);
            else if (strcmp(key, "targetWindowName") == 0 && val[0] != '\0') snprintf(videoConfig.targetWindowName, sizeof(videoConfig.targetWindowName), "%s", val);
            else if (strcmp(key, "rateControl") == 0) videoConfig.rateControl = (RateControlMode)std::clamp(atoi(val), 0, 2);
            else if (strcmp(key, "cqpQp") == 0) videoConfig.cqpQp = std::clamp(atoi(val), 14, 34);
            else if (strcmp(key, "containerType") == 0) videoConfig.containerType = (ContainerType)std::clamp(atoi(val), 0, 4);
            else if (strcmp(key, "colorRange") == 0) videoConfig.colorRange = (ColorRangeMode)std::clamp(atoi(val), 0, 1);
        }
        else if (strcmp(currentSection, "Audio") == 0)
        {
            if (strcmp(key, "micMode") == 0)
            {
                micMode = (MicMode)std::clamp(atoi(val), 0, 2);
                if (micMode != MicMode::Off) lastActiveMicMode = micMode;
            }
            else if (strcmp(key, "lastActiveMicMode") == 0)
            {
                MicMode lm = (MicMode)std::clamp(atoi(val), 0, 1);
                lastActiveMicMode = lm;
            }
            else if (strcmp(key, "systemSoundOnly") == 0) systemSoundOnly = (atoi(val) != 0);
            else if (strcmp(key, "audioCodec") == 0) audioCodec = (AudioCodecType)std::clamp(atoi(val), 0, 4);
        }
        else if (strcmp(currentSection, "HUD") == 0)
        {
            if (strcmp(key, "cornerIndex") == 0) hudConfig.cornerIndex = std::clamp(atoi(val), 0, 4);
            else if (strcmp(key, "posX") == 0) hudConfig.posX = std::clamp(atoi(val), 0, 100);
            else if (strcmp(key, "posY") == 0) hudConfig.posY = std::clamp(atoi(val), 0, 100);
            else if (strcmp(key, "enabled") == 0) hudConfig.enabled = (atoi(val) != 0);
            else if (strcmp(key, "size") == 0) hudConfig.size = std::clamp(atoi(val), 12, 56);
            else if (strcmp(key, "vertical") == 0) hudConfig.vertical = (atoi(val) != 0);
            else if (strcmp(key, "showRec") == 0) hudConfig.showRec = (atoi(val) != 0);
            else if (strcmp(key, "showReplay") == 0) hudConfig.showReplay = (atoi(val) != 0);
            else if (strcmp(key, "showMic") == 0) hudConfig.showMic = (atoi(val) != 0);
            else if (strcmp(key, "showCam") == 0) hudConfig.showCam = (atoi(val) != 0);
        }
        else if (strcmp(currentSection, "Image") == 0)
        {
            if (strcmp(key, "format") == 0) imageConfig.format = (ImageFormat)std::clamp(atoi(val), 0, 2);
            else if (strcmp(key, "jpgQuality") == 0) imageConfig.jpgQuality = std::clamp(atoi(val), 50, 100);
            else if (strcmp(key, "copyToClipboard") == 0) imageConfig.copyToClipboard = (atoi(val) != 0);
            else if (strcmp(key, "captureCursor") == 0) imageConfig.captureCursor = (atoi(val) != 0);
            else if (strcmp(key, "flashScreen") == 0) imageConfig.flashScreen = (atoi(val) != 0);
            else if (strcmp(key, "showNotification") == 0) imageConfig.showNotification = (atoi(val) != 0);
            else if (strcmp(key, "captureMode") == 0) imageConfig.captureMode = std::clamp(atoi(val), 0, 1);
        }
        else if (strcmp(currentSection, "AudioTracks") == 0)
        {
            if (strcmp(key, "count") == 0) {
                int c = std::clamp(atoi(val), 1, kMaxAudioTracks);
                audioTracks.resize(c);
            } else {
                for (int i = 0; i < kMaxAudioTracks; i++) {
                    char kType[32], kId[32], kName[32], kVol[32], kMuted[32];
                    snprintf(kType, sizeof(kType), "track%d_type", i + 1);
                    snprintf(kId, sizeof(kId), "track%d_id", i + 1);
                    snprintf(kName, sizeof(kName), "track%d_name", i + 1);
                    snprintf(kVol, sizeof(kVol), "track%d_vol", i + 1);
                    snprintf(kMuted, sizeof(kMuted), "track%d_muted", i + 1);
                    if (strcmp(key, kType) == 0 || strcmp(key, kId) == 0 ||
                        strcmp(key, kName) == 0 || strcmp(key, kVol) == 0 || strcmp(key, kMuted) == 0) {
                        if ((int)audioTracks.size() <= i) audioTracks.resize(i + 1);
                        if (strcmp(key, kType) == 0) audioTracks[i].type = (TrackSourceType)std::clamp(atoi(val), 0, 2);
                        else if (strcmp(key, kId) == 0) snprintf(audioTracks[i].id, sizeof(audioTracks[i].id), "%s", val);
                        else if (strcmp(key, kName) == 0) snprintf(audioTracks[i].name, sizeof(audioTracks[i].name), "%s", val);
                        else if (strcmp(key, kVol) == 0) audioTracks[i].volume = std::clamp(atoi(val), 0, 100);
                        else if (strcmp(key, kMuted) == 0) audioTracks[i].muted = (atoi(val) != 0);
                    }
                }
            }
        }
        else if (strcmp(currentSection, "Shortcuts") == 0)
        {
            for (int i = 0; i < 7; i++)
            {
                if (strcmp(shortcuts[i].bindId, key) == 0 && val[0] != '\0')
                {
                    snprintf(shortcuts[i].combo, sizeof(shortcuts[i].combo), "%s", val);
                    break;
                }
            }
        }
    }
    fclose(f);

    pal = MakePalette(theme);

    // Migrate old default Videos\Captures path to Videos\AmberPlay (custom paths untouched)
    if (videoPath[0] != '\0')
    {
        std::string vp(videoPath);
        while (vp.size() > 1 && (vp.back() == '\\' || vp.back() == '/')) vp.pop_back();
        const std::string oldWin = "\\Videos\\Captures";
        const std::string oldPos = "/Videos/Captures";
        auto endsWithCi = [](const std::string& s, const std::string& suffix) {
            if (s.size() < suffix.size()) return false;
            return _stricmp(s.c_str() + (s.size() - suffix.size()), suffix.c_str()) == 0;
        };
        if (endsWithCi(vp, oldWin) || endsWithCi(vp, oldPos))
        {
            vp.replace(vp.size() - 8, 8, "AmberPlay"); // replace "Captures" with "AmberPlay"
            snprintf(videoPath, sizeof(videoPath), "%s", vp.c_str());
        }
    }

    // Ensure at least 1 audio track exists (default: System Audio)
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

    // Re-sync track source indices with currently scanned live sources
    if (!audioSourceList.empty())
    {
        SetAudioSourceList(audioSourceList);
    }
}

// ===========================================================================
//  Init / frame
// ===========================================================================
void OverlayApp::Init(float uiScale, IOverlayHost* h, const char* fontDir)
{
    scale = uiScale > 0.05f ? uiScale : 1.0f;
    host  = h;
    SetWidgetScale(scale);
    SetFontProvider(&OverlayFontFor);
    if (fontDir) LoadOverlayFonts(scale, fontDir);
    pal = MakePalette(theme);

    ImGuiStyle& st = ImGui::GetStyle();
    st.ScrollbarSize = S(6.0f);
    st.ScrollbarRounding = 0.0f;
    st.Colors[ImGuiCol_ScrollbarBg]          = ToVec4(IM_COL32(0, 0, 0, 0));
    st.Colors[ImGuiCol_ScrollbarGrab]        = ToVec4(pal.ScrollThumb);
    st.Colors[ImGuiCol_ScrollbarGrabHovered] = ToVec4(pal.ScrollThumbHover);
    st.Colors[ImGuiCol_ScrollbarGrabActive]  = ToVec4(pal.ScrollThumbHover);

    LoadConfig();
    InitDefaultPaths();
    SaveConfig();
    ScanGalleryDirectory();
}

void OverlayApp::UpdateScale(float uiScale)
{
    scale = uiScale > 0.05f ? uiScale : 1.0f;
    SetWidgetScale(scale);
    ImGuiStyle& st = ImGui::GetStyle();
    st.ScrollbarSize = S(6.0f);
}

void OverlayApp::InitDefaultPaths()
{
    auto wideToUtf8Local = [](const wchar_t* w) -> std::string {
        if (!w || !w[0]) return {};
        int len = WideCharToMultiByte(CP_UTF8, 0, w, -1, nullptr, 0, nullptr, nullptr);
        if (len <= 1) return {};
        std::string s(len - 1, '\0');
        WideCharToMultiByte(CP_UTF8, 0, w, -1, &s[0], len, nullptr, nullptr);
        return s;
    };

    if (videoPath[0] == '\0')
    {
        wchar_t userProfile[MAX_PATH] = L"";
        DWORD len = GetEnvironmentVariableW(L"USERPROFILE", userProfile, MAX_PATH);
        if (len > 0)
            snprintf(videoPath, sizeof(videoPath), "%s\\Videos\\AmberPlay", wideToUtf8Local(userProfile).c_str());
        else
            snprintf(videoPath, sizeof(videoPath), "C:\\AmberPlay");
    }

    if (tempPath[0] == '\0')
    {
        wchar_t tempEnv[MAX_PATH] = L"";
        DWORD len = GetEnvironmentVariableW(L"TEMP", tempEnv, MAX_PATH);
        if (len > 0)
            snprintf(tempPath, sizeof(tempPath), "%s\\AmberPlay\\", wideToUtf8Local(tempEnv).c_str());
        else
            snprintf(tempPath, sizeof(tempPath), "C:\\Temp\\");
    }

    std::error_code ec;
    std::filesystem::create_directories(std::filesystem::u8path(videoPath), ec);
    std::filesystem::create_directories(std::filesystem::u8path(tempPath), ec);
}

void OverlayApp::ScanGalleryDirectory(const char* dirPath)
{
    const char* targetDir = dirPath ? dirPath : videoPath;
    if (!targetDir || targetDir[0] == '\0')
        return;

    galleryItems.clear();
    std::error_code ec;
    std::filesystem::path targetPath = std::filesystem::u8path(targetDir);
    if (!std::filesystem::exists(targetPath, ec))
        return;

    struct FoundFile {
        std::filesystem::path path;
        std::filesystem::file_time_type lastWrite;
        uintmax_t size;
        bool isVideo;
    };
    std::vector<FoundFile> files;

    for (const auto& entry : std::filesystem::recursive_directory_iterator(
             targetPath, std::filesystem::directory_options::skip_permission_denied, ec))
    {
        if (ec) { ec.clear(); continue; }
        if (entry.is_regular_file())
        {
            std::string ext = entry.path().extension().u8string();
            std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return (char)::tolower(c); });
            bool isVid = (ext == ".mp4" || ext == ".mkv" || ext == ".mov" || ext == ".webm" || ext == ".ts");
            bool isImg = (ext == ".png" || ext == ".jpg" || ext == ".jpeg" || ext == ".bmp");
            if (isVid || isImg)
            {
                files.push_back({entry.path(), entry.last_write_time(ec), entry.file_size(ec), isVid});
            }
        }
    }

    // Sort newest first
    std::sort(files.begin(), files.end(), [](const FoundFile& a, const FoundFile& b) {
        return a.lastWrite > b.lastWrite;
    });

    uint64_t idCounter = 1;
    for (const auto& f : files)
    {
        GalleryItem it{};
        it.id = idCounter++;
        it.isVideo = f.isVideo;
        std::filesystem::path parentDir = f.path.parent_path();
        std::string appLabel = "Capture";
        if (parentDir != targetPath && !parentDir.filename().empty())
            appLabel = parentDir.filename().u8string();
        snprintf(it.app, sizeof(it.app), "%s", appLabel.c_str());
        snprintf(it.title, sizeof(it.title), "%s", f.path.filename().u8string().c_str());
        it.filePath = f.path.u8string();
        snprintf(it.resolution, sizeof(it.resolution), "1920x1080");

        if (f.size >= 1024ULL * 1024ULL * 1024ULL)
            snprintf(it.size, sizeof(it.size), "%.2f GB", (double)f.size / (1024.0 * 1024.0 * 1024.0));
        else if (f.size >= 1024ULL * 1024ULL)
            snprintf(it.size, sizeof(it.size), "%d MB", (int)(f.size / (1024ULL * 1024ULL)));
        else
            snprintf(it.size, sizeof(it.size), "%d KB", (int)(f.size / 1024ULL));

        // Format modification timestamp
        auto sctp = std::chrono::time_point_cast<std::chrono::system_clock::duration>(
            f.lastWrite - std::filesystem::file_time_type::clock::now() + std::chrono::system_clock::now());
        std::time_t ctime = std::chrono::system_clock::to_time_t(sctp);
        std::tm ltime{};
        localtime_s(&ltime, &ctime);
        char timeBuf[32];
        std::strftime(timeBuf, sizeof(timeBuf), "%Y-%m-%d %H:%M", &ltime);
        snprintf(it.timestamp, sizeof(it.timestamp), "%s", timeBuf);

        int mediaW = 1920, mediaH = 1080, durSec = 0;
        bool hasInfo = GalleryMediaManager::GetMediaInfo(it.filePath, it.isVideo, mediaW, mediaH, durSec);
        if (hasInfo && mediaW > 0 && mediaH > 0)
        {
            snprintf(it.resolution, sizeof(it.resolution), "%dx%d", mediaW, mediaH);
        }

        if (f.isVideo)
        {
            it.durationSec = durSec;
            if (durSec > 0)
            {
                snprintf(it.duration, sizeof(it.duration), "%02d:%02d", durSec / 60, durSec % 60);
            }
            else
            {
                snprintf(it.duration, sizeof(it.duration), "--:--");
            }
            snprintf(it.meta, sizeof(it.meta), "%s • %s", it.resolution, it.size);
        }
        else
        {
            std::string imgExt = f.path.extension().string();
            if (!imgExt.empty() && imgExt[0] == '.') imgExt.erase(imgExt.begin());
            std::transform(imgExt.begin(), imgExt.end(), imgExt.begin(), [](unsigned char c) { return (char)::toupper(c); });
            if (imgExt == "JPEG") imgExt = "JPG";
            snprintf(it.duration, sizeof(it.duration), "%s", imgExt.empty() ? "IMG" : imgExt.c_str());
            it.durationSec = 0;
            snprintf(it.meta, sizeof(it.meta), "%s • Image", it.size);
        }

        galleryItems.push_back(it);
    }

    RecalcDiskSpace();
}

void OverlayApp::RecalcDiskSpace()
{
    // total MB = (Mbps * 60 s * minutes) / 8 bits-per-byte — identical to the JS
    float totalMB = (float)(videoConfig.bitrateMbps * 60 * videoConfig.replayLengthMins) / 8.0f;
    if (totalMB >= 1024.0f) snprintf(diskLabel, sizeof(diskLabel), "%.2f GB", totalMB / 1024.0f);
    else                    snprintf(diskLabel, sizeof(diskLabel), "%d MB", (int)(totalMB + 0.5f));
    snprintf(replayLenLabel, sizeof(replayLenLabel), "%.1f %s", (float)videoConfig.replayLengthMins,
             videoConfig.replayLengthMins == 1 ? "minute" : "minutes");
}

void OverlayApp::Render(float tSec)
{
    time = tSec;
    ImGuiIO& io = ImGui::GetIO();
    ImVec2 ws = io.DisplaySize;
    pal = MakePalette(theme);

    // Drain thread-safe notifications, gallery rescans, and update check results from background workers
    {
        std::vector<PendingNotif> notifs;
        bool needScan = false;
        bool gotUpdate = false, updAvail = false;
        std::string updTag, updMsg;
        {
            std::lock_guard<std::mutex> lock(pendingMutex);
            notifs.swap(pendingNotifs);
            needScan = pendingGalleryScan;
            pendingGalleryScan = false;
            if (pendingUpdateResult)
            {
                gotUpdate = true;
                updAvail = pendingUpdateAvailable;
                updTag = std::move(pendingUpdateTag);
                updMsg = std::move(pendingUpdateMsg);
                pendingUpdateResult = false;
            }
        }
        for (const auto& n : notifs)
            EnqueueNotification(n.msg.c_str(), n.icon);
        if (needScan)
            ScanGalleryDirectory();
        if (gotUpdate)
        {
            updateCheckInProgress = false;
            updateAvailable = updAvail;
            latestReleaseTag = std::move(updTag);
            updateStatusText = std::move(updMsg);
        }
    }

    if (isRecording && !isPaused) recordingSeconds += io.DeltaTime;
    if (screenshotFlashT > 0.0) screenshotFlashT -= io.DeltaTime;

    // Periodically refresh gallery item count when overlay is visible so external deletions update live
    if (overlayVisible && (tSec - lastGalleryCheckTime) >= 2.0)
    {
        lastGalleryCheckTime = tSec;
        std::error_code ec;
        std::filesystem::path vp = std::filesystem::u8path(videoPath);
        if (videoPath[0] != '\0' && std::filesystem::exists(vp, ec))
        {
            size_t diskCount = 0;
            for (const auto& entry : std::filesystem::recursive_directory_iterator(
                     vp, std::filesystem::directory_options::skip_permission_denied, ec))
            {
                if (ec) { ec.clear(); continue; }
                if (!entry.is_regular_file()) continue;
                std::string ext = entry.path().extension().u8string();
                std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return (char)::tolower(c); });
                if (ext == ".mp4" || ext == ".mkv" || ext == ".mov" || ext == ".webm" || ext == ".ts" ||
                    ext == ".png" || ext == ".jpg" || ext == ".jpeg" || ext == ".bmp")
                    diskCount++;
            }
            if (diskCount != galleryItems.size())
                ScanGalleryDirectory();
        }
    }

    // media player simulation only when real FFmpeg player isn't open
    if (mediaModal.open && mediaModal.isPlaying && !GalleryMediaManager::GetVideoPlayer().IsOpen())
    {
        mediaModal.currentSec += io.DeltaTime;
        if (mediaModal.currentSec >= mediaModal.totalSec)
        {
            mediaModal.currentSec = mediaModal.totalSec;
            mediaModal.isPlaying = false;                 // stopMediaModalPlayback()
        }
    }

    HandleHotkeys();

    ImGui::SetNextWindowPos(ImVec2(0, 0));
    ImGui::SetNextWindowSize(ws);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGuiWindowFlags wf = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
                          ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse |
                          ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBringToFrontOnFocus |
                          ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoFocusOnAppearing;
    ImGui::Begin("##OverlayRoot", nullptr, wf);
    {
        RenderBackground(ws);
        if (overlayVisible)
        {
            ImGui::GetWindowDrawList()->AddRectFilled(ImVec2(0, 0), ws, pal.BackdropDim); // bg-black/55
            if (view == View::Main) RenderMainView(ws);
            else                    RenderModalView(ws);
        }
        RenderHudWidget(ws);                             // z-40 (above the overlay)
        RenderCameraPreview(ws);                         // live webcam PiP
        if (imageConfig.flashScreen && screenshotFlashT > 0.0)
        {
            float k = (float)(screenshotFlashT / 0.85);
            if (k > 1.0f) k = 1.0f;
            int a = (int)(k * k * 90.0f);
            if (a > 0)
                ImGui::GetForegroundDrawList()->AddRectFilled(ImVec2(0, 0), ws, IM_COL32(255, 255, 255, a));
        }
        RenderNotification(ws);                          // z-50
        RenderRegionSniper(ws);                          // z-60 (interactive sniper mode)
    }
    ImGui::End();
    ImGui::PopStyleVar();

    if (overlayVisible)
    {
        RenderSelectPopups(ws);   // select dropdown planes (top-level windows)
        if (mediaModal.open)
            RenderMediaModal(ws); // top-level window: above the gallery child window
    }
    else
    {
        selPopup.open = false;
        CloseDropdowns();
        CloseCardSubmenus();
    }
}

void OverlayApp::RenderBackground(ImVec2 ws)
{
    if (simulateGameBackdrop)
    {
        ImDrawList* dl = ImGui::GetWindowDrawList();
        dl->AddRectFilled(ImVec2(0, 0), ws, pal.AppBg);      // solid dark "game" backdrop simulation
    }
}

// ===========================================================================
//  Backend -> UI API (window.OverlayAPI.*)
// ===========================================================================
void OverlayApp::Notify(const char* message, NotifIcon icon)
{
    EnqueueNotification(message, icon);
}

void OverlayApp::SetRecording(bool on, double seconds)
{
    if (on == isRecording) { if (seconds >= 0.0) recordingSeconds = seconds; return; }
    isRecording = on;
    if (on)
    {
        isPaused = false;
        recordingSeconds = seconds;
        EnqueueNotification("Recording has started", NotifIcon::Record);
    }
    else
    {
        isPaused = false;
        recordingSeconds = 0.0;
        EnqueueNotification("Recording has been saved", NotifIcon::Record);
        ScanGalleryDirectory();
    }
}

void OverlayApp::SetPaused(bool paused)
{
    if (!isRecording || isPaused == paused) return;
    isPaused = paused;
    EnqueueNotification(paused ? "Recording paused" : "Recording resumed", NotifIcon::Record);
}

void OverlayApp::SetRecordingTime(double seconds)
{
    recordingSeconds = seconds < 0.0 ? 0.0 : seconds;
}

void OverlayApp::SetInstantReplay(bool on)
{
    if (on == isInstantReplay) return;
    isInstantReplay = on;
    EnqueueNotification(on ? "Instant Replay is now On" : "Instant Replay is now Off", NotifIcon::Replay);
}

void OverlayApp::RequestInstantReplay(bool on)
{
    if (host)
        host->ToggleInstantReplay(on, videoConfig.replayLengthMins);
    else
        SetInstantReplay(on);
}

void OverlayApp::SetMicMode(MicMode mode)
{
    micMode = mode;
    if (mode != MicMode::Off)
        lastActiveMicMode = mode;
    systemSoundOnly = (mode == MicMode::Off);
    if (host) host->SetAudioConfig("micMode", mode == MicMode::Ptt ? "ptt" : mode == MicMode::AlwaysOn ? "always" : "off");
    SaveConfig();
}

void OverlayApp::SetSystemSoundOnly(bool only)
{
    systemSoundOnly = only;
    if (only)
    {
        if (micMode != MicMode::Off)
            lastActiveMicMode = micMode;
        SetMicMode(MicMode::Off);
        EnqueueNotification("Microphone muted (System sound only)", NotifIcon::Record);
    }
    else
    {
        MicMode restore = (lastActiveMicMode == MicMode::Off) ? MicMode::AlwaysOn : lastActiveMicMode;
        SetMicMode(restore);
        EnqueueNotification(restore == MicMode::Ptt ? "Microphone restored (Push-to-talk)" : "Microphone enabled", NotifIcon::Record);
    }
    SaveConfig();
}

void OverlayApp::PostNotifyFromWorker(const char* message, NotifIcon icon)
{
    if (!message) return;
    std::lock_guard<std::mutex> lock(pendingMutex);
    pendingNotifs.push_back({ message, icon });
}

void OverlayApp::PostGalleryScanFromWorker()
{
    std::lock_guard<std::mutex> lock(pendingMutex);
    pendingGalleryScan = true;
}

void OverlayApp::SetAudioSourceList(const std::vector<AudioSourceOption>& sources)
{
    audioSourceList = sources;
    if (audioSourceList.empty())
    {
        AudioSourceOption def{};
        def.type = TrackSourceType::Desktop;
        def.displayName = "System Audio (All Speakers)";
        def.shortLabel = "System Audio";
        audioSourceList.push_back(def);
    }

    audioSourceSelectOpts.clear();
    audioSourceSelectOpts.reserve(audioSourceList.size());
    for (size_t i = 0; i < audioSourceList.size(); ++i)
    {
        SelectOption opt;
        opt.label = audioSourceList[i].displayName.c_str();
        opt.value = (int)i;
        audioSourceSelectOpts.push_back(opt);
    }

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

    // Re-match every track slot to the live list (so mics & running apps keep their selection and PID stays fresh)
    for (auto& slot : audioTracks)
    {
        int match = -1;
        if (slot.type == TrackSourceType::Desktop)
        {
            match = 0;
        }
        else if (slot.id[0] != '\0')
        {
            for (size_t i = 0; i < audioSourceList.size(); ++i)
            {
                if (audioSourceList[i].type == slot.type && audioSourceList[i].id == slot.id)
                {
                    match = (int)i;
                    break;
                }
            }
        }
        if (match < 0 && slot.name[0] != '\0')
        {
            for (size_t i = 0; i < audioSourceList.size(); ++i)
            {
                if (audioSourceList[i].type == slot.type && audioSourceList[i].shortLabel == slot.name)
                {
                    match = (int)i;
                    break;
                }
            }
        }
        if (match >= 0)
        {
            slot.sourceIdx = match;
            slot.pid = audioSourceList[match].pid;
            snprintf(slot.id, sizeof(slot.id), "%s", audioSourceList[match].id.c_str());
            snprintf(slot.name, sizeof(slot.name), "%s", audioSourceList[match].shortLabel.c_str());
        }
        else if (slot.type == TrackSourceType::RunningApp && slot.name[0] != '\0')
        {
            // Keep the saved app slot pointing to a valid fallback index for dropdown rendering,
            // while preserving its exe id/name so it auto-matches if the app launches again!
            slot.pid = 0;
            slot.sourceIdx = -1;
        }
        else
        {
            slot.sourceIdx = 0;
        }
    }
}

void OverlayApp::RefreshAudioSources()
{
    if (host)
        host->RefreshAudioSources();
}

void OverlayApp::SetWindowList(const std::vector<WindowEntry>& windows)
{
    windowList = windows;
    windowNames.clear();
    windowOptions.clear();

    if (windowList.empty())
    {
        windowNames.push_back("(No open game or window found)");
        SelectOption fallbackOpt;
        fallbackOpt.label = windowNames[0].c_str();
        fallbackOpt.value = 0;
        windowOptions.push_back(fallbackOpt);
        windowSelectIdx = 0;
        videoConfig.targetWindowHwnd = 0;
        return;
    }

    int matchIdx = -1;
    for (size_t i = 0; i < windowList.size(); i++)
    {
        windowNames.push_back(windowList[i].title);
        SelectOption opt;
        opt.label = windowNames.back().c_str();
        opt.value = (int)i;
        windowOptions.push_back(opt);

        if (videoConfig.targetWindowHwnd != 0 && windowList[i].hwnd == videoConfig.targetWindowHwnd)
            matchIdx = (int)i;
        else if (matchIdx == -1 && videoConfig.targetWindowName[0] != '\0' &&
                 _stricmp(windowList[i].title.c_str(), videoConfig.targetWindowName) == 0)
            matchIdx = (int)i;
    }
    // Secondary case-insensitive prefix/substring match for windows whose title changed slightly
    if (matchIdx == -1 && videoConfig.targetWindowName[0] != '\0')
    {
        std::string saved = videoConfig.targetWindowName;
        std::transform(saved.begin(), saved.end(), saved.begin(), [](unsigned char c) { return (char)::tolower(c); });
        for (size_t i = 0; i < windowList.size(); i++)
        {
            std::string cur = windowList[i].title;
            std::transform(cur.begin(), cur.end(), cur.begin(), [](unsigned char c) { return (char)::tolower(c); });
            if (cur.find(saved) != std::string::npos || saved.find(cur) != std::string::npos)
            {
                matchIdx = (int)i;
                break;
            }
        }
    }

    if (matchIdx >= 0)
    {
        windowSelectIdx = matchIdx;
        videoConfig.targetWindowHwnd = windowList[windowSelectIdx].hwnd;
        snprintf(videoConfig.targetWindowName, sizeof(videoConfig.targetWindowName), "%s", windowList[windowSelectIdx].title.c_str());
    }
    else
    {
        windowSelectIdx = 0;
        videoConfig.targetWindowHwnd = 0; // Keep saved targetWindowName until the matching game/app launches!
    }
}

void OverlayApp::RefreshWindowList()
{
    if (host)
        host->RefreshWindowList();
}

void OverlayApp::SetMonitorList(const std::vector<MonitorEntry>& monitors)
{
    monitorList = monitors;
    monitorOptions.clear();
    if (monitorList.empty())
    {
        monitorList.push_back({ -1, "Primary Display (Auto)" });
    }
    monitorOptions.reserve(monitorList.size());
    int matchIdx = 0;
    for (size_t i = 0; i < monitorList.size(); ++i)
    {
        SelectOption opt;
        opt.label = monitorList[i].label.c_str();
        opt.value = monitorList[i].index;
        monitorOptions.push_back(opt);
        if (monitorList[i].index == videoConfig.monitorIndex)
            matchIdx = (int)i;
    }
    monitorSelectIdx = matchIdx;
    videoConfig.monitorIndex = monitorList[monitorSelectIdx].index;
}

void OverlayApp::RefreshMonitorList()
{
    if (host)
        host->RefreshMonitorList();
}

void OverlayApp::SetUpdateCheckResult(bool available, const std::string& latestTag, const std::string& statusMsg)
{
    std::lock_guard<std::mutex> lock(pendingMutex);
    pendingUpdateResult = true;
    pendingUpdateAvailable = available;
    pendingUpdateTag = latestTag;
    pendingUpdateMsg = statusMsg;
}

void OverlayApp::SetCamera(bool on, bool notifyHost)
{
    cameraOn = on;
    if (notifyHost && host) host->SetCameraState(on);
    SaveConfig();
}

void OverlayApp::SetCameraPreviewTexture(void* srv, int w, int h)
{
    cameraSrv = srv;
    cameraW = w;
    cameraH = h;
}

void OverlayApp::RenderCameraPreview(ImVec2 ws)
{
    if (!cameraOn || !cameraSrv || cameraW <= 0 || cameraH <= 0) return;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    float pipW = S(224.0f);
    float pipH = pipW * ((float)cameraH / (float)cameraW);
    ImVec2 pmin(ws.x - pipW - S(20.0f), ws.y - pipH - S(20.0f));
    ImVec2 pmax(pmin.x + pipW, pmin.y + pipH);
    dl->AddRectFilled(ImVec2(pmin.x - S(2.0f), pmin.y - S(2.0f)), ImVec2(pmax.x + S(2.0f), pmax.y + S(2.0f)), IM_COL32(0, 0, 0, 210), S(6.0f));
    dl->AddImage((ImTextureID)(intptr_t)cameraSrv, pmin, pmax);
    dl->AddRect(pmin, pmax, pal.Accent, S(2.0f), 0, S(1.5f));
}

void OverlayApp::ApplyTheme(ThemeId t)
{
    theme = t;
    pal = MakePalette(t);
    char hex[8];
    Palette p = MakePalette(t);
    snprintf(hex, sizeof(hex), "#%02x%02x%02x", (p.Accent >> 0) & 0xFF, (p.Accent >> 8) & 0xFF, (p.Accent >> 16) & 0xFF);
    if (host) host->SetTheme(t == ThemeId::Red ? "red" : t == ThemeId::Blue ? "blue" : "green", hex);
    SaveConfig();
}

void OverlayApp::AddGalleryClip(const GalleryItem& clip)
{
    galleryItems.insert(galleryItems.begin(), clip);
}

void OverlayApp::ResetShortcutsToDefaults()
{
    static const char* defs[7] = { "Alt+Z", "`", "Ctrl+Alt+M", "Alt+F1",
                                   "Alt+F9", "Alt+Shift+F10", "Alt+F10" };
    for (int i = 0; i < 7; i++)
        snprintf(shortcuts[i].combo, sizeof(shortcuts[0].combo), "%s", defs[i]);
    activeKeybind = -1;
    if (host) host->ResetShortcuts();
    SaveConfig();
    EnqueueNotification("Shortcuts reset to defaults", NotifIcon::Record);
}

// ===========================================================================
//  Behaviours (1:1 with the JS functions)
// ===========================================================================
void OverlayApp::SwitchView(View v)
{
    CloseDropdowns();
    CloseCardSubmenus();
    selPopup.open = false;
    openSelect = 0;
    if (v == View::Gallery)
    {
        ScanGalleryDirectory();
    }
    else if (v == View::Audio)
    {
        RefreshAudioSources();
    }
    view = v;
}

void OverlayApp::HandleBack()
{
    if (view == View::Settings || view == View::Gallery) SwitchView(View::Main);
    else SwitchView(View::Settings);
}

const HudCorner& HudCornerInfo(int idx)
{
    static const HudCorner map[5] = {
        { "Off",          true,  100, 0   },
        { "Top-Left",     false, 0,   0   },
        { "Top-Right",    false, 100, 0   },
        { "Bottom-Left",  false, 0,   100 },
        { "Bottom-Right", false, 100, 100 },
    };
    return map[(idx < 0 || idx > 4) ? 2 : idx];
}

void OverlayApp::EnqueueNotification(const char* msg, NotifIcon icon)
{
    if (!generalPrefs.notifications) return;   // suppressed by the General toggle
    const double animDur = 0.38;
    const double stagger = 0.10;
    const double stayVisible = 2.40;

    if (notif.phase != NotifPhase::Idle)
    {
        // snap open & update in place
        float r, b;
        ComputeNotifOffsets(&r, &b);
        notif.snapFromRed = r;
        notif.snapFromBlack = b;
        notif.snapped = true;
        notif.snapT = time;
        notif.phase = NotifPhase::Visible;
        notif.exitBlack = time + stayVisible;
        notif.exitRed   = notif.exitBlack + stagger;
        notif.idleAt    = notif.exitRed + animDur;
    }
    else
    {
        notif.snapped = false;
        notif.phase = NotifPhase::Entering;
        notif.t0 = time;
        notif.exitBlack = time + stagger + animDur + stayVisible;
        notif.exitRed   = notif.exitBlack + stagger;
        notif.idleAt    = notif.exitRed + animDur;
    }
    snprintf(notif.text, sizeof(notif.text), "%s", msg);
    notif.icon = icon;
}

void OverlayApp::ComputeNotifOffsets(float* redOut, float* blackOut)
{
    double t = time;
    const float animDur = 0.38f; // Balanced smooth speed for both entering and exiting
    const float stagger = 0.10f;

    if (notif.snapped)
    {
        float k = CssEase2020_8_02_1(Clamp01((float)((t - notif.snapT) / animDur)));
        *redOut   = notif.snapFromRed   * (1.0f - k);
        *blackOut = notif.snapFromBlack * (1.0f - k);
    }
    else
    {
        *redOut   = 1.0f - CssEase2020_8_02_1(Clamp01((float)((t - notif.t0) / animDur)));
        *blackOut = 1.0f - CssEase2020_8_02_1(Clamp01((float)((t - notif.t0 - stagger) / animDur)));
    }
    *redOut   += CssEase2020_8_02_1(Clamp01((float)((t - notif.exitRed)   / animDur)));
    *blackOut += CssEase2020_8_02_1(Clamp01((float)((t - notif.exitBlack) / animDur)));
    if (*redOut   > 1.0f) *redOut   = 1.0f;
    if (*blackOut > 1.0f) *blackOut = 1.0f;
}

void OverlayApp::FormatHHMMSS(int totalSec, char* out, int outSize) const
{
    int h = totalSec / 3600, m = (totalSec % 3600) / 60, s = totalSec % 60;
    snprintf(out, outSize, "%02d:%02d:%02d", h, m, s);
}

void OverlayApp::FormatClipTitle(char* out, int outSize, const char* ext)
{
    // new Date().toISOString() -> "2026-10-30 - 19.42.28.02" (UTC, like the JS)
    time_t now = ::time(nullptr);
    struct tm gt;
#ifdef _WIN32
    gmtime_s(&gt, &now);
#else
    gmtime_r(&now, &gt);
#endif
    snprintf(out, outSize, "Desktop %04d.%02d.%02d - %02d.%02d.%02d.01.%s",
             gt.tm_year + 1900, gt.tm_mon + 1, gt.tm_mday,
             gt.tm_hour, gt.tm_min, gt.tm_sec, ext);
}

uint64_t OverlayApp::NewItemId() const
{
    return (uint64_t)(time * 1000.0) + (uint64_t)galleryItems.size() + 5;
}

void OverlayApp::LocalTimeHMS(int* h, int* m, int* s)
{
    time_t now = ::time(nullptr);
    struct tm lt;
#ifdef _WIN32
    localtime_s(&lt, &now);
#else
    localtime_r(&now, &lt);
#endif
    *h = lt.tm_hour; *m = lt.tm_min; *s = lt.tm_sec;
}

void OverlayApp::StartRegionSniper()
{
    regionSniperActive = true;
    regionDragging = false;
    regionStart = ImVec2(0, 0);
    regionCurrent = ImVec2(0, 0);
    overlayVisible = false; // Temporarily hide main overlay panels so user sees their full desktop/game
}

void OverlayApp::RenderRegionSniper(ImVec2 ws)
{
    if (!regionSniperActive) return;

    ImGuiIO& io = ImGui::GetIO();
    ImDrawList* dl = ImGui::GetForegroundDrawList();

    // ESC cancels sniper mode
    if (ImGui::IsKeyPressed(ImGuiKey_Escape, false))
    {
        regionSniperActive = false;
        regionDragging = false;
        overlayVisible = true;
        return;
    }

    ImVec2 mousePos = io.MousePos;

    if (!regionDragging)
    {
        // Darken screen slightly (110 alpha)
        dl->AddRectFilled(ImVec2(0, 0), ws, IM_COL32(0, 0, 0, 110));

        // Fullscreen crosshair guides following cursor
        dl->AddLine(ImVec2(0, mousePos.y), ImVec2(ws.x, mousePos.y), IM_COL32(255, 255, 255, 70), 1.0f);
        dl->AddLine(ImVec2(mousePos.x, 0), ImVec2(mousePos.x, ws.y), IM_COL32(255, 255, 255, 70), 1.0f);

        // Floating tooltip near cursor
        const char* tip = "Drag to crop region • ESC to cancel";
        float tw = TextSize(tip, 13.0f, 600).x;
        ImVec2 tipPos(mousePos.x + 16.0f, mousePos.y + 16.0f);
        if (tipPos.x + tw + 16.0f > ws.x) tipPos.x = mousePos.x - tw - 16.0f;
        if (tipPos.y + 28.0f > ws.y) tipPos.y = mousePos.y - 28.0f;

        dl->AddRectFilled(tipPos, ImVec2(tipPos.x + tw + 16.0f, tipPos.y + 26.0f), IM_COL32(18, 20, 24, 235), 4.0f);
        dl->AddRect(tipPos, ImVec2(tipPos.x + tw + 16.0f, tipPos.y + 26.0f), pal.Accent, 4.0f, 0, 1.0f);
        DrawText(dl, ImVec2(tipPos.x + 8.0f, tipPos.y + 5.0f), tip, 13.0f, pal.TextWhite, 600);

        if (io.MouseDown[0])
        {
            regionStart = mousePos;
            regionCurrent = mousePos;
            regionDragging = true;
        }
    }
    else
    {
        regionCurrent = mousePos;

        ImVec2 rmin(std::min(regionStart.x, regionCurrent.x), std::min(regionStart.y, regionCurrent.y));
        ImVec2 rmax(std::max(regionStart.x, regionCurrent.x), std::max(regionStart.y, regionCurrent.y));

        // Darken the 4 outside quadrants
        dl->AddRectFilled(ImVec2(0, 0), ImVec2(ws.x, rmin.y), IM_COL32(0, 0, 0, 140)); // Top
        dl->AddRectFilled(ImVec2(0, rmax.y), ImVec2(ws.x, ws.y), IM_COL32(0, 0, 0, 140)); // Bottom
        dl->AddRectFilled(ImVec2(0, rmin.y), ImVec2(rmin.x, rmax.y), IM_COL32(0, 0, 0, 140)); // Left
        dl->AddRectFilled(ImVec2(rmax.x, rmin.y), ImVec2(ws.x, rmax.y), IM_COL32(0, 0, 0, 140)); // Right

        // Glowing border around selected crop region
        dl->AddRect(rmin, rmax, pal.Accent, 0.0f, 0, 2.0f);

        // Corner tick handles
        float tick = 8.0f;
        dl->AddLine(rmin, ImVec2(rmin.x + tick, rmin.y), pal.TextWhite, 2.5f);
        dl->AddLine(rmin, ImVec2(rmin.x, rmin.y + tick), pal.TextWhite, 2.5f);
        dl->AddLine(ImVec2(rmax.x, rmin.y), ImVec2(rmax.x - tick, rmin.y), pal.TextWhite, 2.5f);
        dl->AddLine(ImVec2(rmax.x, rmin.y), ImVec2(rmax.x, rmin.y + tick), pal.TextWhite, 2.5f);
        dl->AddLine(ImVec2(rmin.x, rmax.y), ImVec2(rmin.x + tick, rmax.y), pal.TextWhite, 2.5f);
        dl->AddLine(ImVec2(rmin.x, rmax.y), ImVec2(rmin.x, rmax.y - tick), pal.TextWhite, 2.5f);
        dl->AddLine(rmax, ImVec2(rmax.x - tick, rmax.y), pal.TextWhite, 2.5f);
        dl->AddLine(rmax, ImVec2(rmax.x, rmax.y - tick), pal.TextWhite, 2.5f);

        // Dimensions badge (e.g. "1280 x 720 px")
        char dimStr[32];
        int rw = (int)(rmax.x - rmin.x);
        int rh = (int)(rmax.y - rmin.y);
        snprintf(dimStr, sizeof(dimStr), "%d x %d px", rw, rh);
        float dw = TextSize(dimStr, 12.0f, 600).x;
        ImVec2 dPos(rmin.x + (rw - dw) * 0.5f - 8.0f, rmax.y + 6.0f);
        if (dPos.y + 22.0f > ws.y) dPos.y = rmin.y - 26.0f;
        dl->AddRectFilled(dPos, ImVec2(dPos.x + dw + 16.0f, dPos.y + 22.0f), IM_COL32(18, 20, 24, 230), 4.0f);
        DrawText(dl, ImVec2(dPos.x + 8.0f, dPos.y + 3.0f), dimStr, 12.0f, pal.Accent, 700);

        // Mouse released -> Execute crop capture!
        if (io.MouseReleased[0])
        {
            regionSniperActive = false;
            regionDragging = false;
            if (rw > 10 && rh > 10)
            {
                if (imageConfig.flashScreen) screenshotFlashT = 0.85;
                if (host)
                {
                    host->CaptureRegionScreenshot((int)rmin.x, (int)rmin.y, rw, rh);
                }
                else
                {
                    if (imageConfig.showNotification)
                        EnqueueNotification(imageConfig.copyToClipboard ? "Sniper Region saved & copied to clipboard" : "Sniper Region saved to Gallery", NotifIcon::Screenshot);
                    ScanGalleryDirectory();
                }
            }
        }
    }
}

void OverlayApp::TriggerScreenshot()
{
    if (imageConfig.captureMode == 1)
    {
        StartRegionSniper();
        return;
    }
    if (imageConfig.flashScreen) screenshotFlashT = 0.85;
    if (host)
    {
        host->CaptureScreenshot();
    }
    else
    {
        if (imageConfig.showNotification)
            EnqueueNotification(imageConfig.copyToClipboard ? "Screenshot saved & copied to clipboard" : "Screenshot saved to Gallery", NotifIcon::Screenshot);
        ScanGalleryDirectory();
    }
}

static bool IsComboPressed(const char* combo)
{
    if (!combo || !combo[0]) return false;
    ImGuiIO& io = ImGui::GetIO();
    bool needCtrl  = (strstr(combo, "Ctrl") != nullptr);
    bool needAlt   = (strstr(combo, "Alt") != nullptr);
    bool needShift = (strstr(combo, "Shift") != nullptr);

    if (io.KeyCtrl != needCtrl) return false;
    if (io.KeyAlt != needAlt) return false;
    if (io.KeyShift != needShift) return false;

    const char* pKey = combo;
    const char* lastPlus = strrchr(combo, '+');
    if (lastPlus) pKey = lastPlus + 1;

    ImGuiKey k = ImGuiKey_None;
    if (pKey[0] == 'F' && pKey[1] >= '1' && pKey[1] <= '9')
    {
        int fNum = atoi(pKey + 1);
        if (fNum >= 1 && fNum <= 12) k = (ImGuiKey)(ImGuiKey_F1 + (fNum - 1));
    }
    else if (strlen(pKey) == 1)
    {
        char c = (char)toupper((unsigned char)pKey[0]);
        if (c >= 'A' && c <= 'Z') k = (ImGuiKey)(ImGuiKey_A + (c - 'A'));
        else if (c >= '0' && c <= '9') k = (ImGuiKey)(ImGuiKey_0 + (c - '0'));
        else if (c == '`' || c == '~') k = ImGuiKey_GraveAccent;
    }

    if (k != ImGuiKey_None && ImGui::IsKeyPressed(k, false))
        return true;
    return false;
}

void OverlayApp::HandleHotkeys()
{
    ImGuiIO& io = ImGui::GetIO();
    auto pressed = [](ImGuiKey k) { return ImGui::IsKeyPressed(k, false); };

    // ---- active keybind capture: waits for a non-modifier key or side/middle mouse button ----
    if (activeKeybind >= 0)
    {
        auto bindCombo = [&](const char* keyNameStr) {
            char combo[64] = "";
            snprintf(combo, sizeof(combo), "%s%s%s%s",
                     io.KeyCtrl ? "Ctrl+" : "",
                     io.KeyAlt ? "Alt+" : "",
                     io.KeyShift ? "Shift+" : "",
                     keyNameStr ? keyNameStr : "");

            // Reject duplicate shortcut assignments across actions
            for (int i = 0; i < 7; ++i)
            {
                if (i == activeKeybind) continue;
                if (_stricmp(shortcuts[i].combo, combo) == 0)
                {
                    char msg[128];
                    snprintf(msg, sizeof(msg), "'%s' is already used by another shortcut", combo);
                    EnqueueNotification(msg, NotifIcon::Record);
                    snprintf(shortcuts[activeKeybind].combo, sizeof(shortcuts[0].combo), "%s", keybindPrevious);
                    activeKeybind = -1;
                    return;
                }
            }

            snprintf(shortcuts[activeKeybind].combo, sizeof(shortcuts[0].combo), "%s", combo);
            if (host) host->SetShortcut(shortcuts[activeKeybind].bindId, combo);
            SaveConfig();
            activeKeybind = -1;
        };

        // Support Mouse3 (Middle), Mouse4 (X1), Mouse5 (X2) for PTT / quick binds
        if (ImGui::IsMouseClicked(ImGuiMouseButton_Middle)) { bindCombo("Mouse3"); return; }
        if (ImGui::IsMouseClicked(3))                       { bindCombo("Mouse4"); return; }
        if (ImGui::IsMouseClicked(4))                       { bindCombo("Mouse5"); return; }

        for (int k = ImGuiKey_NamedKey_BEGIN; k < ImGuiKey_NamedKey_END; k++)
        {
            ImGuiKey kk = (ImGuiKey)k;
            if (kk == ImGuiKey_LeftCtrl || kk == ImGuiKey_RightCtrl ||
                kk == ImGuiKey_LeftShift || kk == ImGuiKey_RightShift ||
                kk == ImGuiKey_LeftAlt || kk == ImGuiKey_RightAlt ||
                kk == ImGuiKey_LeftSuper || kk == ImGuiKey_RightSuper ||
                kk == ImGuiKey_ReservedForModCtrl || kk == ImGuiKey_ReservedForModShift ||
                kk == ImGuiKey_ReservedForModAlt || kk == ImGuiKey_ReservedForModSuper ||
                (kk >= ImGuiKey_MouseLeft && kk <= ImGuiKey_MouseWheelY))
                continue;
            if (!ImGui::IsKeyPressed(kk, false)) continue;

            if (kk == ImGuiKey_Escape)
            {
                snprintf(shortcuts[activeKeybind].combo, sizeof(shortcuts[0].combo), "%s", keybindPrevious);
                activeKeybind = -1;
            }
            else
            {
                char kn[32] = "";
                KeyName(kk, kn, sizeof(kn));
                if (strstr(kn, "Mod") != nullptr || strstr(kn, "Alt") != nullptr ||
                    strstr(kn, "Ctrl") != nullptr || strstr(kn, "Shift") != nullptr ||
                    strstr(kn, "Super") != nullptr || strcmp(kn, "None") == 0 ||
                    strcmp(kn, "Unknown") == 0)
                    continue;

                bindCombo(kn);
            }
            break;
        }
        return; // while rebinding, everything else is preventDefault()-ed
    }

    // IMPORTANT: Escape must ONLY close the overlay (or go back / close modal).
    // When the overlay is already hidden, Escape must NEVER reopen it!
    if (pressed(ImGuiKey_Escape))
    {
        if (mediaModal.open)
        {
            GalleryMediaManager::GetVideoPlayer().Close();
            mediaModal.open = false;
            mediaModal.isPlaying = false;
        }
        else if (overlayVisible)
        {
            if (view != View::Main) HandleBack();
            else
            {
                overlayVisible = false;
                selPopup.open = false;
                CloseDropdowns();
                CloseCardSubmenus();
                restoreWindowedReq = true;
            }
        }
        return;
    }
    // When hosted on Win32, global WM_HOTKEY already handles Alt+Z and Alt+F1 (prevents double-toggle/double-capture).
    if (!host)
    {
        if (IsComboPressed(shortcuts[0].combo))
        {
            overlayVisible = !overlayVisible;
            if (!overlayVisible)
            {
                selPopup.open = false;
                CloseDropdowns();
                CloseCardSubmenus();
            }
        }
        else if (IsComboPressed(shortcuts[3].combo))
        {
            TriggerScreenshot();
        }
    }
}

void OverlayApp::WarningRow(ImDrawList* dl, ImVec2 pos, float iconSize, const char* text, float textPx, float maxW)
{
    icons::WarningTriangle(dl, pos, iconSize, pal.WarnAmber, IM_COL32(0, 0, 0, 0));
    DrawTextEllipsis(dl, ImVec2(pos.x + iconSize + S(12.0f), pos.y + (iconSize - FontSize(textPx)) * 0.5f),
                     maxW - iconSize - S(12.0f), text, textPx, pal.Text92);
}

void OverlayApp::WordWrap(ImDrawList* dl, ImVec2 pos, float maxW, const char* text, float px, ImU32 col, int maxLines)
{
    ImFont* f = Font(px);
    float sizePx = FontPx(px);
    float lineH = px * 1.375f;              // leading-snug
    const char* word = text;
    float ly = pos.y;
    int line = 0;
    while (*word && line < maxLines)
    {
        const char* lineEnd = word;
        const char* probe = word;
        while (*probe)
        {
            while (*probe == ' ') probe++;
            const char* wend = probe;
            while (*wend && *wend != ' ') wend++;
            float w = f ? f->CalcTextSizeA(sizePx, FLT_MAX, -1.0f, word, wend).x : 0.0f;
            if (w > maxW && lineEnd != word) break;
            lineEnd = wend;
            probe = wend;
        }
        if (lineEnd == word) lineEnd = word + strlen(word);
        dl->AddText(f, sizePx, ImVec2(pos.x, ly + (S(lineH) - S(px * 1.21f)) * 0.5f), col, word, lineEnd);
        word = lineEnd;
        while (*word == ' ') word++;
        ly += S(lineH);
        line++;
    }
}

} // namespace ov
