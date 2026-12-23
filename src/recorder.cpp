#include "recorder.h"
#include <windows.h>
#include <timeapi.h>
#include <iostream>
#include <filesystem>
#include <ctime>
#include <iomanip>
#include <sstream>

namespace gsr {

Recorder::Recorder() = default;

Recorder::~Recorder() {
    Destroy();
}

static std::string WideToUtf8Recorder(const std::wstring& w);

static const char* ContainerExtension(ContainerFormat container) {
    switch (container) {
    case ContainerFormat::MKV:    return ".mkv";
    case ContainerFormat::MOV:    return ".mov";
    case ContainerFormat::WebM:   return ".webm";
    case ContainerFormat::MPEGTS: return ".ts";
    case ContainerFormat::MP4:
    default:                      return ".mp4";
    }
}

static int AudioBitrateForCodec(AudioCodec codec) {
    switch (codec) {
    case AudioCodec::Opus: return 160000;
    case AudioCodec::MP3:  return 192000;
    case AudioCodec::AAC:
    default:               return 192000;
    }
}

static HMONITOR ResolveMonitorHandle(int monitorIndex) {
    if (monitorIndex >= 0) {
        auto displays = DxgiCapture::EnumerateDisplays();
        if (monitorIndex < (int)displays.size()) {
            std::wstring targetName = displays[monitorIndex].deviceName;
            struct SearchCtx { std::wstring name; HMONITOR found = nullptr; } ctx{ targetName, nullptr };
            EnumDisplayMonitors(nullptr, nullptr, [](HMONITOR hMon, HDC, LPRECT, LPARAM lp) -> BOOL {
                auto* c = reinterpret_cast<SearchCtx*>(lp);
                MONITORINFOEXW mi{};
                mi.cbSize = sizeof(mi);
                if (GetMonitorInfoW(hMon, &mi) && _wcsicmp(mi.szDevice, c->name.c_str()) == 0) {
                    c->found = hMon;
                    return FALSE;
                }
                return TRUE;
            }, reinterpret_cast<LPARAM>(&ctx));
            if (ctx.found) return ctx.found;
        }
    }
    return MonitorFromPoint(POINT{ 0, 0 }, MONITOR_DEFAULTTOPRIMARY);
}

static std::string GenerateDefaultFilename(const std::string& dir, ContainerFormat container) {
    std::string baseDir = dir;
    if (baseDir.empty()) {
        wchar_t userProfile[MAX_PATH] = L"";
        GetEnvironmentVariableW(L"USERPROFILE", userProfile, MAX_PATH);
        baseDir = WideToUtf8Recorder(userProfile) + "\\Videos\\AmberPlay";
    }

    std::error_code ec;
    std::filesystem::create_directories(std::filesystem::u8path(baseDir), ec);

    auto now = std::chrono::system_clock::now();
    std::time_t nowTime = std::chrono::system_clock::to_time_t(now);
    std::tm tmNow{};
    localtime_s(&tmNow, &nowTime);

    std::ostringstream ss;
    ss << baseDir << "\\Capture_"
       << std::put_time(&tmNow, "%Y-%m-%d_%H-%M-%S")
       << ContainerExtension(container);

    return ss.str();
}

static std::string GenerateDefaultReplayFilename(const std::string& dir, ContainerFormat container) {
    std::string baseDir = dir;
    if (baseDir.empty()) {
        wchar_t userProfile[MAX_PATH] = L"";
        GetEnvironmentVariableW(L"USERPROFILE", userProfile, MAX_PATH);
        baseDir = WideToUtf8Recorder(userProfile) + "\\Videos\\AmberPlay";
    }

    std::error_code ec;
    std::filesystem::create_directories(std::filesystem::u8path(baseDir), ec);

    auto now = std::chrono::system_clock::now();
    std::time_t nowTime = std::chrono::system_clock::to_time_t(now);
    std::tm tmNow{};
    localtime_s(&tmNow, &nowTime);

    std::ostringstream ss;
    ss << baseDir << "\\Replay_"
       << std::put_time(&tmNow, "%Y-%m-%d_%H-%M-%S")
       << ContainerExtension(container);

    return ss.str();
}

static std::string WideToUtf8Recorder(const std::wstring& w) {
    if (w.empty()) return {};
    int len = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    if (len <= 0) return {};
    std::string out(len, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), &out[0], len, nullptr, nullptr);
    return out;
}

static std::vector<std::string> BuildTrackNames(const RecorderSettings& settings) {
    std::vector<std::string> names;
    if (!settings.audioTracks.empty()) {
        size_t n = std::min(settings.audioTracks.size(), (size_t)MAX_AUDIO_TRACKS);
        names.reserve(n);
        for (size_t i = 0; i < n; ++i) {
            std::string label = WideToUtf8Recorder(settings.audioTracks[i].label);
            if (label.empty()) {
                if (settings.audioTracks[i].kind == AudioSourceKind::Desktop) label = "System Audio";
                else if (settings.audioTracks[i].kind == AudioSourceKind::Microphone) label = "Microphone";
                else label = WideToUtf8Recorder(settings.audioTracks[i].processName);
            }
            if (label.empty()) label = "Track " + std::to_string(i + 1);
            names.push_back(std::move(label));
        }
    } else {
        names.push_back(settings.captureMic ? "Stereo Mix" : "System Audio");
    }
    return names;
}

bool Recorder::Start(const RecorderSettings& settings, const std::string& filename) {
    if (m_isRecording) return false;

    m_settings = settings;
    m_currentFile = filename.empty() ? GenerateDefaultFilename(settings.outputDirectory, settings.container) : filename;

    std::cout << "[Recorder] Initializing Capture Pipeline for: " << m_currentFile << std::endl;

    // Reset previous capture sessions to release any active DWM yellow borders or hooks
    m_wgcCapture.Destroy();
    m_capture.Destroy();

    ID3D11Device* dev = nullptr;
    ID3D11DeviceContext* ctx = nullptr;
    int capW = 0, capH = 0, capFps = 60;

    // 1. Initialize Screen or Window Capture
    bool useWgcWindow = (m_settings.source == CaptureSource::Window && m_settings.targetWindow != nullptr);
    bool useWgcDisplay = (m_settings.source == CaptureSource::DisplayWgc);
    if (useWgcWindow) {
        m_wgcCapture.SetPreferredAdapterVendor((int)m_settings.backend);
        m_wgcCapture.SetBorderRequired(false);
        m_wgcCapture.SetCaptureCursor(m_settings.captureCursor);
        if (!m_wgcCapture.InitForWindow(m_settings.targetWindow)) {
            m_lastError = "Failed to initialize WGC Window Capture";
            std::cerr << "[-] [Recorder] " << m_lastError << std::endl;
            return false;
        }
        dev = m_wgcCapture.GetDevice();
        ctx = m_wgcCapture.GetContext();
        capW = m_wgcCapture.GetWidth();
        capH = m_wgcCapture.GetHeight();
        capFps = m_settings.fps > 0 ? m_settings.fps : 60;
    } else if (useWgcDisplay) {
        m_wgcCapture.SetPreferredAdapterVendor((int)m_settings.backend);
        m_wgcCapture.SetBorderRequired(false);
        m_wgcCapture.SetCaptureCursor(m_settings.captureCursor);
        HMONITOR hMon = ResolveMonitorHandle(m_settings.monitorIndex);
        if (!m_wgcCapture.InitForMonitor(hMon)) {
            std::cout << "[Recorder] Note: WGC Display unavailable; falling back to DXGI Desktop Duplication..." << std::endl;
            if (!m_capture.Init(m_settings.monitorIndex)) {
                m_lastError = "Display capture failed: WGC and DXGI fallback (" + m_capture.GetInitError() + ")";
                std::cerr << "[-] [Recorder] " << m_lastError << std::endl;
                return false;
            }
            m_capture.SetCaptureCursor(m_settings.captureCursor);
            dev = m_capture.GetDevice();
            ctx = m_capture.GetContext();
            capW = m_capture.GetWidth();
            capH = m_capture.GetHeight();
            capFps = m_settings.fps > 0 ? m_settings.fps : m_capture.GetRefreshRate();
        } else {
            dev = m_wgcCapture.GetDevice();
            ctx = m_wgcCapture.GetContext();
            capW = m_wgcCapture.GetWidth();
            capH = m_wgcCapture.GetHeight();
            capFps = m_settings.fps > 0 ? m_settings.fps : 60;
        }
    } else {
        if (!m_capture.Init(m_settings.monitorIndex)) {
            std::cout << "[Recorder] Note: DXGI Desktop Duplication unavailable (" << m_capture.GetInitError()
                      << "). Falling back to Windows.Graphics.Capture Display engine..." << std::endl;
            m_wgcCapture.SetPreferredAdapterVendor((int)m_settings.backend);
            m_wgcCapture.SetBorderRequired(false);
            m_wgcCapture.SetCaptureCursor(m_settings.captureCursor);
            if (!m_wgcCapture.InitForMonitor(ResolveMonitorHandle(m_settings.monitorIndex))) {
                m_lastError = "Display capture failed: DXGI (" + m_capture.GetInitError() + ") and WGC fallback";
                std::cerr << "[-] [Recorder] " << m_lastError << std::endl;
                return false;
            }
            dev = m_wgcCapture.GetDevice();
            ctx = m_wgcCapture.GetContext();
            capW = m_wgcCapture.GetWidth();
            capH = m_wgcCapture.GetHeight();
            capFps = m_settings.fps > 0 ? m_settings.fps : 60;
        } else {
            m_capture.SetCaptureCursor(m_settings.captureCursor);
            dev = m_capture.GetDevice();
            ctx = m_capture.GetContext();
            capW = m_capture.GetWidth();
            capH = m_capture.GetHeight();
            capFps = m_settings.fps > 0 ? m_settings.fps : m_capture.GetRefreshRate();
        }
    }

    // Ensure width and height are even numbers (required by hardware video encoders and NV12)
    int outW = (m_settings.width > 0) ? m_settings.width : capW;
    int outH = (m_settings.height > 0) ? m_settings.height : capH;
    outW = std::max(2, (outW / 2) * 2);
    outH = std::max(2, (outH / 2) * 2);

    // 2. Initialize GPU NV12 Color Converter (supports scaling if outW/outH != capW/capH)
    if (!m_converter.Init(dev, ctx, outW, outH, ColorFormat::NV12, m_settings.colorRange)) {
        m_lastError = "Failed to initialize GPU Color Converter";
        std::cerr << "[-] [Recorder] " << m_lastError << std::endl;
        return false;
    }

    // 3. Initialize Hardware Video Encoder
    VideoEncoderConfig vConfig{};
    vConfig.width = outW;
    vConfig.height = outH;
    vConfig.fps = capFps;
    vConfig.bitrateMbps = m_settings.bitrateMbps;
    vConfig.codec = m_settings.codec;
    vConfig.rateControl = m_settings.rateControl;
    vConfig.qp = (m_settings.qp > 0) ? m_settings.qp : 23;
    vConfig.colorRange = m_settings.colorRange;
    vConfig.backend = m_settings.backend;
    vConfig.preset = "speed";

    if (!m_videoEncoder.Init(dev, ctx, vConfig)) {
        m_lastError = "Failed to initialize Video Encoder";
        std::cerr << "[-] [Recorder] " << m_lastError << std::endl;
        return false;
    }

    // 4. Initialize Audio Pipeline if enabled
    std::vector<AVCodecContext*> audioCtxs;
    std::vector<std::string> trackNames;
    if (m_settings.captureAudio) {
        bool audioReady = false;
        if (!m_settings.audioTracks.empty()) {
            audioReady = m_wasapi.Init(m_settings.audioTracks);
        } else {
            audioReady = m_wasapi.Init(true, m_settings.captureMic);
        }
        if (audioReady) {
            trackNames = BuildTrackNames(m_settings);
            int numTracks = (int)trackNames.size();

            m_audioEncoders.clear();
            m_audioEncoders.reserve(numTracks);

            AudioEncoderConfig aConfig{};
            aConfig.sampleRate = 48000;
            aConfig.channels = 2;
            aConfig.codec = m_settings.audioCodec;
            aConfig.bitrateBps = AudioBitrateForCodec(m_settings.audioCodec);

            for (int i = 0; i < numTracks; ++i) {
                auto enc = std::make_unique<AudioEncoder>();
                if (enc->Init(aConfig)) {
                    audioCtxs.push_back(enc->GetCodecContext());
                    int trackIdx = i;
                    enc->SetPacketCallback([this, trackIdx](AVPacket* pkt) {
                        std::lock_guard<std::mutex> lock(m_segmentMutex);
                        int64_t relPts = pkt->pts - m_segmentAudioBasePtsRef;
                        if (relPts < 0) return; // Drop pre-boundary audio packet from previous segment
                        pkt->pts = relPts;
                        pkt->dts = relPts;
                        m_muxer.WriteAudioPacket(pkt, trackIdx);
                    });
                    m_audioEncoders.push_back(std::move(enc));
                } else {
                    std::cerr << "[-] [Recorder] Failed to initialize Audio Encoder track " << i << std::endl;
                }
            }

            m_wasapi.SetMultiTrackCallback([this](int trackIdx, const float* const* planar, int numSamples, int64_t pts) {
                if (trackIdx >= 0 && trackIdx < (int)m_audioEncoders.size()) {
                    m_audioEncoders[trackIdx]->PushSamples(planar, numSamples, pts);
                }
            });
        }
    }

    // Store segment metadata
    m_baseSegmentFile = m_currentFile;
    m_trackNames = trackNames;
    m_audioCtxs = audioCtxs;
    m_segmentIndex = 1;
    m_rotatePending.store(false);
    m_segmentVideoBasePts = 0;
    m_segmentAudioBasePtsRef = 0;

    // 5. Initialize MP4 / MKV Muxer
    if (!m_muxer.Init(m_currentFile, m_videoEncoder.GetCodecContext(), audioCtxs, m_settings.container, trackNames)) {
        m_lastError = "Failed to initialize Muxer";
        std::cerr << "[-] [Recorder] Failed to initialize Muxer for: " << m_currentFile << std::endl;
        return false;
    }

    // Pipe Video Encoder packets -> Muxer (with clean keyframe segment rotation support)
    m_videoEncoder.SetPacketCallback([this](AVPacket* pkt) {
        std::lock_guard<std::mutex> lock(m_segmentMutex);
        if (m_rotatePending.load() && (pkt->flags & AV_PKT_FLAG_KEY)) {
            if (RotateSegmentLocked(pkt->pts)) {
                m_rotatePending.store(false);
            }
        }
        pkt->pts -= m_segmentVideoBasePts;
        pkt->dts -= m_segmentVideoBasePts;
        if (pkt->dts > pkt->pts) pkt->dts = pkt->pts;
        m_muxer.WriteVideoPacket(pkt);
    });

    // 6. Start Audio and Video Threads
    m_videoFramesCaptured = 0;
    m_pausedTotalUs.store(0);
    m_isPaused.store(false);
    m_wasapi.SetPaused(false);
    m_isRecording = true;
    m_startTime = std::chrono::high_resolution_clock::now();
    m_segmentStartTime = m_startTime;

    timeBeginPeriod(1);

    if (m_settings.captureAudio) {
        m_wasapi.Start();
    }

    m_videoThread = std::thread(&Recorder::VideoCaptureLoop, this);
    std::cout << "[+] [Recorder] Live recording started successfully!" << std::endl;
    return true;
}

bool Recorder::RotateSegmentLocked(int64_t keyframePts) {
    m_muxer.Finalize();
    m_segmentIndex++;

    std::filesystem::path baseP(m_baseSegmentFile);
    std::string nextPath = (baseP.parent_path() / (baseP.stem().string() + "_part" + std::to_string(m_segmentIndex) + baseP.extension().string())).string();

    if (!m_muxer.Init(nextPath, m_videoEncoder.GetCodecContext(), m_audioCtxs, m_settings.container, m_trackNames)) {
        std::cerr << "[-] [Recorder] Failed to open new segment: " << nextPath << std::endl;
        return false;
    }

    m_currentFile = nextPath;
    m_segmentVideoBasePts = keyframePts;
    int targetFps = m_settings.fps > 0 ? m_settings.fps : 60;
    m_segmentAudioBasePtsRef = (int64_t)((double)keyframePts * 48000.0 / (double)targetFps);
    m_segmentStartTime = std::chrono::high_resolution_clock::now();
    std::cout << "[+] [Recorder] Auto-segment rotated to: " << nextPath << std::endl;
    return true;
}

void Recorder::VideoCaptureLoop() {
    int targetFps = m_settings.fps > 0 ? m_settings.fps : 60;
    int64_t frameIntervalUs = 1000000 / targetFps;
    uint32_t acquireTimeoutMs = (targetFps >= 120) ? 2 : 5;

    int64_t lastVideoPts = -1;
    bool hasConvertedFrame = false;

    // High-resolution waitable timer (Windows 10 1803+) avoids CPU busy-spin tail waits
    HANDLE hTimer = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);

    while (m_isRecording.load() || m_isReplayBuffer.load()) {
        if (m_isPaused.load()) {
            std::this_thread::sleep_for(std::chrono::milliseconds(16));
            continue;
        }

        auto frameStart = std::chrono::high_resolution_clock::now();

        // Check auto-segment thresholds during live recording
        if (m_isRecording.load() && !m_rotatePending.load()) {
            bool shouldRotate = false;
            if (m_settings.segmentMode == 1 && m_settings.segmentMaxSeconds > 0) {
                double segSec = std::chrono::duration<double>(frameStart - m_segmentStartTime).count();
                if (segSec >= (double)m_settings.segmentMaxSeconds) shouldRotate = true;
            } else if (m_settings.segmentMode == 2 && m_settings.segmentMaxBytes > 0) {
                if (m_muxer.GetTotalBytesWritten() >= m_settings.segmentMaxBytes) shouldRotate = true;
            }
            if (shouldRotate) {
                m_rotatePending.store(true);
                m_videoEncoder.RequestKeyFrame();
            }
        }

        // 0. Sync latest webcam PiP frame onto GPU converter if active
        {
            std::lock_guard<std::mutex> lock(m_pipMutex);
            if (!m_pipActive) {
                m_converter.ClearWebcamPip();
            } else if (m_pipDirty && !m_pipRgba.empty()) {
                m_converter.SetWebcamPipFrame(m_pipRgba.data(), m_pipW, m_pipH);
                m_pipDirty = false;
            }
        }

        // 1. Acquire frame from GPU and only run color conversion when a new frame arrives
        //    (reuses the previously converted NV12 surface on Timeout to save GPU load while maintaining CFR).
        if (m_wgcCapture.IsCapturing()) {
            CaptureStatus status = m_wgcCapture.AcquireFrame(acquireTimeoutMs);
            if (status == CaptureStatus::Ok && m_wgcCapture.GetTexture()) {
                if (m_converter.Convert(m_wgcCapture.GetTexture())) {
                    hasConvertedFrame = true;
                }
            }
        } else {
            CaptureStatus status = m_capture.AcquireFrame(acquireTimeoutMs);
            if (status == CaptureStatus::Ok && m_capture.GetTexture()) {
                if (m_converter.Convert(m_capture.GetTexture())) {
                    hasConvertedFrame = true;
                }
            }
        }

        // Fulfill any pending screenshot directly from our active GPU output texture (avoids DXGI contention)
        {
            std::lock_guard<std::mutex> slock(m_shotMutex);
            if (m_shotPending) {
                m_shotSuccess = m_converter.SaveOutputToPng(m_shotPath.c_str());
                m_shotPending = false;
                if (m_shotDoneEvent) SetEvent(m_shotDoneEvent);
            }
        }

        // 2. Encode NV12 surface at steady target FPS once we have a valid converted frame
        if (hasConvertedFrame && m_converter.GetOutputTexture()) {
            auto now = std::chrono::high_resolution_clock::now();
            int64_t totalElapsedUs = std::chrono::duration_cast<std::chrono::microseconds>(now - m_startTime).count();
            int64_t activeUs = std::max<int64_t>(0, totalElapsedUs - m_pausedTotalUs.load());
            double elapsedSec = (double)activeUs / 1000000.0;
            int64_t videoPts = (int64_t)(elapsedSec * targetFps);
            if (videoPts <= lastVideoPts) {
                videoPts = lastVideoPts + 1;
            }
            lastVideoPts = videoPts;

            m_videoEncoder.EncodeFrame(m_converter.GetOutputTexture(), videoPts);
            m_videoFramesCaptured++;
        }

        // 3. Sleep accurately using high-res waitable timer (no spin-wait!)
        auto frameEnd = std::chrono::high_resolution_clock::now();
        int64_t elapsedUs = std::chrono::duration_cast<std::chrono::microseconds>(frameEnd - frameStart).count();
        int64_t sleepUs = frameIntervalUs - elapsedUs;

        if (sleepUs > 200) {
            if (hTimer) {
                LARGE_INTEGER due{};
                due.QuadPart = -(sleepUs * 10); // negative = relative time in 100ns units
                if (SetWaitableTimer(hTimer, &due, 0, nullptr, nullptr, FALSE)) {
                    WaitForSingleObject(hTimer, 100);
                } else {
                    std::this_thread::sleep_for(std::chrono::microseconds(sleepUs));
                }
            } else {
                std::this_thread::sleep_for(std::chrono::microseconds(sleepUs));
            }
        }
    }

    if (hTimer) CloseHandle(hTimer);
}

bool Recorder::Pause() {
    if (!m_isRecording.load() || m_isPaused.load()) return false;
    m_pauseStart = std::chrono::high_resolution_clock::now();
    m_isPaused.store(true);
    m_wasapi.SetPaused(true);
    std::cout << "[Recorder] Recording paused." << std::endl;
    return true;
}

bool Recorder::Resume() {
    if (!m_isRecording.load() || !m_isPaused.load()) return false;
    auto now = std::chrono::high_resolution_clock::now();
    int64_t pausedUs = std::chrono::duration_cast<std::chrono::microseconds>(now - m_pauseStart).count();
    if (pausedUs > 0) m_pausedTotalUs.fetch_add(pausedUs);
    m_isPaused.store(false);
    m_wasapi.SetPaused(false);
    std::cout << "[Recorder] Recording resumed." << std::endl;
    return true;
}

bool Recorder::Stop() {
    if (!m_isRecording.load()) return false;

    std::cout << "[Recorder] Stopping recording and finalizing file..." << std::endl;
    m_isPaused.store(false);
    m_wasapi.SetPaused(false);
    m_isRecording = false;

    if (m_videoThread.joinable()) {
        m_videoThread.join();
    }

    timeEndPeriod(1);

    // Stop audio capture and flush encoder
    if (m_settings.captureAudio) {
        m_wasapi.Stop();
        for (auto& enc : m_audioEncoders) {
            if (enc) enc->Flush();
        }
    }

    // Flush video encoder
    m_videoEncoder.Flush();

    // Finalize MP4 / MKV container
    m_muxer.Finalize();

    // Release capture sessions so yellow borders and desktop duplication hooks are cleanly closed
    if (!m_isReplayBuffer.load()) {
        m_wgcCapture.Destroy();
        m_capture.Destroy();
    }

    std::cout << "[+] [Recorder] Recording finalized: " << m_currentFile << std::endl;
    return true;
}

bool Recorder::StartReplayBuffer(const RecorderSettings& settings, int replayBufferSeconds) {
    if (m_isRecording.load() || m_isReplayBuffer.load()) return false;

    m_settings = settings;
    std::cout << "[Recorder] Starting Instant Replay Buffer (" << replayBufferSeconds << "s max capacity)..." << std::endl;

    // Reset previous capture sessions to release any active DWM yellow borders or hooks
    m_wgcCapture.Destroy();
    m_capture.Destroy();

    ID3D11Device* dev = nullptr;
    ID3D11DeviceContext* ctx = nullptr;
    int capW = 0, capH = 0, capFps = 60;

    // 1. Initialize Screen or Window Capture
    bool useWgcWindow = (m_settings.source == CaptureSource::Window && m_settings.targetWindow != nullptr);
    bool useWgcDisplay = (m_settings.source == CaptureSource::DisplayWgc);
    if (useWgcWindow) {
        m_wgcCapture.SetPreferredAdapterVendor((int)m_settings.backend);
        m_wgcCapture.SetBorderRequired(false);
        m_wgcCapture.SetCaptureCursor(m_settings.captureCursor);
        if (!m_wgcCapture.InitForWindow(m_settings.targetWindow)) {
            m_lastError = "Failed to initialize WGC Window Capture for Replay Buffer";
            std::cerr << "[-] [Recorder] " << m_lastError << std::endl;
            return false;
        }
        dev = m_wgcCapture.GetDevice();
        ctx = m_wgcCapture.GetContext();
        capW = m_wgcCapture.GetWidth();
        capH = m_wgcCapture.GetHeight();
        capFps = m_settings.fps > 0 ? m_settings.fps : 60;
    } else if (useWgcDisplay) {
        m_wgcCapture.SetPreferredAdapterVendor((int)m_settings.backend);
        m_wgcCapture.SetBorderRequired(false);
        m_wgcCapture.SetCaptureCursor(m_settings.captureCursor);
        if (!m_wgcCapture.InitForMonitor(ResolveMonitorHandle(m_settings.monitorIndex))) {
            std::cout << "[Recorder] Note: WGC Display unavailable for Replay Buffer; falling back to DXGI..." << std::endl;
            if (!m_capture.Init(m_settings.monitorIndex)) {
                m_lastError = "Display capture failed: WGC and DXGI fallback (" + m_capture.GetInitError() + ")";
                std::cerr << "[-] [Recorder] " << m_lastError << std::endl;
                return false;
            }
            m_capture.SetCaptureCursor(m_settings.captureCursor);
            dev = m_capture.GetDevice();
            ctx = m_capture.GetContext();
            capW = m_capture.GetWidth();
            capH = m_capture.GetHeight();
            capFps = m_settings.fps > 0 ? m_settings.fps : m_capture.GetRefreshRate();
        } else {
            dev = m_wgcCapture.GetDevice();
            ctx = m_wgcCapture.GetContext();
            capW = m_wgcCapture.GetWidth();
            capH = m_wgcCapture.GetHeight();
            capFps = m_settings.fps > 0 ? m_settings.fps : 60;
        }
    } else {
        if (!m_capture.Init(m_settings.monitorIndex)) {
            std::cout << "[Recorder] Note: DXGI Desktop Duplication unavailable (" << m_capture.GetInitError()
                      << "). Falling back to Windows.Graphics.Capture Display engine for Replay Buffer..." << std::endl;
            m_wgcCapture.SetPreferredAdapterVendor((int)m_settings.backend);
            m_wgcCapture.SetBorderRequired(false);
            m_wgcCapture.SetCaptureCursor(m_settings.captureCursor);
            if (!m_wgcCapture.InitForMonitor(ResolveMonitorHandle(m_settings.monitorIndex))) {
                m_lastError = "Display capture failed: DXGI (" + m_capture.GetInitError() + ") and WGC fallback";
                std::cerr << "[-] [Recorder] " << m_lastError << std::endl;
                return false;
            }
            dev = m_wgcCapture.GetDevice();
            ctx = m_wgcCapture.GetContext();
            capW = m_wgcCapture.GetWidth();
            capH = m_wgcCapture.GetHeight();
            capFps = m_settings.fps > 0 ? m_settings.fps : 60;
        } else {
            m_capture.SetCaptureCursor(m_settings.captureCursor);
            dev = m_capture.GetDevice();
            ctx = m_capture.GetContext();
            capW = m_capture.GetWidth();
            capH = m_capture.GetHeight();
            capFps = m_settings.fps > 0 ? m_settings.fps : m_capture.GetRefreshRate();
        }
    }

    // Ensure width and height are even numbers (required by hardware video encoders and NV12)
    int outW = (m_settings.width > 0) ? m_settings.width : capW;
    int outH = (m_settings.height > 0) ? m_settings.height : capH;
    outW = std::max(2, (outW / 2) * 2);
    outH = std::max(2, (outH / 2) * 2);

    // 2. Initialize GPU NV12 Color Converter (supports scaling if outW/outH != capW/capH)
    if (!m_converter.Init(dev, ctx, outW, outH, ColorFormat::NV12, m_settings.colorRange)) {
        std::cerr << "[-] [Recorder] Failed to initialize GPU Color Converter for Replay Buffer." << std::endl;
        return false;
    }

    // 3. Initialize Hardware Video Encoder
    VideoEncoderConfig vConfig{};
    vConfig.width = outW;
    vConfig.height = outH;
    vConfig.fps = capFps;
    vConfig.bitrateMbps = m_settings.bitrateMbps;
    vConfig.codec = m_settings.codec;
    vConfig.rateControl = m_settings.rateControl;
    vConfig.qp = (m_settings.qp > 0) ? m_settings.qp : 23;
    vConfig.colorRange = m_settings.colorRange;
    vConfig.backend = m_settings.backend;
    vConfig.preset = "speed";

    if (!m_videoEncoder.Init(dev, ctx, vConfig)) {
        std::cerr << "[-] [Recorder] Failed to initialize Video Encoder for Replay Buffer." << std::endl;
        return false;
    }

    // 4. Initialize Replay Buffer Engine
    if (!m_replayEngine.Init(replayBufferSeconds)) {
        std::cerr << "[-] [Recorder] Failed to initialize Replay Buffer Engine." << std::endl;
        return false;
    }

    // Pipe Video Encoder packets -> Replay Buffer
    m_videoEncoder.SetPacketCallback([this](AVPacket* pkt) {
        double ts = GetDurationSeconds();
        m_replayEngine.PushVideoPacket(pkt, ts);
    });

    // 5. Initialize Audio Pipeline if enabled
    if (m_settings.captureAudio) {
        bool audioReady = false;
        if (!m_settings.audioTracks.empty()) {
            audioReady = m_wasapi.Init(m_settings.audioTracks);
        } else {
            audioReady = m_wasapi.Init(true, m_settings.captureMic);
        }
        if (audioReady) {
            std::vector<std::string> trackNames = BuildTrackNames(m_settings);
            int numTracks = (int)trackNames.size();

            m_audioEncoders.clear();
            m_audioEncoders.reserve(numTracks);

            AudioEncoderConfig aConfig{};
            aConfig.sampleRate = 48000;
            aConfig.channels = 2;
            aConfig.codec = m_settings.audioCodec;
            aConfig.bitrateBps = AudioBitrateForCodec(m_settings.audioCodec);

            for (int i = 0; i < numTracks; ++i) {
                auto enc = std::make_unique<AudioEncoder>();
                if (enc->Init(aConfig)) {
                    int trackIdx = i;
                    enc->SetPacketCallback([this, trackIdx](AVPacket* pkt) {
                        double ts = GetDurationSeconds();
                        m_replayEngine.PushAudioPacket(pkt, ts, trackIdx);
                    });
                    m_audioEncoders.push_back(std::move(enc));
                }
            }

            m_wasapi.SetMultiTrackCallback([this](int trackIdx, const float* const* planar, int numSamples, int64_t pts) {
                if (trackIdx >= 0 && trackIdx < (int)m_audioEncoders.size()) {
                    m_audioEncoders[trackIdx]->PushSamples(planar, numSamples, pts);
                }
            });
        }
    }

    // 6. Start Audio and Video Threads
    m_videoFramesCaptured = 0;
    m_isReplayBuffer = true;
    m_startTime = std::chrono::high_resolution_clock::now();

    timeBeginPeriod(1);

    if (m_settings.captureAudio) {
        m_wasapi.Start();
    }

    m_videoThread = std::thread(&Recorder::VideoCaptureLoop, this);
    std::cout << "[+] [Recorder] Instant Replay Buffer running in RAM successfully!" << std::endl;
    return true;
}

bool Recorder::StopReplayBuffer() {
    if (!m_isReplayBuffer.load()) return false;

    std::cout << "[Recorder] Stopping Instant Replay Buffer..." << std::endl;
    m_isReplayBuffer = false;

    if (m_videoThread.joinable()) {
        m_videoThread.join();
    }

    timeEndPeriod(1);

    if (m_settings.captureAudio) {
        m_wasapi.Stop();
        for (auto& enc : m_audioEncoders) {
            if (enc) enc->Flush();
        }
    }

    m_videoEncoder.Flush();
    // Wait for any in-flight async replay save threads BEFORE releasing buffers/encoders!
    m_replayEngine.WaitForPendingSaves();
    m_replayEngine.Clear();

    // Release capture sessions so yellow borders and desktop duplication hooks are cleanly closed
    if (!m_isRecording.load()) {
        m_wgcCapture.Destroy();
        m_capture.Destroy();
    }

    std::cout << "[+] [Recorder] Instant Replay Buffer stopped." << std::endl;
    return true;
}

bool Recorder::SaveInstantReplay(int seconds, const std::string& filename,
                                 std::function<void(const SavedReplayInfo&)> onSaved) {
    if (!m_isReplayBuffer.load()) {
        std::cerr << "[-] [Recorder] Cannot save replay: Replay Buffer is not active!" << std::endl;
        return false;
    }

    std::string targetFile = filename.empty() ? GenerateDefaultReplayFilename(m_settings.outputDirectory, m_settings.container) : filename;
    std::cout << "[Recorder] Triggering SaveInstantReplay (" << (seconds > 0 ? std::to_string(seconds) + "s" : "all")
              << ") -> " << targetFile << std::endl;

    std::vector<AVCodecContext*> audioCtxs;
    std::vector<std::string> trackNames;
    if (m_settings.captureAudio) {
        for (auto& enc : m_audioEncoders) {
            if (enc && enc->GetCodecContext()) {
                audioCtxs.push_back(enc->GetCodecContext());
            }
        }
        trackNames = BuildTrackNames(m_settings);
    }

    return m_replayEngine.SaveReplayAsync(targetFile, seconds,
                                         m_videoEncoder.GetCodecContext(),
                                         audioCtxs,
                                         onSaved,
                                         trackNames,
                                         m_settings.tempDirectory);
}

double Recorder::GetDurationSeconds() const {
    if (!m_isRecording.load() && !m_isReplayBuffer.load()) return 0.0;
    auto ref = m_isPaused.load() ? m_pauseStart : std::chrono::high_resolution_clock::now();
    int64_t elapsedUs = std::chrono::duration_cast<std::chrono::microseconds>(ref - m_startTime).count();
    int64_t activeUs = std::max<int64_t>(0, elapsedUs - m_pausedTotalUs.load());
    return (double)activeUs / 1000000.0;
}

double Recorder::GetReplayBufferDuration() const {
    if (!m_isReplayBuffer.load()) return 0.0;
    return m_replayEngine.GetCurrentBufferDuration();
}

size_t Recorder::GetReplayBufferMemoryBytes() const {
    if (!m_isReplayBuffer.load()) return 0;
    return m_replayEngine.GetTotalMemoryUsageBytes();
}

RecorderStats Recorder::GetStats() const {
    RecorderStats stats{};
    stats.durationSeconds = GetDurationSeconds();
    stats.videoFramesEncoded = m_videoEncoder.GetTotalFramesEncoded();
    int64_t totalAudioPackets = 0;
    for (const auto& enc : m_audioEncoders) {
        if (enc) totalAudioPackets += enc->GetTotalPacketsEncoded();
    }
    stats.audioPacketsEncoded = totalAudioPackets;
    stats.totalBytesWritten = m_muxer.GetTotalBytesWritten();
    if (stats.durationSeconds > 0.1) {
        stats.currentFps = (double)m_videoFramesCaptured.load() / stats.durationSeconds;
    }
    return stats;
}

void Recorder::SetCaptureCursor(bool capture) {
    m_settings.captureCursor = capture;
    m_capture.SetCaptureCursor(capture);
    m_wgcCapture.SetCaptureCursor(capture);
}

void Recorder::SetMicMuted(bool muted) {
    m_wasapi.SetMicMuted(muted);
}

void Recorder::SetTrackVolume(int trackIdx, float vol) {
    m_wasapi.SetTrackVolume(trackIdx, vol);
}

void Recorder::SetTrackMuted(int trackIdx, bool muted) {
    m_wasapi.SetTrackMuted(trackIdx, muted);
}

void Recorder::SetDesktopVolume(float vol) {
    m_wasapi.SetDesktopVolume(vol);
}

void Recorder::SetMicVolume(float vol) {
    m_wasapi.SetMicVolume(vol);
}

void Recorder::UpdateWebcamPipFrame(const uint8_t* rgba, int w, int h) {
    if (!rgba || w <= 0 || h <= 0) return;
    std::lock_guard<std::mutex> lock(m_pipMutex);
    m_pipRgba.assign(rgba, rgba + (size_t)w * h * 4);
    m_pipW = w;
    m_pipH = h;
    m_pipActive = true;
    m_pipDirty = true;
}

void Recorder::ClearWebcamPip() {
    std::lock_guard<std::mutex> lock(m_pipMutex);
    m_pipActive = false;
    m_pipDirty = false;
}

bool Recorder::CaptureActiveFrameToFile(const char* filepath, int format, int quality, bool copyToClipboard) {
    (void)format; (void)quality; (void)copyToClipboard;
    if (!filepath || !filepath[0]) return false;
    if (!m_isRecording.load() && !m_isReplayBuffer.load()) return false;
    if (m_isPaused.load()) return false;

    if (!m_shotDoneEvent) {
        m_shotDoneEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    }
    if (!m_shotDoneEvent) return false;
    ResetEvent(m_shotDoneEvent);

    {
        std::lock_guard<std::mutex> lock(m_shotMutex);
        m_shotPath = filepath;
        m_shotFormat = format;
        m_shotQuality = quality;
        m_shotClipboard = copyToClipboard;
        m_shotSuccess = false;
        m_shotPending = true;
    }

    DWORD res = WaitForSingleObject(m_shotDoneEvent, 500);
    if (res != WAIT_OBJECT_0) {
        std::lock_guard<std::mutex> lock(m_shotMutex);
        m_shotPending = false;
        return false;
    }
    std::lock_guard<std::mutex> lock(m_shotMutex);
    return m_shotSuccess;
}

void Recorder::Destroy() {
    Stop();
    StopReplayBuffer();
    if (m_shotDoneEvent) {
        CloseHandle(m_shotDoneEvent);
        m_shotDoneEvent = nullptr;
    }
    m_replayEngine.Destroy();
    m_muxer.Destroy();
    for (auto& enc : m_audioEncoders) {
        if (enc) enc->Destroy();
    }
    m_audioEncoders.clear();
    m_wasapi.Destroy();
    m_videoEncoder.Destroy();
    m_converter.Destroy();
    m_capture.Destroy();
    m_wgcCapture.Destroy();
}

} // namespace gsr

