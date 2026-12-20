#pragma once
#include <windows.h>
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <wrl/client.h>
#include <string>
#include <vector>
#include <deque>
#include <array>
#include <functional>
#include <thread>
#include <atomic>

extern "C" {
#include <libswresample/swresample.h>
#include <libavutil/channel_layout.h>
}

namespace gsr {

static constexpr int MAX_AUDIO_TRACKS = 6;

enum class AudioSourceKind {
    Desktop = 0,         // System / speaker loopback (default render device)
    Microphone = 1,      // WASAPI capture device (deviceId empty = default mic)
    ProcessLoopback = 2  // Per-app audio loopback (Windows Process Loopback API)
};

struct AudioDeviceInfo {
    std::wstring id;
    std::wstring name;
    bool isDefault = false;
};

struct AudioAppInfo {
    DWORD pid = 0;
    std::wstring exeName;      // e.g. L"Discord.exe"
    std::wstring displayName;  // e.g. L"Discord"
    bool isActive = false;     // true if audio session is currently active
};

struct AudioTrackConfig {
    AudioSourceKind kind = AudioSourceKind::Desktop;
    std::wstring deviceId;     // For Microphone (empty = default capture device)
    DWORD processId = 0;       // For ProcessLoopback (live PID)
    std::wstring processName;  // e.g. L"Discord.exe" (fallback PID lookup / logging)
    std::wstring label;        // Metadata title written into MP4/MKV
    float volume = 1.0f;       // 0.0 .. 1.0 (clamped 0.0..2.0)
    bool muted = false;
};

// Callback returning 48,000 Hz Stereo Planar Float audio samples
using AudioSamplesCallback = std::function<void(const float* const* planarSamples, int numSamples, int64_t pts)>;
using MultiTrackAudioCallback = std::function<void(int trackIdx, const float* const* planarSamples, int numSamples, int64_t pts)>;

class WasapiCapture {
public:
    WasapiCapture();
    ~WasapiCapture();

    static std::vector<AudioDeviceInfo> EnumerateRenderDevices();
    static std::vector<AudioDeviceInfo> EnumerateCaptureDevices();
    static std::vector<AudioAppInfo> EnumerateAudioApps();

    // Initialize up to MAX_AUDIO_TRACKS (6) unified audio tracks (Desktop, Mic, or running app PID).
    bool Init(const std::vector<AudioTrackConfig>& tracks);

    // Backward-compatible overload (1 track: Desktop loopback, optionally mixed with default mic).
    bool Init(bool captureDesktop = true, bool captureMic = false);

    // Start background audio capture thread
    bool Start();

    // Stop audio capture thread
    void Stop();

    void SetCallback(AudioSamplesCallback callback) { m_callback = std::move(callback); }
    void SetMultiTrackCallback(MultiTrackAudioCallback callback) { m_multiTrackCallback = std::move(callback); }

    // Global mic mute (used for PTT / "Mute all mics" toggle) — applies to all Microphone tracks.
    void SetMicMuted(bool muted) { m_globalMicMuted.store(muted); }
    bool IsMicMuted() const { return m_globalMicMuted.load(); }

    // Pause/resume audio dispatch while continuing to drain WASAPI buffers cleanly.
    void SetPaused(bool paused) { m_paused.store(paused); }
    bool IsPaused() const { return m_paused.load(); }

    // Per-track live controls (index 0..MAX_AUDIO_TRACKS-1)
    void SetTrackVolume(int trackIdx, float vol);
    void SetTrackMuted(int trackIdx, bool muted);

    // Convenience helpers for legacy callers
    void SetDesktopVolume(float vol);
    void SetMicVolume(float vol);

    int GetTrackCount() const { return (int)m_tracks.size(); }
    int GetSampleRate() const { return 48000; }
    int GetChannels() const { return 2; }

    void Destroy();

private:
    struct TrackEndpoint {
        AudioSourceKind kind = AudioSourceKind::Desktop;
        std::wstring label;
        std::wstring deviceId;
        DWORD processId = 0;
        std::wstring processName;
        Microsoft::WRL::ComPtr<IAudioClient> client;
        Microsoft::WRL::ComPtr<IAudioCaptureClient> capture;
        WAVEFORMATEX* mixFormat = nullptr;
        SwrContext* resampler = nullptr;
        std::deque<float> queueL;
        std::deque<float> queueR;
        bool active = false;
    };

    bool InitDeviceEndpoint(EDataFlow flow, bool isLoopback,
                            const std::wstring& deviceId,
                            std::wstring& outName,
                            Microsoft::WRL::ComPtr<IAudioClient>& client,
                            Microsoft::WRL::ComPtr<IAudioCaptureClient>& captureClient,
                            WAVEFORMATEX*& mixFormat,
                            SwrContext*& resampler);

    bool InitProcessLoopbackEndpoint(DWORD pid,
                                     const std::wstring& processName,
                                     Microsoft::WRL::ComPtr<IAudioClient>& client,
                                     Microsoft::WRL::ComPtr<IAudioCaptureClient>& captureClient,
                                     WAVEFORMATEX*& mixFormat,
                                     SwrContext*& resampler);

    bool CreateResampler(WAVEFORMATEX* format, SwrContext*& resampler);
    void CaptureThreadFunc();

    std::atomic<bool> m_globalMicMuted{ false };
    std::atomic<bool> m_paused{ false };
    std::array<std::atomic<float>, MAX_AUDIO_TRACKS> m_trackVolumes{};
    std::array<std::atomic<bool>, MAX_AUDIO_TRACKS> m_trackMuted{};

    bool m_legacyMixMode = false; // true when Init(bool, bool) was called with desktop+mic
    std::vector<TrackEndpoint> m_tracks;

    AudioSamplesCallback m_callback;
    MultiTrackAudioCallback m_multiTrackCallback;

    std::thread m_thread;
    std::atomic<bool> m_running{ false };
    int64_t m_samplesCaptured = 0;
};

} // namespace gsr
