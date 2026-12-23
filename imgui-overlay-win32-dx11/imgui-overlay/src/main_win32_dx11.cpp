// ============================================================================
//  main_win32_dx11.cpp — Win32 + DirectX 11 host for the overlay app
//  * launches borderless-fullscreen on the primary monitor
//  * Alt+Enter toggles fullscreen <-> 1600x900 window
//  * Esc on the main view hides the overlay and restores windowed mode
//    (Alt+Z toggles the overlay, exactly like the original HTML)
//  * Per-monitor DPI aware; fonts are re-rasterised when the DPI changes
//  Based on the official Dear ImGui example_win32_directx11.
// ============================================================================
#include <imgui.h>
#include <imgui_impl_win32.h>
#include <imgui_impl_dx11.h>
#include <d3d11.h>
#include <tchar.h>
#include <windows.h>
#include <shellapi.h>
#include <shobjidl.h>
#include <dwmapi.h>
#include <string>
#include <deque>
#include <cmath>
#include <cstdlib>
#include <chrono>
#include <filesystem>
#include <iostream>
#include <thread>
#include <atomic>

#include "overlay/OverlayApp.h"
#include "overlay/GalleryMediaManager.h"
#include <ovui/Fonts.h>
#include "recorder.h"
#include "capture/dxgi_capture.h"
#include "capture/webcam_capture.h"
#include "ipc/ipc_server.h"
#include "platform/PlatformCommon.h"

#pragma comment(lib, "d3dcompiler")
#pragma comment(lib, "d3d11")
#pragma comment(lib, "dxgi")
#pragma comment(lib, "shell32")
#pragma comment(lib, "dwmapi")

extern "C" {
    // Explicitly instruct NVIDIA Optimus and AMD PowerXpress to run on Integrated GPU (AMD Vega 7)
    // where the 144Hz laptop internal display is attached, enabling zero-copy DXGI Desktop Duplication
    // and leaving NVIDIA RTX 3050 completely unburdened and at 0% load for 3D games!
    __declspec(dllexport) DWORD NvOptimusEnablement = 0x00000000;
    __declspec(dllexport) int AmdPowerXpressRequestHighPerformance = 0;
}


class WindowsOverlayHost;
static WindowsOverlayHost* g_pHost = nullptr;
static ov::OverlayApp*     g_pApp = nullptr;
static HWND                g_hWnd = nullptr;
static std::atomic<bool>   g_pickingFolder{ false };

static void SetOverlayInteractivity(HWND hWnd, bool interactive)
{
    LONG_PTR exStyle = GetWindowLongPtrW(hWnd, GWL_EXSTYLE);
    if (interactive)
    {
        exStyle &= ~WS_EX_TRANSPARENT;
        SetWindowLongPtrW(hWnd, GWL_EXSTYLE, exStyle);
        SetWindowPos(hWnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_SHOWWINDOW);
        SetForegroundWindow(hWnd);
        SetActiveWindow(hWnd);
        SetFocus(hWnd);
    }
    else
    {
        exStyle |= WS_EX_TRANSPARENT;
        SetWindowLongPtrW(hWnd, GWL_EXSTYLE, exStyle);
        SetWindowPos(hWnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
    }
}

static std::wstring Utf8ToWide(const char* utf8)
{
    if (!utf8 || utf8[0] == '\0') return std::wstring();
    int wlen = MultiByteToWideChar(CP_UTF8, 0, utf8, -1, nullptr, 0);
    if (wlen <= 1) return std::wstring();
    std::wstring out(wlen - 1, 0);
    MultiByteToWideChar(CP_UTF8, 0, utf8, -1, &out[0], wlen);
    return out;
}

static void ResolutionForIdx(int idx, int& outW, int& outH)
{
    switch (idx)
    {
    case 1: outW = 3840; outH = 2160; break;
    case 2: outW = 2560; outH = 1440; break;
    case 3: outW = 1920; outH = 1080; break;
    case 4: outW = 1280; outH = 720;  break;
    case 0:
    default: outW = 0; outH = 0; break; // Native
    }
}

static std::string WideToUtf8(const std::wstring& w)
{
    if (w.empty()) return std::string();
    int len = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    if (len <= 0) return std::string();
    std::string out(len, 0);
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), &out[0], len, nullptr, nullptr);
    return out;
}

static void PopulateAudioTrackSettings(const ov::OverlayApp* app, gsr::RecorderSettings& s)
{
    s.audioTracks.clear();
    if (!app) return;

    auto liveApps = gsr::WasapiCapture::EnumerateAudioApps();
    for (const auto& slot : app->audioTracks)
    {
        if ((int)s.audioTracks.size() >= gsr::MAX_AUDIO_TRACKS) break;

        gsr::AudioTrackConfig tc{};
        tc.volume = (float)slot.volume / 100.0f;
        tc.muted = slot.muted;

        if (slot.type == ov::TrackSourceType::Desktop)
        {
            tc.kind = gsr::AudioSourceKind::Desktop;
            tc.label = L"System Audio";
        }
        else if (slot.type == ov::TrackSourceType::Microphone)
        {
            tc.kind = gsr::AudioSourceKind::Microphone;
            tc.deviceId = Utf8ToWide(slot.id);
            tc.label = slot.name[0] ? Utf8ToWide(slot.name) : L"Microphone";
        }
        else if (slot.type == ov::TrackSourceType::RunningApp)
        {
            tc.kind = gsr::AudioSourceKind::ProcessLoopback;
            tc.processName = Utf8ToWide(slot.id);
            tc.label = slot.name[0] ? Utf8ToWide(slot.name) : tc.processName;
            tc.processId = slot.pid;
            // Re-match live PID by exe name so restarted apps still record cleanly
            for (const auto& a : liveApps)
            {
                if (_wcsicmp(a.exeName.c_str(), tc.processName.c_str()) == 0 ||
                    _wcsicmp(a.displayName.c_str(), tc.label.c_str()) == 0)
                {
                    tc.processId = a.pid;
                    tc.processName = a.exeName;
                    break;
                }
            }
        }
        s.audioTracks.push_back(std::move(tc));
    }

    if (s.audioTracks.empty())
    {
        gsr::AudioTrackConfig def{};
        def.kind = gsr::AudioSourceKind::Desktop;
        def.label = L"System Audio";
        s.audioTracks.push_back(std::move(def));
    }
    s.captureAudio = true;
    s.captureMic = false;
}

static std::string SanitizeFolderName(const std::string& raw)
{
    std::string out;
    out.reserve(raw.size());
    for (unsigned char c : raw)
    {
        if (c < 32 || c == '<' || c == '>' || c == ':' || c == '"' ||
            c == '/' || c == '\\' || c == '|' || c == '?' || c == '*')
            out.push_back(' ');
        else
            out.push_back((char)c);
    }
    while (!out.empty() && (out.back() == ' ' || out.back() == '.')) out.pop_back();
    size_t start = 0;
    while (start < out.size() && out[start] == ' ') start++;
    out = out.substr(start);
    if (out.size() > 48) out.resize(48);
    while (!out.empty() && (out.back() == ' ' || out.back() == '.')) out.pop_back();
    if (out == "." || out == "..") return "Desktop";
    return out;
}

static std::string ResolveCaptureOutputDir(const ov::OverlayApp* app)
{
    wchar_t userProfile[MAX_PATH] = L"";
    GetEnvironmentVariableW(L"USERPROFILE", userProfile, MAX_PATH);
    std::filesystem::path baseDir = (app && app->videoPath[0] != '\0')
        ? std::filesystem::u8path(app->videoPath)
        : (std::filesystem::path(userProfile) / L"Videos" / L"AmberPlay");

    if (app && app->generalPrefs.gameSubfolders)
    {
        std::string sub;
        if (app->videoConfig.captureSource == ov::CaptureSourceType::Window && app->videoConfig.targetWindowName[0] != '\0')
        {
            sub = SanitizeFolderName(app->videoConfig.targetWindowName);
        }
        else
        {
            HWND fg = GetForegroundWindow();
            if (fg && fg != g_hWnd)
            {
                DWORD pid = 0;
                GetWindowThreadProcessId(fg, &pid);
                if (pid != 0)
                {
                    HANDLE hProc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
                    if (hProc)
                    {
                        wchar_t exeBuf[MAX_PATH] = L"";
                        DWORD len = MAX_PATH;
                        if (QueryFullProcessImageNameW(hProc, 0, exeBuf, &len))
                        {
                            std::filesystem::path ep(exeBuf);
                            std::string stem = ep.stem().string();
                            if (_stricmp(stem.c_str(), "explorer") != 0 &&
                                _stricmp(stem.c_str(), "ApplicationFrameHost") != 0)
                                sub = SanitizeFolderName(stem);
                        }
                        CloseHandle(hProc);
                    }
                }
            }
            if (sub.empty()) sub = "Desktop";
        }
        if (!sub.empty())
            baseDir /= std::filesystem::u8path(sub);
    }

    std::error_code ec;
    std::filesystem::create_directories(baseDir, ec);
    auto u8 = baseDir.u8string();
    return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
}

static gsr::RecorderSettings BuildRecorderSettings(const ov::OverlayApp* app)
{
    gsr::RecorderSettings s{};
    if (!app)
    {
        s.fps = 60;
        s.bitrateMbps = 50;
        s.codec = gsr::VideoCodec::HEVC;
        s.captureAudio = true;
        s.captureCursor = true;
        return s;
    }

    ResolutionForIdx(app->videoConfig.resolutionIdx, s.width, s.height);
    s.fps = app->videoConfig.fps > 0 ? app->videoConfig.fps : 60;
    s.bitrateMbps = app->videoConfig.bitrateMbps > 0 ? app->videoConfig.bitrateMbps : 50;
    if (strcmp(app->videoConfig.codec, "H.264") == 0) s.codec = gsr::VideoCodec::H264;
    else if (strcmp(app->videoConfig.codec, "AV1") == 0) s.codec = gsr::VideoCodec::AV1;
    else if (strcmp(app->videoConfig.codec, "VP9") == 0) s.codec = gsr::VideoCodec::VP9;
    else s.codec = gsr::VideoCodec::HEVC;

    if (app->videoConfig.rateControl == ov::RateControlMode::CBR)
        s.rateControl = gsr::RateControl::CBR;
    else if (app->videoConfig.rateControl == ov::RateControlMode::CQP)
        s.rateControl = gsr::RateControl::CQP;
    else
        s.rateControl = gsr::RateControl::VBR;
    s.qp = (app->videoConfig.cqpQp > 0) ? app->videoConfig.cqpQp : 23;

    if (app->videoConfig.captureSource == ov::CaptureSourceType::DisplayWgc)
    {
        s.source = gsr::CaptureSource::DisplayWgc;
    }
    else if (app->videoConfig.captureSource == ov::CaptureSourceType::Window && app->videoConfig.targetWindowHwnd != 0)
    {
        HWND targetHwnd = (HWND)app->videoConfig.targetWindowHwnd;
        if (IsWindow(targetHwnd))
        {
            s.source = gsr::CaptureSource::Window;
            s.targetWindow = targetHwnd;
        }
        else
        {
            s.source = gsr::CaptureSource::DisplayWgc;
        }
    }
    else
    {
        s.source = gsr::CaptureSource::Display;
    }

    switch (app->videoConfig.containerType)
    {
    case ov::ContainerType::MKV:    s.container = gsr::ContainerFormat::MKV; break;
    case ov::ContainerType::MOV:    s.container = gsr::ContainerFormat::MOV; break;
    case ov::ContainerType::WebM:   s.container = gsr::ContainerFormat::WebM; break;
    case ov::ContainerType::MPEGTS: s.container = gsr::ContainerFormat::MPEGTS; break;
    case ov::ContainerType::MP4:
    default:                        s.container = gsr::ContainerFormat::MP4; break;
    }
    s.colorRange = (app->videoConfig.colorRange == ov::ColorRangeMode::Full) ? gsr::ColorRange::Full : gsr::ColorRange::Limited;
    s.backend = (gsr::EncoderBackend)std::clamp(app->videoConfig.encoderBackend, 0, 3);
    s.captureCursor = app->generalPrefs.captureCursor;

    switch (app->audioCodec)
    {
    case ov::AudioCodecType::Opus: s.audioCodec = gsr::AudioCodec::Opus; break;
    case ov::AudioCodecType::FLAC: s.audioCodec = gsr::AudioCodec::FLAC; break;
    case ov::AudioCodecType::MP3:  s.audioCodec = gsr::AudioCodec::MP3; break;
    case ov::AudioCodecType::PCM:  s.audioCodec = gsr::AudioCodec::PCM; break;
    case ov::AudioCodecType::AAC:
    default:                       s.audioCodec = gsr::AudioCodec::AAC; break;
    }

    // Ensure valid muxer codec pairing (e.g. WebM requires VP9/AV1 + Opus)
    if (s.container == gsr::ContainerFormat::WebM)
    {
        if (s.codec != gsr::VideoCodec::VP9 && s.codec != gsr::VideoCodec::AV1)
            s.codec = gsr::VideoCodec::VP9;
        if (s.audioCodec != gsr::AudioCodec::Opus)
            s.audioCodec = gsr::AudioCodec::Opus;
    }

    // Auto-segment thresholds
    s.segmentMode = (int)app->videoConfig.autoSegment;
    if (app->videoConfig.autoSegment == ov::SegmentMode::Time && app->videoConfig.segTimeValue > 0)
    {
        int64_t mult = (app->videoConfig.segTimeUnit == 0) ? 3600 : (app->videoConfig.segTimeUnit == 1 ? 60 : 1);
        s.segmentMaxSeconds = (int64_t)app->videoConfig.segTimeValue * mult;
    }
    else if (app->videoConfig.autoSegment == ov::SegmentMode::Size && app->videoConfig.segSizeValue > 0)
    {
        int64_t mult = (app->videoConfig.segSizeUnit == 1) ? (1024LL * 1024LL * 1024LL) : (1024LL * 1024LL);
        s.segmentMaxBytes = (int64_t)app->videoConfig.segSizeValue * mult;
    }

    s.monitorIndex = app->videoConfig.monitorIndex;
    s.outputDirectory = ResolveCaptureOutputDir(app);
    s.tempDirectory = (app->tempPath[0] != '\0') ? app->tempPath : "";
    PopulateAudioTrackSettings(app, s);
    return s;
}

static std::mutex          g_settingsMutex;
static gsr::RecorderSettings g_settingsSnapshot;
static std::atomic<bool>   g_settingsDirty{ true };
static ID3D11Texture2D*    g_camTex = nullptr;
static ID3D11ShaderResourceView* g_camSrv = nullptr;

class WindowsOverlayHost : public ov::IOverlayHost
{
public:
    ov::OverlayApp* app = nullptr;
    gsr::Recorder recorder;
    gsr::WebcamCapture webcam;
    gsr::IpcServer ipc;

    void InitBackend()
    {
        ipc.BindRecorder(&recorder);
        ipc.SetSettingsProvider([]() {
            std::lock_guard<std::mutex> lock(g_settingsMutex);
            return g_settingsSnapshot;
        });
        ipc.Start(L"\\\\.\\pipe\\gsr_ipc");
    }

    void ShutdownBackend()
    {
        webcam.Stop();
        ipc.Stop();
        recorder.Destroy();
    }

    void RefreshAudioSources() override
    {
        if (!app) return;
        std::vector<ov::AudioSourceOption> sources;

        // 1. Full System / Desktop Audio
        {
            ov::AudioSourceOption opt{};
            opt.type = ov::TrackSourceType::Desktop;
            opt.displayName = "System Audio (All Speakers)";
            opt.shortLabel = "System Audio";
            sources.push_back(std::move(opt));
        }

        // 2. Real connected Microphones (WASAPI capture endpoints)
        auto mics = gsr::WasapiCapture::EnumerateCaptureDevices();
        for (const auto& dev : mics)
        {
            std::string name = WideToUtf8(dev.name);
            std::string id = WideToUtf8(dev.id);
            if (name.empty()) continue;

            ov::AudioSourceOption opt{};
            opt.type = ov::TrackSourceType::Microphone;
            opt.id = id;
            opt.shortLabel = name;
            opt.displayName = "Mic: " + name + (dev.isDefault ? " (Default)" : "");
            sources.push_back(std::move(opt));
        }

        // 3. Actual running Windows apps with audio sessions (Process Loopback)
        auto apps = gsr::WasapiCapture::EnumerateAudioApps();
        for (const auto& a : apps)
        {
            std::string disp = WideToUtf8(a.displayName);
            std::string exe = WideToUtf8(a.exeName);
            if (disp.empty() && exe.empty()) continue;

            ov::AudioSourceOption opt{};
            opt.type = ov::TrackSourceType::RunningApp;
            opt.id = exe;
            opt.pid = a.pid;
            opt.shortLabel = disp.empty() ? exe : disp;
            opt.displayName = "App: " + opt.shortLabel + (a.isActive ? " (Playing)" : "");
            sources.push_back(std::move(opt));
        }

        app->SetAudioSourceList(sources);
        g_settingsDirty.store(true);
    }

    void RefreshMonitorList() override
    {
        if (!app) return;
        auto displays = gsr::DxgiCapture::EnumerateDisplays();
        std::vector<ov::MonitorEntry> entries;
        for (size_t i = 0; i < displays.size(); ++i)
        {
            const auto& d = displays[i];
            int hz = d.refreshRateDenominator ? (d.refreshRateNumerator / d.refreshRateDenominator) : 60;
            char buf[128];
            snprintf(buf, sizeof(buf), "Display %zu (%dx%d @ %dHz)%s",
                     i + 1, d.width, d.height, hz, d.isPrimary ? " [Primary]" : "");
            entries.push_back({ (int)i, buf });
        }
        app->SetMonitorList(entries);
        g_settingsDirty.store(true);
    }

    void CheckForUpdates() override
    {
        CheckForAmberPlayUpdatesAsync(g_hWnd, app, AMBERPLAY_VERSION);
    }

    void OpenReleasesPage() override
    {
        OpenAmberPlayReleasesPage();
    }

    void RefreshWindowList() override
    {
        if (!app) return;
        auto rawWindows = gsr::WgcCapture::EnumerateWindows();
        std::vector<ov::WindowEntry> entries;
        for (const auto& w : rawWindows)
        {
            if (w.title.empty()) continue;
            if (w.title == L"AmberPlay" || w.title == L"Program Manager" ||
                w.title == L"Settings" || w.title == L"Windows Input Experience") continue;

            int len = WideCharToMultiByte(CP_UTF8, 0, w.title.c_str(), -1, nullptr, 0, nullptr, nullptr);
            if (len > 1)
            {
                std::string s(len - 1, 0);
                WideCharToMultiByte(CP_UTF8, 0, w.title.c_str(), -1, &s[0], len, nullptr, nullptr);
                if (s.length() > 45) {
                    s = s.substr(0, 42) + "...";
                }
                entries.push_back({ (uint64_t)w.hwnd, s });
            }
        }
        app->SetWindowList(entries);
    }

    void ToggleRecording(bool active) override
    {
        if (!app) return;

        if (active)
        {
            printf("[AmberPlay] Starting Live Hardware Recording...\n");
            gsr::RecorderSettings s = BuildRecorderSettings(app);

            if ((s.source == gsr::CaptureSource::Display || s.source == gsr::CaptureSource::DisplayWgc) &&
                !app->generalPrefs.desktopCapture)
            {
                app->SetRecording(false, 0.0);
                app->Notify("Desktop capture is disabled in General settings", ov::NotifIcon::Record);
                return;
            }

            bool ok = recorder.Start(s);
            if (ok)
            {
                bool isMuted = app->systemSoundOnly || (app->micMode == ov::MicMode::Off) || (app->micMode == ov::MicMode::Ptt && !app->pttActive);
                recorder.SetMicMuted(isMuted);
                app->SetRecording(true, 0.0);
            }
            else
            {
                app->SetRecording(false, 0.0);
                app->Notify("Failed to start recording!", ov::NotifIcon::Record);
            }
        }
        else
        {
            printf("[AmberPlay] Stopping Recording & Finalizing Video...\n");
            recorder.Stop();
            app->SetRecording(false, 0.0);
        }
    }

    void TogglePauseRecording(bool paused) override
    {
        if (!app || !recorder.IsRecording()) return;
        bool ok = paused ? recorder.Pause() : recorder.Resume();
        if (ok)
        {
            app->SetPaused(paused);
        }
    }

    void ToggleInstantReplay(bool active, int lengthMinutes) override
    {
        if (!app) return;

        if (active)
        {
            printf("[AmberPlay] Starting Instant Replay Buffer (%d min)...\n", lengthMinutes);
            gsr::RecorderSettings s = BuildRecorderSettings(app);

            if ((s.source == gsr::CaptureSource::Display || s.source == gsr::CaptureSource::DisplayWgc) &&
                !app->generalPrefs.desktopCapture)
            {
                app->SetInstantReplay(false);
                app->Notify("Desktop capture is disabled in General settings", ov::NotifIcon::Replay);
                return;
            }

            int bufferSecs = (lengthMinutes > 0 ? lengthMinutes : 5) * 60;
            bool ok = recorder.StartReplayBuffer(s, bufferSecs);
            if (ok)
            {
                bool isMuted = app->systemSoundOnly || (app->micMode == ov::MicMode::Off) || (app->micMode == ov::MicMode::Ptt && !app->pttActive);
                recorder.SetMicMuted(isMuted);
                app->SetInstantReplay(true);
            }
            else
            {
                app->SetInstantReplay(false);
                app->Notify("Failed to start Instant Replay!", ov::NotifIcon::Replay);
            }
        }
        else
        {
            printf("[AmberPlay] Stopping Instant Replay Buffer...\n");
            recorder.StopReplayBuffer();
            app->SetInstantReplay(false);
        }
    }

    void SaveInstantReplay(int durationMinutes) override
    {
        if (!app) return;
        printf("[AmberPlay] Saving Instant Replay Clip (%d min)...\n", durationMinutes);

        int saveSecs = (durationMinutes > 0 ? durationMinutes : 5) * 60;
        recorder.SaveInstantReplay(saveSecs, "", [this, durationMinutes](const gsr::SavedReplayInfo& info) {
            if (app)
            {
                char msg[128];
                if (info.success)
                    snprintf(msg, sizeof(msg), "Saved last %d.0 min Instant Replay", durationMinutes);
                else
                    snprintf(msg, sizeof(msg), "Failed to save Instant Replay");
                app->PostNotifyFromWorker(msg, ov::NotifIcon::Replay);
                if (info.success)
                    app->PostGalleryScanFromWorker();
                if (g_hWnd)
                    PostMessageW(g_hWnd, WM_NULL, 0, 0);
            }
        });
    }

    void CaptureScreenshot() override
    {
        if (app && app->imageConfig.captureMode == 1)
        {
            app->StartRegionSniper();
            return;
        }
        ExecuteScreenshotCapture(0, 0, 0, 0);
    }

    void CaptureRegionScreenshot(int x, int y, int w, int h) override
    {
        ExecuteScreenshotCapture(x, y, w, h);
    }

    void SetCameraState(bool on) override
    {
        if (!app) return;
        if (on)
        {
            if (!webcam.Start(0, 640, 360))
            {
                app->SetCamera(false, false);
                app->Notify(webcam.GetLastError().empty() ? "No webcam detected" : webcam.GetLastError().c_str(), ov::NotifIcon::Record);
                return;
            }
            app->SetCamera(true, false);
            app->Notify("Camera is now On", ov::NotifIcon::Record);
        }
        else
        {
            webcam.Stop();
            app->SetCamera(false, false);
            app->SetCameraPreviewTexture(nullptr, 0, 0);
            app->Notify("Camera is now Off", ov::NotifIcon::Record);
        }
    }

    void SetImageConfig(const ov::ImageConfig& cfg) override
    {
        (void)cfg;
        if (app) app->SaveConfig();
    }

    void ExecuteScreenshotCapture(int cropX, int cropY, int cropW, int cropH)
    {
        std::filesystem::path dir = std::filesystem::u8path(ResolveCaptureOutputDir(app));
        std::error_code ec;
        std::filesystem::create_directories(dir, ec);

        auto now = std::chrono::system_clock::now();
        std::time_t nowTime = std::chrono::system_clock::to_time_t(now);
        std::tm tmNow{};
        localtime_s(&tmNow, &nowTime);

        int fmt = (app ? (int)app->imageConfig.format : 0);
        const char* ext = (fmt == 1) ? ".jpg" : (fmt == 2 ? ".bmp" : ".png");

        char stem[128];
        snprintf(stem, sizeof(stem), "Screenshot_%04d-%02d-%02d_%02d-%02d-%02d",
                 tmNow.tm_year + 1900, tmNow.tm_mon + 1, tmNow.tm_mday,
                 tmNow.tm_hour, tmNow.tm_min, tmNow.tm_sec);
        std::filesystem::path fullPath = dir / (std::string(stem) + ext);
        for (int suffix = 1; std::filesystem::exists(fullPath, ec) && suffix < 1000; ++suffix)
        {
            fullPath = dir / (std::string(stem) + "_" + std::to_string(suffix) + ext);
        }
        std::string fullPathUtf8 = fullPath.u8string();

        bool captureCursor = (app ? app->imageConfig.captureCursor : true);
        bool copyToClip = (app ? app->imageConfig.copyToClipboard : true);
        int quality = (app ? app->imageConfig.jpgQuality : 90);
        bool excludeOverlay = (app ? app->generalPrefs.excludeOverlay : true);
        int monitorIdx = (app ? app->videoConfig.monitorIndex : -1);

        bool ok = false;
        // Fast path: if actively recording/replaying fullscreen PNG, read directly from recorder's GPU surface
        // to avoid DXGI Desktop Duplication E_ACCESSDENIED contention!
        if (cropW <= 0 && cropH <= 0 && fmt == 0 && !copyToClip &&
            (recorder.IsRecording() || recorder.IsReplayBufferActive()) && !recorder.IsPaused())
        {
            ok = recorder.CaptureActiveFrameToFile(fullPathUtf8.c_str(), fmt, quality, copyToClip);
        }

        if (!ok)
        {
            // Only hide the overlay manually if WDA_EXCLUDEFROMCAPTURE is not already active
            DWORD curAffinity = 0;
            bool affinityActive = g_hWnd && GetWindowDisplayAffinity(g_hWnd, &curAffinity) && curAffinity == 0x00000011;
            bool wasVisible = g_hWnd && IsWindowVisible(g_hWnd);
            bool hidForShot = (wasVisible && excludeOverlay && !affinityActive && g_hWnd);
            if (hidForShot)
            {
                ShowWindow(g_hWnd, SW_HIDE);
                Sleep(60);
            }

            ok = gsr::DxgiCapture::CaptureScreenToFile(fullPathUtf8.c_str(), captureCursor,
                                                       cropX, cropY, cropW, cropH,
                                                       fmt, quality, copyToClip, monitorIdx);

            if (hidForShot)
            {
                ShowWindow(g_hWnd, SW_SHOW);
                if (app && app->overlayVisible) SetForegroundWindow(g_hWnd);
            }
        }

        if (ok)
        {
            printf("[Screenshot] Saved screenshot (%s) to '%s'\n", ext, fullPathUtf8.c_str());
            if (app)
            {
                if (app->imageConfig.showNotification)
                    app->Notify(copyToClip ? "Screenshot saved & copied to clipboard" : "Screenshot saved to Gallery", ov::NotifIcon::Screenshot);
                app->ScanGalleryDirectory();
            }
        }
        else
        {
            printf("[Screenshot] Failed to capture screen to '%s'\n", fullPathUtf8.c_str());
            if (app)
            {
                app->Notify("Failed to capture screenshot", ov::NotifIcon::Screenshot);
            }
        }
    }

    void SetTheme(const char* themeKey, const char* hex) override
    {
        (void)themeKey; (void)hex;
        if (app) app->SaveConfig();
    }

    void SetGeneralPref(const char* key, bool value) override
    {
        if (key && strcmp(key, "Hide overlay from capture") == 0 && g_hWnd)
        {
            if (!SetWindowDisplayAffinity(g_hWnd, value ? 0x00000011 : 0))
            {
                printf("[AmberPlay] Note: SetWindowDisplayAffinity failed (requires Windows 10 2004 / build 19041+ for WDA_EXCLUDEFROMCAPTURE).\n");
            }
        }
        else if (key && strcmp(key, "Start with Windows") == 0)
        {
            HKEY hKey = nullptr;
            if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Run", 0, KEY_SET_VALUE, &hKey) == ERROR_SUCCESS)
            {
                if (value)
                {
                    wchar_t exePath[MAX_PATH] = {};
                    if (GetModuleFileNameW(nullptr, exePath, MAX_PATH) > 0)
                    {
                        std::wstring quoted = std::wstring(L"\"") + exePath + L"\" --minimized";
                        RegSetValueExW(hKey, L"AmberPlay", 0, REG_SZ, (const BYTE*)quoted.c_str(),
                                       (DWORD)((quoted.size() + 1) * sizeof(wchar_t)));
                    }
                }
                else
                {
                    RegDeleteValueW(hKey, L"AmberPlay");
                }
                RegCloseKey(hKey);
            }
        }
        if (app) app->SaveConfig();
    }

    void SetVideoConfig(const ov::VideoConfig& cfg) override
    {
        (void)cfg;
        if (!recorder.IsRecording() && !recorder.IsReplayBufferActive())
        {
            recorder.Destroy();
        }
        g_settingsDirty.store(true);
        if (app) app->SaveConfig();
    }

    void SetHudConfig(const ov::HudConfig& cfg) override
    {
        (void)cfg;
        g_settingsDirty.store(true);
        if (app) app->SaveConfig();
    }

    void SetAudioConfig(const char* key, const char* value) override
    {
        if (key && strcmp(key, "micMode") == 0)
        {
            bool mute = (value && strcmp(value, "off") == 0) || (app && app->systemSoundOnly);
            if (app && app->micMode == ov::MicMode::Ptt && !app->pttActive) mute = true;
            recorder.SetMicMuted(mute);
        }
        g_settingsDirty.store(true);
        if (app) app->SaveConfig();
    }

    void SetTrackState(int trackIdx, int vol, bool muted) override
    {
        recorder.SetTrackVolume(trackIdx, (float)vol / 100.0f);
        recorder.SetTrackMuted(trackIdx, muted);
        g_settingsDirty.store(true);
    }

    void SetShortcut(const char* id, const char* combo) override
    {
        if (!g_hWnd || !id || !combo) return;
        int hotkeyId = 0;
        if (strcmp(id, "overlay") == 0) hotkeyId = HOTKEY_ID_TOGGLE_OVERLAY;
        else if (strcmp(id, "recordToggle") == 0) hotkeyId = HOTKEY_ID_RECORD_TOGGLE;
        else if (strcmp(id, "replaySave") == 0) hotkeyId = HOTKEY_ID_REPLAY_SAVE;
        else if (strcmp(id, "replayToggle") == 0) hotkeyId = HOTKEY_ID_REPLAY_TOGGLE;
        else if (strcmp(id, "screenshot") == 0) hotkeyId = HOTKEY_ID_SCREENSHOT;
        else if (strcmp(id, "mic") == 0) hotkeyId = HOTKEY_ID_MIC_TOGGLE;
        else return;

        // Prevent duplicate shortcut assignments against other bound actions
        if (app && combo[0] != '\0')
        {
            for (int i = 0; i < 7; ++i)
            {
                if (strcmp(app->shortcuts[i].bindId, id) == 0) continue;
                if (_stricmp(app->shortcuts[i].combo, combo) == 0)
                {
                    printf("[Hotkeys] Rejected duplicate binding '%s' for '%s' (already used by '%s')\n",
                           combo, id, app->shortcuts[i].bindId);
                    return;
                }
            }
        }

        // Always unregister any previous keyboard hotkey first (important when rebinding to Mouse3/4/5)
        UnregisterHotKey(g_hWnd, hotkeyId);

        UINT mod = 0;
        UINT vk = ParseComboToVk(combo, &mod, false);
        if (vk != 0)
        {
            if (RegisterHotKey(g_hWnd, hotkeyId, mod | MOD_NOREPEAT, vk))
            {
                printf("[Hotkeys] Re-bound %s to '%s' (mod=0x%X, vk=0x%X)\n", id, combo, mod, vk);
            }
            else
            {
                printf("[Hotkeys] Note: Could not register hotkey for '%s' (Error: %lu)\n", combo, GetLastError());
            }
        }
    }

    void ResetShortcuts() override
    {
        if (g_hWnd)
        {
            UnregisterAppHotkeys(g_hWnd);
            RegisterAppHotkeys(g_hWnd);
            printf("[Hotkeys] Reset all hotkeys to default bindings.\n");
        }
    }

    void BrowseFolder(const char* folderType) override
    {
        if (!app) return;
        if (g_pickingFolder.exchange(true))
            return;

        std::string fType = (folderType && folderType[0]) ? folderType : "videos";
        std::thread([this, fType]() {
            try
            {
                HRESULT hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
                IFileOpenDialog* pFileOpen = nullptr;
                if (SUCCEEDED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_ALL, IID_IFileOpenDialog, reinterpret_cast<void**>(&pFileOpen))))
                {
                    DWORD dwOptions;
                    if (SUCCEEDED(pFileOpen->GetOptions(&dwOptions)))
                    {
                        pFileOpen->SetOptions(dwOptions | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_NOCHANGEDIR);
                    }
                    bool isTemp = (fType == "temp");
                    pFileOpen->SetTitle(isTemp ? L"Select Temporary Files Directory" : L"Select Videos Recording Directory");

                    const char* cur = isTemp ? app->tempPath : app->videoPath;
                    if (cur && cur[0] != '\0')
                    {
                        std::filesystem::path p(cur);
                        std::error_code ec;
                        if (std::filesystem::exists(p, ec))
                        {
                            IShellItem* pCurItem = nullptr;
                            if (SUCCEEDED(SHCreateItemFromParsingName(p.wstring().c_str(), nullptr, IID_PPV_ARGS(&pCurItem))))
                            {
                                pFileOpen->SetFolder(pCurItem);
                                pCurItem->Release();
                            }
                        }
                    }

                    if (g_hWnd) SetForegroundWindow(g_hWnd);

                    if (SUCCEEDED(pFileOpen->Show(g_hWnd)))
                    {
                        IShellItem* pItem = nullptr;
                        if (SUCCEEDED(pFileOpen->GetResult(&pItem)))
                        {
                            PWSTR pszFilePath = nullptr;
                            if (SUCCEEDED(pItem->GetDisplayName(SIGDN_FILESYSPATH, &pszFilePath)))
                            {
                                char chosenPath[MAX_PATH] = "";
                                WideCharToMultiByte(CP_UTF8, 0, pszFilePath, -1, chosenPath, MAX_PATH, nullptr, nullptr);
                                CoTaskMemFree(pszFilePath);

                                if (isTemp)
                                {
                                    snprintf(app->tempPath, sizeof(app->tempPath), "%s\\", chosenPath);
                                }
                                else
                                {
                                    snprintf(app->videoPath, sizeof(app->videoPath), "%s\\", chosenPath);
                                    app->ScanGalleryDirectory();
                                }
                                app->SaveConfig();
                                app->Notify(isTemp ? "Temp folder updated" : "Videos folder updated", ov::NotifIcon::Record);
                            }
                            pItem->Release();
                        }
                    }
                    pFileOpen->Release();
                }
                if (SUCCEEDED(hr)) CoUninitialize();
            }
            catch (...) {}
            g_pickingFolder = false;
        }).detach();
    }

    void OpenFileLocation(uint64_t itemId) override
    {
        if (!app) return;
        for (const auto& it : app->galleryItems)
        {
            if (it.id == itemId && !it.filePath.empty())
            {
                std::string path = it.filePath;
                std::wstring wpath = Utf8ToWide(path.c_str());
                std::thread([wpath]() {
                    AllowSetForegroundWindow(ASFW_ANY);
                    if (g_hWnd)
                    {
                        // Temporarily yield topmost so Windows Explorer pops directly into the foreground
                        SetWindowPos(g_hWnd, HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
                    }
                    std::wstring cmd = L"/select,\"" + wpath + L"\"";
                    ShellExecuteW(nullptr, L"open", L"explorer.exe", cmd.c_str(), nullptr, SW_SHOWNORMAL);

                    // Ensure the Explorer window gains foreground focus over the overlay
                    for (int i = 0; i < 15; ++i)
                    {
                        std::this_thread::sleep_for(std::chrono::milliseconds(100));
                        HWND hExp = FindWindowW(L"CabinetWClass", nullptr);
                        if (hExp && IsWindowVisible(hExp))
                        {
                            SetForegroundWindow(hExp);
                            BringWindowToTop(hExp);
                            break;
                        }
                    }
                }).detach();
                return;
            }
        }
    }

    void DeleteGalleryItem(uint64_t itemId) override
    {
        if (!app) return;
        for (const auto& it : app->galleryItems)
        {
            if (it.id == itemId && !it.filePath.empty())
            {
                std::error_code ec;
                std::filesystem::remove(std::filesystem::u8path(it.filePath), ec);
                ov::GalleryMediaManager::InvalidateThumbnail(it.filePath);
                app->ScanGalleryDirectory();
                return;
            }
        }
    }

    void OpenMediaModal(uint64_t itemId) override
    {
        // Handled natively inside in-overlay media player modal; do NOT launch external Windows player.
        (void)itemId;
    }
};

// ---------------------------------------------------------------------------
// DirectX 11 state
// ---------------------------------------------------------------------------
static ID3D11Device*           g_pd3dDevice = nullptr;
static ID3D11DeviceContext*    g_pd3dDeviceContext = nullptr;
static IDXGISwapChain*         g_pSwapChain = nullptr;
static UINT                    g_ResizeWidth = 0, g_ResizeHeight = 0;
static ID3D11RenderTargetView* g_mainRenderTargetView = nullptr;

static bool g_Fullscreen = true;
static UINT g_Dpi = 96;
static UINT g_PendingDpi = 0;

static bool CreateDeviceD3D(HWND hWnd);
static void CleanupDeviceD3D();
static void CreateRenderTarget();
static void CleanupRenderTarget();

static void CreateRenderTarget()
{
    ID3D11Texture2D* pBackBuffer = nullptr;
    g_pSwapChain->GetBuffer(0, IID_PPV_ARGS(&pBackBuffer));
    if (pBackBuffer == nullptr) return;
    g_pd3dDevice->CreateRenderTargetView(pBackBuffer, nullptr, &g_mainRenderTargetView);
    pBackBuffer->Release();
}

static void CleanupRenderTarget()
{
    if (g_mainRenderTargetView) { g_mainRenderTargetView->Release(); g_mainRenderTargetView = nullptr; }
}

static bool CreateDeviceD3D(HWND hWnd)
{
    DXGI_SWAP_CHAIN_DESC sd;
    ZeroMemory(&sd, sizeof(sd));
    sd.BufferCount = 2;
    sd.BufferDesc.Width = 0;
    sd.BufferDesc.Height = 0;
    sd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    sd.BufferDesc.RefreshRate.Numerator = 60;
    sd.BufferDesc.RefreshRate.Denominator = 1;
    sd.Flags = DXGI_SWAP_CHAIN_FLAG_ALLOW_MODE_SWITCH;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.OutputWindow = hWnd;
    sd.SampleDesc.Count = 1;
    sd.SampleDesc.Quality = 0;
    sd.Windowed = TRUE;
    sd.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;

    UINT createDeviceFlags = 0;
    D3D_FEATURE_LEVEL featureLevel;
    const D3D_FEATURE_LEVEL featureLevelArray[2] = { D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_0 };
    if (D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, createDeviceFlags,
                                      featureLevelArray, 2, D3D11_SDK_VERSION, &sd, &g_pSwapChain,
                                      &g_pd3dDevice, &featureLevel, &g_pd3dDeviceContext) != S_OK)
        return false;

    CreateRenderTarget();
    return true;
}

static void CleanupDeviceD3D()
{
    CleanupRenderTarget();
    if (g_pSwapChain) { g_pSwapChain->Release(); g_pSwapChain = nullptr; }
    if (g_pd3dDeviceContext) { g_pd3dDeviceContext->Release(); g_pd3dDeviceContext = nullptr; }
    if (g_pd3dDevice) { g_pd3dDevice->Release(); g_pd3dDevice = nullptr; }
}

#ifndef WM_DPICHANGED
#define WM_DPICHANGED 0x02E0
#endif

// ---------------------------------------------------------------------------
// Overlay visibility helpers (tray implementation moved to platform/TrayMenu.cpp)
// ---------------------------------------------------------------------------
static void ToggleOverlay(HWND hWnd)
{
    if (g_pickingFolder) return;
    if (g_pApp)
    {
        g_pApp->overlayVisible = !g_pApp->overlayVisible;
        if (!g_pApp->overlayVisible)
        {
            g_pApp->selPopup.open = false;
            g_pApp->CloseDropdowns();
            g_pApp->CloseCardSubmenus();
        }
        if (g_Fullscreen)
            SetOverlayInteractivity(hWnd, g_pApp->overlayVisible);
    }
}

static void OpenOverlayView(HWND hWnd, ov::View v)
{
    if (g_pApp)
    {
        g_pApp->overlayVisible = true;
        g_pApp->SwitchView(v);
        if (g_Fullscreen)
            SetOverlayInteractivity(hWnd, true);
    }
}

// ---------------------------------------------------------------------------
// WndProc
// ---------------------------------------------------------------------------
extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);

static LRESULT WINAPI WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    UINT taskbarMsg = GetTaskbarRestartMessage();
    if (taskbarMsg != 0 && msg == taskbarMsg)
    {
        ReaddTrayOnTaskbarRestart();
        return 0;
    }

    if (ImGui_ImplWin32_WndProcHandler(hWnd, msg, wParam, lParam))
        return 1;
    switch (msg)
    {
    case WM_SIZE:
        if (wParam == SIZE_MINIMIZED)
            return 0;
        g_ResizeWidth = (UINT)LOWORD(lParam);
        g_ResizeHeight = (UINT)HIWORD(lParam);
        return 0;
    case WM_SYSCOMMAND:
        if ((wParam & 0xfff0) == SC_KEYMENU)   // disable the ALT application menu
            return 0;
        break;
    case WM_MEASUREITEM:
        if (HandleTrayMeasureItem(hWnd, (LPMEASUREITEMSTRUCT)lParam))
            return TRUE;
        break;
    case WM_DRAWITEM:
        if (HandleTrayDrawItem((LPDRAWITEMSTRUCT)lParam, g_pApp ? (int)g_pApp->theme : 0))
            return TRUE;
        break;
    case WM_TRAYICON:
    {
        if (lParam == WM_LBUTTONUP || lParam == WM_LBUTTONDBLCLK)
        {
            ToggleOverlay(hWnd);
            return 0;
        }
        else if (lParam == WM_RBUTTONUP || lParam == WM_CONTEXTMENU)
        {
            TrayContext ctx{};
            ctx.isRecording = g_pHost && g_pHost->recorder.IsRecording();
            ctx.isPaused = g_pHost && g_pHost->recorder.IsPaused();
            ctx.durationSec = ctx.isRecording ? g_pHost->recorder.GetDurationSeconds() : 0.0;
            ctx.overlayVisible = g_pApp && g_pApp->overlayVisible;
            ctx.themeIdx = g_pApp ? (int)g_pApp->theme : 0;
            ShowTrayMenu(hWnd, ctx);
            return 0;
        }
        break;
    }
    case WM_COMMAND:
    {
        int id = LOWORD(wParam);
        if (id == IDM_TRAY_TOGGLE_OVERLAY)
        {
            ToggleOverlay(hWnd);
            return 0;
        }
        else if (id == IDM_TRAY_START_STOP_REC)
        {
            if (g_pHost)
            {
                bool isRec = g_pHost->recorder.IsRecording();
                g_pHost->ToggleRecording(!isRec);
            }
            return 0;
        }
        else if (id == IDM_TRAY_PAUSE_RESUME)
        {
            if (g_pHost && g_pHost->recorder.IsRecording())
            {
                g_pHost->TogglePauseRecording(!g_pHost->recorder.IsPaused());
            }
            return 0;
        }
        else if (id == IDM_TRAY_SAVE_REPLAY)
        {
            if (g_pHost && g_pApp)
            {
                int mins = g_pApp->videoConfig.replayLengthMins > 0 ? g_pApp->videoConfig.replayLengthMins : 5;
                g_pHost->SaveInstantReplay(mins);
            }
            return 0;
        }
        else if (id == IDM_TRAY_SCREENSHOT)
        {
            if (g_pHost)
            {
                g_pHost->CaptureScreenshot();
            }
            return 0;
        }
        else if (id == IDM_TRAY_GALLERY)
        {
            OpenOverlayView(hWnd, ov::View::Gallery);
            return 0;
        }
        else if (id == IDM_TRAY_SETTINGS)
        {
            OpenOverlayView(hWnd, ov::View::Settings);
            return 0;
        }
        else if (id == IDM_TRAY_EXIT)
        {
            ::DestroyWindow(hWnd);
            return 0;
        }
        break;
    }
    case WM_HOTKEY:
    {
        int hotkeyId = (int)wParam;
        if (hotkeyId == HOTKEY_ID_TOGGLE_OVERLAY)
        {
            ToggleOverlay(hWnd);
            return 0;
        }
        else if (hotkeyId == HOTKEY_ID_RECORD_TOGGLE)
        {
            if (g_pHost)
            {
                bool isRec = g_pHost->recorder.IsRecording();
                g_pHost->ToggleRecording(!isRec);
            }
            return 0;
        }
        else if (hotkeyId == HOTKEY_ID_REPLAY_SAVE)
        {
            if (g_pHost && g_pApp)
            {
                int mins = g_pApp->videoConfig.replayLengthMins > 0 ? g_pApp->videoConfig.replayLengthMins : 5;
                g_pHost->SaveInstantReplay(mins);
            }
            return 0;
        }
        else if (hotkeyId == HOTKEY_ID_REPLAY_TOGGLE)
        {
            if (g_pHost && g_pApp)
            {
                bool isReplay = g_pHost->recorder.IsReplayBufferActive();
                int mins = g_pApp->videoConfig.replayLengthMins > 0 ? g_pApp->videoConfig.replayLengthMins : 5;
                g_pHost->ToggleInstantReplay(!isReplay, mins);
            }
            return 0;
        }
        else if (hotkeyId == HOTKEY_ID_SCREENSHOT)
        {
            if (g_pHost)
            {
                g_pHost->CaptureScreenshot();
            }
            return 0;
        }
        else if (hotkeyId == HOTKEY_ID_MIC_TOGGLE)
        {
            if (g_pApp)
            {
                if (g_pApp->micMode == ov::MicMode::Off)
                    g_pApp->SetMicMode(g_pApp->lastActiveMicMode == ov::MicMode::Off ? ov::MicMode::AlwaysOn : g_pApp->lastActiveMicMode);
                else
                    g_pApp->SetMicMode(ov::MicMode::Off);
                const char* msg = (g_pApp->micMode == ov::MicMode::Off) ? "Microphone Off"
                                : (g_pApp->micMode == ov::MicMode::Ptt) ? "Microphone Push-to-talk"
                                : "Microphone On";
                g_pApp->Notify(msg, ov::NotifIcon::Record);
            }
            return 0;
        }
        break;
    }
    case WM_DPICHANGED:
    {
        g_PendingDpi = HIWORD(wParam);
        RECT* pr = (RECT*)lParam;
        SetWindowPos(hWnd, nullptr, pr->left, pr->top, pr->right - pr->left, pr->bottom - pr->top,
                     SWP_NOZORDER | SWP_NOACTIVATE);
        return 0;
    }
    case WM_DESTROY:
        RemoveTray();
        ::PostQuitMessage(0);
        return 0;
    }
    return ::DefWindowProcW(hWnd, msg, wParam, lParam);
}

// ---------------------------------------------------------------------------
// Fullscreen toggle (borderless popup over the monitor — transparent in-game overlay)
// ---------------------------------------------------------------------------
static void ApplyFullscreen(HWND hWnd, bool fullscreen)
{
    DWORD style = (DWORD)GetWindowLongPtrW(hWnd, GWL_STYLE);
    LONG_PTR exStyle = GetWindowLongPtrW(hWnd, GWL_EXSTYLE);
    if (fullscreen)
    {
        MONITORINFO mi;
        mi.cbSize = sizeof(mi);
        HMONITOR mon = MonitorFromWindow(hWnd, MONITOR_DEFAULTTONEAREST);
        GetMonitorInfo(mon, &mi);

        style = (style & ~(WS_CAPTION | WS_THICKFRAME | WS_OVERLAPPEDWINDOW)) | WS_POPUP;
        exStyle |= WS_EX_TOPMOST | WS_EX_LAYERED | WS_EX_TOOLWINDOW;

        SetWindowLongPtrW(hWnd, GWL_STYLE, style);
        SetWindowLongPtrW(hWnd, GWL_EXSTYLE, exStyle);

        MARGINS margins = { -1, -1, -1, -1 };
        DwmExtendFrameIntoClientArea(hWnd, &margins);

        SetWindowPos(hWnd, HWND_TOPMOST, mi.rcMonitor.left, mi.rcMonitor.top,
                     mi.rcMonitor.right - mi.rcMonitor.left, mi.rcMonitor.bottom - mi.rcMonitor.top,
                     SWP_FRAMECHANGED | SWP_NOACTIVATE | SWP_SHOWWINDOW);

        if (g_pApp)
        {
            if (g_pApp->generalPrefs.excludeOverlay)
                SetWindowDisplayAffinity(hWnd, 0x00000011);
            SetOverlayInteractivity(hWnd, g_pApp->overlayVisible);
        }
    }
    else
    {
        RECT wr = { 0, 0, 1600, 900 };
        AdjustWindowRect(&wr, WS_OVERLAPPEDWINDOW, FALSE);
        int w = wr.right - wr.left, h = wr.bottom - wr.top;
        MONITORINFO mi;
        mi.cbSize = sizeof(mi);
        GetMonitorInfo(MonitorFromWindow(hWnd, MONITOR_DEFAULTTONEAREST), &mi);
        int cx = mi.rcWork.left + ((mi.rcWork.right - mi.rcWork.left) - w) / 2;
        int cy = mi.rcWork.top + ((mi.rcWork.bottom - mi.rcWork.top) - h) / 2;

        style = (style & ~WS_POPUP) | WS_CAPTION | WS_THICKFRAME |
                WS_MINIMIZEBOX | WS_MAXIMIZEBOX | WS_SYSMENU;
        exStyle &= ~(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_TRANSPARENT);

        SetWindowLongPtrW(hWnd, GWL_STYLE, style);
        SetWindowLongPtrW(hWnd, GWL_EXSTYLE, exStyle);

        MARGINS margins = { 0, 0, 0, 0 };
        DwmExtendFrameIntoClientArea(hWnd, &margins);

        SetWindowPos(hWnd, HWND_NOTOPMOST, cx, cy, w, h, SWP_FRAMECHANGED | SWP_SHOWWINDOW);
    }
    g_Fullscreen = fullscreen;
}

// ---------------------------------------------------------------------------
// DPI awareness
// ---------------------------------------------------------------------------
typedef BOOL (WINAPI* SetProcessDpiAwarenessContextFn)(HANDLE);
typedef HRESULT(WINAPI* SetProcessDpiAwarenessFn)(int);
typedef UINT (WINAPI* GetDpiForWindowFn)(HWND);

static void MakeDpiAware()
{
    HMODULE u32 = GetModuleHandleW(L"user32.dll");
    if (u32)
    {
        if (auto f = (SetProcessDpiAwarenessContextFn)GetProcAddress(u32, "SetProcessDpiAwarenessContext"))
        {
            // DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2 == (HANDLE)-4
            if (f((HANDLE)-4))
                return;
        }
    }
    HMODULE shc = LoadLibraryW(L"shcore.dll");
    if (shc)
    {
        if (auto f = (SetProcessDpiAwarenessFn)GetProcAddress(shc, "SetProcessDpiAwareness"))
        {
            f(2); // PROCESS_PER_MONITOR_DPI_AWARE
            return;
        }
    }
    SetProcessDPIAware();
}

static UINT QueryDpi(HWND hWnd)
{
    HMODULE u32 = GetModuleHandleW(L"user32.dll");
    if (u32)
        if (auto f = (GetDpiForWindowFn)GetProcAddress(u32, "GetDpiForWindow"))
            return f(hWnd);
    HDC dc = GetDC(hWnd);
    UINT dpi = (UINT)GetDeviceCaps(dc, LOGPIXELSX);
    ReleaseDC(hWnd, dc);
    return dpi;
}

// ---------------------------------------------------------------------------
// Font directory discovery (assets/fonts next to the exe or the project root)
// ---------------------------------------------------------------------------
static std::string Narrow(const std::wstring& s)
{
    if (s.empty()) return std::string();
    int n = WideCharToMultiByte(CP_UTF8, 0, s.c_str(), (int)s.size(), nullptr, 0, nullptr, nullptr);
    std::string out(n, 0);
    WideCharToMultiByte(CP_UTF8, 0, s.c_str(), (int)s.size(), &out[0], n, nullptr, nullptr);
    return out;
}

static bool DirHasFonts(const std::wstring& dir)
{
    DWORD a = GetFileAttributesW((dir + L"\\Inter-Regular.ttf").c_str());
    return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}

static bool FindFontDir(std::string& outNarrow)
{
    wchar_t exe[MAX_PATH];
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    std::wstring exePath(exe);
    size_t slash = exePath.find_last_of(L"\\/");
    std::wstring exeDir = slash != std::wstring::npos ? exePath.substr(0, slash) : L".";
    size_t psl = exeDir.find_last_of(L"\\/");
    std::wstring parentDir = psl != std::wstring::npos ? exeDir.substr(0, psl) : exeDir;
    const std::wstring candidates[4] = {
        exeDir + L"\\assets\\fonts",
        parentDir + L"\\assets\\fonts",
        std::wstring(L"assets\\fonts"),
        std::wstring(L".\\assets\\fonts"),
    };
    for (int i = 0; i < 4; i++)
        if (DirHasFonts(candidates[i])) { outNarrow = Narrow(candidates[i]); return true; }
    return false;
}

// ---------------------------------------------------------------------------
// WinMain
// ---------------------------------------------------------------------------
int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE, PWSTR, int)
{
    // Single-instance mutex (prevents duplicate tray icons / fighting over hotkeys & IPC pipe)
    HANDLE hSingleMutex = CreateMutexW(nullptr, TRUE, L"Local\\AmberPlay_SingleInstance_Mutex");
    if (hSingleMutex && GetLastError() == ERROR_ALREADY_EXISTS)
    {
        CloseHandle(hSingleMutex);
        return 0;
    }

    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    MakeDpiAware();

    // optional --scale=N.N / --no-scale / --minimized override
    float forceScale = 0.0f;
    bool startMinimized = false;
    {
        LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), nullptr);
        if (argv)
        {
            int argc = 0;
            while (argv[argc]) argc++;
            for (int i = 1; i < argc; i++)
            {
                std::wstring a = argv[i];
                if (a == L"--no-scale") forceScale = 1.0f;
                else if (a == L"--minimized") startMinimized = true;
                else if (a.rfind(L"--scale=", 0) == 0)
                    forceScale = (float)_wtof(a.c_str() + 9);
            }
            LocalFree(argv);
        }
    }

    HICON hAppIcon = (HICON)LoadImageW(hInstance, MAKEINTRESOURCEW(IDI_AMBERPLAY_APP), IMAGE_ICON, 0, 0, LR_DEFAULTSIZE | LR_SHARED);
    HICON hAppIconSm = (HICON)LoadImageW(hInstance, MAKEINTRESOURCEW(IDI_AMBERPLAY_IDLE), IMAGE_ICON, GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), LR_SHARED);
    if (!hAppIcon) hAppIcon = LoadIcon(nullptr, IDI_APPLICATION);
    if (!hAppIconSm) hAppIconSm = hAppIcon;

    WNDCLASSEXW wc = { sizeof(wc), CS_HREDRAW | CS_VREDRAW, WndProc, 0L, 0L,
                       hInstance, hAppIcon, nullptr, nullptr, nullptr, L"OverlayWnd", hAppIconSm };
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    ::RegisterClassExW(&wc);
    HWND hwnd = ::CreateWindowW(wc.lpszClassName, L"AmberPlay",
                                WS_OVERLAPPEDWINDOW, 100, 100, 1600, 900,
                                nullptr, nullptr, hInstance, nullptr);

    if (!CreateDeviceD3D(hwnd))
    {
        CleanupDeviceD3D();
        ::UnregisterClassW(wc.lpszClassName, wc.hInstance);
        return 1;
    }

    SendMessage(hwnd, WM_SETICON, ICON_BIG, (LPARAM)hAppIcon);
    SendMessage(hwnd, WM_SETICON, ICON_SMALL, (LPARAM)hAppIconSm);
    InitTray(hwnd, hInstance);

    if (!startMinimized)
    {
        ::ShowWindow(hwnd, SW_SHOWDEFAULT);
        ::UpdateWindow(hwnd);
    }

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;                 // we manage all layout ourselves
    // (keyboard nav deliberately off: keybind capture reads raw key events and
    //  nav-activation must not click buttons behind the capture overlay)

    std::string fontDir;
    bool haveFonts = FindFontDir(fontDir);

    g_Dpi = QueryDpi(hwnd);
    float uiScale = forceScale > 0.05f ? forceScale : (float)g_Dpi / 96.0f;
    if (uiScale < 0.5f) uiScale = 0.5f;
    if (uiScale > 3.0f) uiScale = 3.0f;
    if (!haveFonts)
        MessageBoxW(hwnd,
            L"assets/fonts not found.\n\nCopy the assets folder next to the executable "
            L"(or run from the project root). The UI will fall back to ImGui's default font.",
            L"Fonts missing", MB_ICONWARNING);
    if (haveFonts)
        ov::LoadOverlayFonts(uiScale, fontDir.c_str());
    else
        io.Fonts->AddFontDefault();

    ImGui::StyleColorsDark();
    ImGui_ImplWin32_Init(hwnd);
    ImGui_ImplDX11_Init(g_pd3dDevice, g_pd3dDeviceContext);
    ov::GalleryMediaManager::SetDevice(g_pd3dDevice, g_pd3dDeviceContext);

    WindowsOverlayHost host;
    ov::OverlayApp app;
    host.app = &app;
    g_pHost = &host;
    g_pApp = &app;
    g_hWnd = hwnd;

    app.Init(uiScale, &host, fontDir.c_str());
    host.InitBackend();
    host.RefreshAudioSources();
    host.RefreshMonitorList();
    host.RefreshWindowList();

    // Sync 'Start with Windows' toggle with actual HKCU Run registry entry
    {
        HKEY hRun = nullptr;
        bool regEnabled = false;
        if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Run", 0, KEY_QUERY_VALUE, &hRun) == ERROR_SUCCESS)
        {
            DWORD type = 0, cbData = 0;
            if (RegQueryValueExW(hRun, L"AmberPlay", nullptr, &type, nullptr, &cbData) == ERROR_SUCCESS &&
                (type == REG_SZ || type == REG_EXPAND_SZ) && cbData > 0)
            {
                regEnabled = true;
            }
            RegCloseKey(hRun);
        }
        app.generalPrefs.startWithWindows = regEnabled;
    }

    // Apply persisted overlay capture visibility on startup
    if (g_hWnd && app.generalPrefs.excludeOverlay)
    {
        SetWindowDisplayAffinity(g_hWnd, 0x00000011);
    }

    // Synchronize global mic mute state with loaded preferences (PTT starts muted until key is held)
    host.recorder.SetMicMuted(app.systemSoundOnly || app.micMode == ov::MicMode::Off || app.micMode == ov::MicMode::Ptt);

    // Register Windows Global Hotkeys from saved preferences
    for (int i = 0; i < 7; i++)
    {
        host.SetShortcut(app.shortcuts[i].bindId, app.shortcuts[i].combo);
    }

    // launch fullscreen (transparent borderless overlay over the monitor)
    if (startMinimized)
    {
        app.overlayVisible = false;
        // Clear & present a 100% transparent frame BEFORE showing the layered popup so nothing flashes on boot
        const float transparentClear[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
        g_pd3dDeviceContext->OMSetRenderTargets(1, &g_mainRenderTargetView, nullptr);
        g_pd3dDeviceContext->ClearRenderTargetView(g_mainRenderTargetView, transparentClear);
        g_pSwapChain->Present(0, 0);
    }
    ApplyFullscreen(hwnd, true);
    if (startMinimized)
        SetOverlayInteractivity(hwnd, false);

    // main loop
    bool done = false;
    bool prevAltEnter = false;
    while (!done)
    {
        MSG msg;
        while (::PeekMessage(&msg, nullptr, 0U, 0U, PM_REMOVE))
        {
            ::TranslateMessage(&msg);
            ::DispatchMessage(&msg);
            if (msg.message == WM_QUIT)
                done = true;
        }
        if (done)
            break;

        // DPI change -> rebuild the font atlas at the new scale
        if (g_PendingDpi != 0 && g_PendingDpi != g_Dpi)
        {
            g_Dpi = g_PendingDpi;
            g_PendingDpi = 0;
            float nscale = forceScale > 0.05f ? forceScale : (float)g_Dpi / 96.0f;
            if (nscale < 0.5f) nscale = 0.5f;
            if (nscale > 3.0f) nscale = 3.0f;
            ImGui_ImplDX11_InvalidateDeviceObjects();
            if (haveFonts)
                ov::LoadOverlayFonts(nscale, fontDir.c_str());
            else
            { io.Fonts->Clear(); io.Fonts->AddFontDefault(); }
            io.Fonts->Build();
            ImGui_ImplDX11_CreateDeviceObjects();
            app.UpdateScale(nscale);
        }

        // resize
        if (g_ResizeWidth != 0 && g_ResizeHeight != 0)
        {
            CleanupRenderTarget();
            g_pSwapChain->ResizeBuffers(0, g_ResizeWidth, g_ResizeHeight, DXGI_FORMAT_UNKNOWN, 0);
            g_ResizeWidth = g_ResizeHeight = 0;
            CreateRenderTarget();
        }

        // Global Push-To-Talk (PTT) key listener (supports keyboard AND Mouse3/4/5)
        if (!app.systemSoundOnly && app.micMode == ov::MicMode::Ptt && app.activeKeybind < 0)
        {
            bool held = IsPttComboHeldDown(app.shortcuts[1].combo);
            if (held != app.pttActive)
            {
                app.pttActive = held;
                host.recorder.SetMicMuted(!held);
            }
        }
        else if (app.pttActive)
        {
            app.pttActive = false;
            if (app.micMode == ov::MicMode::Ptt || app.micMode == ov::MicMode::Off || app.systemSoundOnly)
                host.recorder.SetMicMuted(true);
        }

        // Edge-triggered global mouse-button shortcut polling
        // (non-overlay actions only fire when overlay is hidden so Mouse3/4/5 don't interfere with UI)
        static bool prevMouseBindDown[7] = {};
        if (app.activeKeybind < 0)
        {
            for (int i = 0; i < 7; ++i)
            {
                if (i == 1) continue; // PTT handled above
                if (!strstr(app.shortcuts[i].combo, "Mouse")) { prevMouseBindDown[i] = false; continue; }
                bool down = IsPttComboHeldDown(app.shortcuts[i].combo);
                if (down && !prevMouseBindDown[i])
                {
                    if (i == 0) ToggleOverlay(hwnd);
                    else if (!app.overlayVisible)
                    {
                        if (i == 2) app.SetMicMode(app.micMode == ov::MicMode::Off
                            ? (app.lastActiveMicMode == ov::MicMode::Off ? ov::MicMode::AlwaysOn : app.lastActiveMicMode)
                            : ov::MicMode::Off);
                        else if (i == 3) host.CaptureScreenshot();
                        else if (i == 4) host.ToggleRecording(!host.recorder.IsRecording());
                        else if (i == 5) host.ToggleInstantReplay(!host.recorder.IsReplayBufferActive(), app.videoConfig.replayLengthMins);
                        else if (i == 6) host.SaveInstantReplay(app.videoConfig.replayLengthMins);
                    }
                }
                prevMouseBindDown[i] = down;
            }
        }

        // Keep thread-safe RecorderSettings snapshot refreshed only when dirty (no 2 Hz WASAPI polling when idle!)
        static bool s_prevOverlayVisibleForSnap = true;
        if (!app.overlayVisible && s_prevOverlayVisibleForSnap)
            g_settingsDirty.store(true);
        s_prevOverlayVisibleForSnap = app.overlayVisible;

        if (g_settingsDirty.exchange(false))
        {
            gsr::RecorderSettings snap = BuildRecorderSettings(&app);
            std::lock_guard<std::mutex> lock(g_settingsMutex);
            g_settingsSnapshot = std::move(snap);
        }

        // Compute lightweight hidden-render signature:
        // Skip D3D11 Clear/ImGui/Present completely whenever the overlay is hidden and nothing visible changed —
        // EVEN while actively recording or running Instant Replay (eliminates 144Hz hidden ImGui overhead during games!).
        static bool s_wasCompletelyIdle = false;
        static bool s_wasHiddenSkip = false;
        static uint64_t s_lastIdleSig = 0;
        static double s_lastTrayTipSec = 0.0;
        bool isRecNow = host.recorder.IsRecording();
        bool isPausedNow = isRecNow && host.recorder.IsPaused();
        bool isReplayNow = host.recorder.IsReplayBufferActive();

        uint64_t idleSig = 14695981039346656037ULL;
        auto mix = [&](uint64_t v) { idleSig ^= v; idleSig *= 1099511628211ULL; };
        mix((uint64_t)app.hudConfig.enabled);
        mix((uint64_t)app.hudConfig.posX);
        mix((uint64_t)app.hudConfig.posY);
        mix((uint64_t)app.hudConfig.size);
        mix((uint64_t)app.hudConfig.vertical);
        mix((uint64_t)app.hudConfig.showRec);
        mix((uint64_t)app.hudConfig.showReplay);
        mix((uint64_t)app.hudConfig.showMic);
        mix((uint64_t)app.hudConfig.showCam);
        mix((uint64_t)app.micMode);
        mix((uint64_t)app.pttActive);
        mix((uint64_t)app.systemSoundOnly);
        mix((uint64_t)app.theme);
        mix((uint64_t)isRecNow);
        mix((uint64_t)isPausedNow);
        mix((uint64_t)isReplayNow);
        mix((uint64_t)g_Fullscreen);

        bool canSkipRender = !app.overlayVisible && !app.regionSniperActive &&
                             app.notif.phase == ov::NotifPhase::Idle &&
                             !app.HasPendingWorkerItems() &&
                             !app.cameraOn;
        bool completelyIdle = canSkipRender && !isRecNow && !isReplayNow;

        if (canSkipRender && s_wasHiddenSkip && idleSig == s_lastIdleSig)
        {
            // Keep tray timer updated at most once per second while recording
            if (isRecNow)
            {
                double nowTip = (double)GetTickCount64() / 1000.0;
                if ((nowTip - s_lastTrayTipSec) >= 1.0)
                {
                    s_lastTrayTipSec = nowTip;
                    double dur = host.recorder.GetDurationSeconds();
                    app.SetRecordingTime(dur);
                    int m = (int)(dur / 60.0);
                    int s = (int)(dur) % 60;
                    wchar_t tip[128];
                    if (isPausedNow)
                    {
                        swprintf_s(tip, L"AmberPlay - Paused (%02d:%02d)", m, s);
                        UpdateTrayState(hwnd, TrayState::Paused, tip);
                    }
                    else
                    {
                        swprintf_s(tip, L"AmberPlay - Recording (%02d:%02d)", m, s);
                        UpdateTrayState(hwnd, TrayState::Recording, tip);
                    }
                }
            }

            DWORD waitMs = 16; // responsive PTT/Mouse polling while recording/replaying
            if (completelyIdle)
            {
                bool needMousePoll = false;
                for (int i = 0; i < 7; ++i)
                {
                    if (i == 1) continue;
                    if (strstr(app.shortcuts[i].combo, "Mouse")) { needMousePoll = true; break; }
                }
                waitMs = needMousePoll ? 100 : INFINITE;
            }
            MsgWaitForMultipleObjects(0, nullptr, FALSE, waitMs, QS_ALLINPUT);
            continue;
        }
        s_lastIdleSig = idleSig;

        // start the frame
        ImGui_ImplDX11_NewFrame();
        ImGui_ImplWin32_NewFrame();
        ImGui::NewFrame();

        // Upload latest live webcam frame to D3D11 dynamic texture AND forward to Recorder GPU PiP stream
        static int s_camTexW = 0, s_camTexH = 0;
        static uint64_t s_camSeq = 0;
        static std::vector<uint8_t> s_camRgba;
        if (app.cameraOn && host.webcam.IsRunning())
        {
            int cw = 0, ch = 0;
            if (host.webcam.CopyLatestFrame(s_camRgba, cw, ch, s_camSeq) && cw > 0 && ch > 0)
            {
                host.recorder.UpdateWebcamPipFrame(s_camRgba.data(), cw, ch);
                if (!g_camTex || s_camTexW != cw || s_camTexH != ch)
                {
                    if (g_camSrv) { g_camSrv->Release(); g_camSrv = nullptr; }
                    if (g_camTex) { g_camTex->Release(); g_camTex = nullptr; }
                    D3D11_TEXTURE2D_DESC td{};
                    td.Width = cw; td.Height = ch; td.MipLevels = 1; td.ArraySize = 1;
                    td.Format = DXGI_FORMAT_R8G8B8A8_UNORM; td.SampleDesc.Count = 1;
                    td.Usage = D3D11_USAGE_DYNAMIC; td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
                    td.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
                    if (SUCCEEDED(g_pd3dDevice->CreateTexture2D(&td, nullptr, &g_camTex)))
                    {
                        g_pd3dDevice->CreateShaderResourceView(g_camTex, nullptr, &g_camSrv);
                        s_camTexW = cw; s_camTexH = ch;
                    }
                }
                if (g_camTex)
                {
                    D3D11_MAPPED_SUBRESOURCE mapped{};
                    if (SUCCEEDED(g_pd3dDeviceContext->Map(g_camTex, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped)))
                    {
                        for (int y = 0; y < ch; ++y)
                            memcpy((uint8_t*)mapped.pData + (size_t)y * mapped.RowPitch, s_camRgba.data() + (size_t)y * cw * 4, (size_t)cw * 4);
                        g_pd3dDeviceContext->Unmap(g_camTex, 0);
                        app.SetCameraPreviewTexture(g_camSrv, cw, ch);
                    }
                }
            }
        }
        else if (g_camSrv)
        {
            host.recorder.ClearWebcamPip();
            app.SetCameraPreviewTexture(nullptr, 0, 0);
            g_camSrv->Release(); g_camSrv = nullptr;
            if (g_camTex) { g_camTex->Release(); g_camTex = nullptr; }
            s_camTexW = s_camTexH = 0;
            s_camSeq = 0;
        }

        // Alt+Enter toggles fullscreen <-> windowed mode
        bool altEnter = io.KeyAlt && ImGui::IsKeyPressed(ImGuiKey_Enter, false);
        if (altEnter && !prevAltEnter)
            ApplyFullscreen(hwnd, !g_Fullscreen);
        prevAltEnter = altEnter;

        // Sync overlay interactivity if visibility changed from within app or region sniper active
        static bool lastInteractive = false;
        bool shouldBeInteractive = (app.overlayVisible || app.regionSniperActive);
        if (shouldBeInteractive != lastInteractive)
        {
            lastInteractive = shouldBeInteractive;
            if (!app.overlayVisible && !app.regionSniperActive)
            {
                app.selPopup.open = false;
                app.CloseDropdowns();
                app.CloseCardSubmenus();
            }
            if (g_Fullscreen)
                SetOverlayInteractivity(hwnd, shouldBeInteractive);
        }

        // Esc on the main view hides the overlay and returns focus to the game
        if (app.ConsumeRestoreWindowedRequest() && g_Fullscreen)
        {
            app.overlayVisible = false;
            lastInteractive = false;
            app.selPopup.open = false;
            app.CloseDropdowns();
            app.CloseCardSubmenus();
            SetOverlayInteractivity(hwnd, false);
        }

        if (host.recorder.IsRecording())
        {
            double dur = host.recorder.GetDurationSeconds();
            app.SetRecordingTime(dur);

            int m = (int)(dur / 60.0);
            int s = (int)(dur) % 60;
            wchar_t tip[128];
            if (host.recorder.IsPaused())
            {
                swprintf_s(tip, L"AmberPlay - Paused (%02d:%02d)", m, s);
                UpdateTrayState(hwnd, TrayState::Paused, tip);
            }
            else
            {
                swprintf_s(tip, L"AmberPlay - Recording (%02d:%02d)", m, s);
                UpdateTrayState(hwnd, TrayState::Recording, tip);
            }
        }
        else if (host.recorder.IsReplayBufferActive())
        {
            UpdateTrayState(hwnd, TrayState::Idle, L"AmberPlay - Instant Replay Active (Alt+Z)");
        }
        else
        {
            UpdateTrayState(hwnd, TrayState::Idle, L"AmberPlay (Alt+Z)");
        }

        double t = (double)std::chrono::duration_cast<std::chrono::milliseconds>(
                       std::chrono::steady_clock::now().time_since_epoch()).count() / 1000.0;
        app.Render((float)t);

        // draw
        ImGui::Render();
        float clearColour[4] = { 0.0f, 0.0f, 0.0f, 0.0f }; // 100% transparent in fullscreen overlay mode
        if (!g_Fullscreen)
        {
            clearColour[0] = 0.055f; clearColour[1] = 0.067f; clearColour[2] = 0.086f; clearColour[3] = 1.0f; // #0e1116
        }
        g_pd3dDeviceContext->OMSetRenderTargets(1, &g_mainRenderTargetView, nullptr);
        g_pd3dDeviceContext->ClearRenderTargetView(g_mainRenderTargetView, clearColour);
        ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());

        // Strong idle/hidden power/FPS reduction:
        // Present once when entering hidden state, trim working set once on full idle, and skip D3D11/Present while nothing changes.
        g_pSwapChain->Present(1, 0); // vsync

        if (completelyIdle)
        {
            if (!s_wasCompletelyIdle)
            {
                // One-shot working-set trim when returning to hidden idle state
                SetProcessWorkingSetSize(GetCurrentProcess(), (SIZE_T)-1, (SIZE_T)-1);
            }
            MsgWaitForMultipleObjects(0, nullptr, FALSE, 100, QS_ALLINPUT);
        }
        else if (canSkipRender)
        {
            MsgWaitForMultipleObjects(0, nullptr, FALSE, 16, QS_ALLINPUT);
        }
        s_wasCompletelyIdle = completelyIdle;
        s_wasHiddenSkip = canSkipRender;
    }

    UnregisterAppHotkeys(hwnd);
    RemoveTray();
    g_pHost = nullptr;
    g_pApp = nullptr;

    host.ShutdownBackend();

    if (g_camSrv) { g_camSrv->Release(); g_camSrv = nullptr; }
    if (g_camTex) { g_camTex->Release(); g_camTex = nullptr; }

    ov::GalleryMediaManager::ClearCache();

    ImGui_ImplDX11_Shutdown();
    ImGui_ImplWin32_Shutdown();
    ImGui::DestroyContext();

    CleanupDeviceD3D();
    ::DestroyWindow(hwnd);
    ::UnregisterClassW(wc.lpszClassName, wc.hInstance);
    CoUninitialize();
    if (hSingleMutex) CloseHandle(hSingleMutex);
    return 0;
}
