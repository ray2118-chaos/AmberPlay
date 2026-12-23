#pragma once
#include "capture/dxgi_capture.h"
#include "capture/wgc_capture.h"
#include "color_conversion_d3d11.h"
#include "encoder/video_encoder.h"
#include "audio/wasapi_capture.h"
#include "encoder/audio_encoder.h"
#include "muxer/muxer.h"
#include "replay_buffer/replay_buffer_engine.h"
#include <string>
#include <atomic>
#include <thread>
#include <chrono>
#include <functional>

namespace gsr {

enum class CaptureSource {
    Display,    // DXGI Desktop Duplication (Entire Monitor, iGPU-bound)
    Window,     // Windows.Graphics.Capture (Specific HWND, prefers dGPU/NVENC)
    DisplayWgc  // Windows.Graphics.Capture (Entire Monitor, prefers dGPU/NVENC)
};

struct RecorderSettings {
    CaptureSource source = CaptureSource::Display;
    int monitorIndex = -1; // -1 = Primary display, 0..N = specific display from EnumerateDisplays()
    HWND targetWindow = nullptr;
    int width = 0;  // 0 = Native capture resolution
    int height = 0; // 0 = Native capture resolution
    int fps = 60; // 60 or 144
    int bitrateMbps = 50;
    VideoCodec codec = VideoCodec::HEVC;
    RateControl rateControl = RateControl::VBR;
    int qp = 23; // Used if rateControl == CQP
    EncoderBackend backend = EncoderBackend::Auto;
    bool captureCursor = true;
    bool captureAudio = true;
    bool captureMic = false; // Legacy fallback when audioTracks is empty
    std::vector<AudioTrackConfig> audioTracks; // Up to MAX_AUDIO_TRACKS (6)
    AudioCodec audioCodec = AudioCodec::AAC; // AAC vs Opus
    ContainerFormat container = ContainerFormat::MP4;
    ColorRange colorRange = ColorRange::Limited;
    int segmentMode = 0;          // 0 = Off, 1 = Time, 2 = Size
    int64_t segmentMaxSeconds = 0;
    int64_t segmentMaxBytes = 0;
    std::string outputDirectory;  // Defaults to %USERPROFILE%\Videos\AmberPlay
    std::string tempDirectory;    // Optional staging directory for atomic replay saves
};

struct RecorderStats {
    double durationSeconds = 0.0;
    int64_t videoFramesEncoded = 0;
    int64_t audioPacketsEncoded = 0;
    int64_t totalBytesWritten = 0;
    double currentFps = 0.0;
};

class Recorder {
public:
    Recorder();
    ~Recorder();

    // Start recording session to disk
    bool Start(const RecorderSettings& settings, const std::string& filename = "");

    // Stop recording session and finalize MP4/MKV file
    bool Stop();

    // Pause / resume active recording (excludes paused time cleanly from timeline)
    bool Pause();
    bool Resume();
    bool IsPaused() const { return m_isPaused.load(); }

    // --- Instant Replay Buffer Mode (In RAM) ---
    // Start rolling replay buffer in RAM
    bool StartReplayBuffer(const RecorderSettings& settings, int replayBufferSeconds = 30);

    // Stop instant replay buffer
    bool StopReplayBuffer();

    // Save instant replay of past N seconds (0 = full buffer) to disk asynchronously
    bool SaveInstantReplay(int seconds = 0, const std::string& filename = "",
                           std::function<void(const SavedReplayInfo&)> onSaved = nullptr);

    bool IsRecording() const { return m_isRecording.load(); }
    bool IsReplayBufferActive() const { return m_isReplayBuffer.load(); }
    double GetDurationSeconds() const;
    double GetReplayBufferDuration() const;
    size_t GetReplayBufferMemoryBytes() const;
    RecorderStats GetStats() const;
    const std::string& GetCurrentFilePath() const { return m_currentFile; }
    const std::string& GetLastError() const { return m_lastError; }

    // Dynamic settings during recording
    void SetCaptureCursor(bool capture);
    void SetMicMuted(bool muted);
    void SetTrackVolume(int trackIdx, float vol);
    void SetTrackMuted(int trackIdx, bool muted);
    void SetDesktopVolume(float vol);
    void SetMicVolume(float vol);
    void UpdateWebcamPipFrame(const uint8_t* rgba, int w, int h);
    void ClearWebcamPip();

    // Capture the latest GPU frame from the active recording/replay session (avoids DXGI E_ACCESSDENIED contention)
    bool CaptureActiveFrameToFile(const char* filepath, int format, int quality, bool copyToClipboard);

    void Destroy();

private:
    void VideoCaptureLoop();
    bool RotateSegmentLocked(int64_t keyframePts);

    RecorderSettings m_settings;
    std::string m_currentFile;
    std::string m_baseSegmentFile;
    std::vector<std::string> m_trackNames;
    std::vector<AVCodecContext*> m_audioCtxs;

    DxgiCapture m_capture;
    WgcCapture m_wgcCapture;
    ColorConverterD3D11 m_converter;
    VideoEncoder m_videoEncoder;
    WasapiCapture m_wasapi;
    std::vector<std::unique_ptr<AudioEncoder>> m_audioEncoders;
    Muxer m_muxer;
    ReplayBufferEngine m_replayEngine;

    std::thread m_videoThread;
    std::atomic<bool> m_isRecording{ false };
    std::atomic<bool> m_isPaused{ false };
    std::atomic<bool> m_isReplayBuffer{ false };
    std::chrono::high_resolution_clock::time_point m_startTime;
    std::chrono::high_resolution_clock::time_point m_pauseStart;
    std::chrono::high_resolution_clock::time_point m_segmentStartTime;
    std::atomic<int64_t> m_pausedTotalUs{ 0 };

    // Auto-segment state
    std::mutex m_segmentMutex;
    int m_segmentIndex = 1;
    std::atomic<bool> m_rotatePending{ false };
    int64_t m_segmentVideoBasePts = 0;
    int64_t m_segmentAudioBasePtsRef = 0;

    // Thread-safe webcam PiP frame staging
    std::mutex m_pipMutex;
    std::vector<uint8_t> m_pipRgba;
    int m_pipW = 0, m_pipH = 0;
    bool m_pipDirty = false;
    bool m_pipActive = false;

    // Thread-safe active screenshot request from UI thread
    std::mutex m_shotMutex;
    bool m_shotPending = false;
    std::string m_shotPath;
    int m_shotFormat = 0;
    int m_shotQuality = 90;
    bool m_shotClipboard = false;
    bool m_shotSuccess = false;
    HANDLE m_shotDoneEvent = nullptr;

    std::atomic<int64_t> m_videoFramesCaptured{ 0 };
    std::string m_lastError;
};

} // namespace gsr

