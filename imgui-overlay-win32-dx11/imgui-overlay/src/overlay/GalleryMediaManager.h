// ============================================================================
//  overlay/GalleryMediaManager.h — Direct3D 11 Thumbnail & In-Overlay Player
//
//  Capabilities:
//  - WIC-based decoding for PNG/JPG/JPEG/BMP screenshot images into D3D11 SRVs
//  - Async background FFmpeg/WIC thumbnail extraction & main-thread SRV upload
//  - InOverlayVideoPlayer: Native in-overlay video playback with multi-track
//    audio mixing and audio-clock A/V sync
// ============================================================================
#pragma once

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <d3d11.h>
#include <string>
#include <unordered_map>
#include <chrono>
#include <vector>
#include <deque>
#include <cstdint>

namespace ov {

class InOverlayVideoPlayer
{
public:
    InOverlayVideoPlayer();
    ~InOverlayVideoPlayer();

    bool Open(const std::string& filePath, ID3D11Device* device, ID3D11DeviceContext* context);
    void Close();

    void Play();
    void Pause();
    void TogglePlay();
    void Seek(double targetSec);
    void SetVolume(int volume, bool isMuted);
    void Update();

    ID3D11ShaderResourceView* GetTexture() const { return m_srv; }
    bool   IsOpen() const { return m_isOpen; }
    bool   IsPlaying() const { return m_isPlaying; }
    double GetCurrentTime() const { return m_currentTime; }
    double GetDuration() const { return m_duration; }
    int    GetWidth() const { return m_width; }
    int    GetHeight() const { return m_height; }
    int    GetAudioTrackCount() const { return (int)m_audioTracks.size(); }
    bool   IsUsingHwDecode() const { return m_usingHwDecode; }
    const std::string& GetCurrentFile() const { return m_currentFile; }

private:
    struct AudioTrackDecoder {
        int   streamIdx = -1;
        double timeBase = 0.0;
        void* codecCtx = nullptr;
        void* swrCtx = nullptr;
        void* frame = nullptr;
        std::deque<int16_t> pendingPcm; // interleaved 48kHz stereo S16 (O(1) pop_front)
    };

    void DecodeNextFrame();
    void UploadFrameToTexture(void* avFrame);
    void ProcessAudioPacket(void* pkt);
    void FlushMixedAudio(bool forceAll);
    void InitAudioDevice();
    void CloseAudioDevice();
    double QueryPlaybackClock();

    ID3D11Device*        m_device = nullptr;
    ID3D11DeviceContext* m_context = nullptr;
    ID3D11Texture2D*     m_texture = nullptr;
    ID3D11ShaderResourceView* m_srv = nullptr;

    std::string m_currentFile;
    bool   m_isOpen = false;
    bool   m_isPlaying = false;
    double m_currentTime = 0.0;
    double m_duration = 0.0;
    int    m_width = 0;
    int    m_height = 0;
    int    m_volume = 100;
    bool   m_isMuted = false;

    std::chrono::steady_clock::time_point m_lastClock;
    double m_audioClockBaseSec = 0.0;
    uint64_t m_audioSamplesQueued = 0;
    uint32_t m_lastWaveSample = 0;
    int m_staleWaveTicks = 0;
    bool m_usingAudioClock = false;

    // FFmpeg & Win32 internal states
    void* m_fmtCtx = nullptr;
    void* m_codecCtx = nullptr;
    void* m_hwDeviceCtx = nullptr;
    void* m_swsCtx = nullptr;
    int   m_swsSrcPixFmt = -1;
    void* m_frame = nullptr;
    void* m_swFrame = nullptr;
    void* m_bufferedFrame = nullptr;
    void* m_rgbFrame = nullptr;
    void* m_pkt = nullptr;
    bool  m_usingHwDecode = false;
    int   m_videoStreamIdx = -1;
    double m_videoTimeBase = 0.0;
    double m_videoStartPtsSec = 0.0;
    double m_nextVideoPts = 0.0;
    bool   m_hasBufferedVideoFrame = false;
    std::vector<uint8_t> m_rgbBuffer;

    // Multi-track audio mixing (up to 6 tracks)
    std::vector<AudioTrackDecoder> m_audioTracks;
    void* m_hWaveOut = nullptr;
    std::vector<uint8_t> m_audioPcmBuffer;
};

class GalleryMediaManager
{
public:
    static void SetDevice(ID3D11Device* device, ID3D11DeviceContext* context);
    static ID3D11Device* GetDevice();
    static ID3D11DeviceContext* GetContext();

    // Non-blocking thumbnail query (decodes asynchronously in background; returns SRV once uploaded on main thread)
    static ID3D11ShaderResourceView* GetThumbnail(const std::string& filePath, bool isVideo);
    static void InvalidateThumbnail(const std::string& filePath);
    static void ClearCache();

    // Full image view for screenshots in media modal
    static ID3D11ShaderResourceView* GetFullImage(const std::string& filePath, int* outW = nullptr, int* outH = nullptr);

    // Metadata extraction (dimensions and duration in seconds)
    static bool GetMediaInfo(const std::string& filePath, bool isVideo, int& outW, int& outH, int& outDurationSec);

    // Global in-overlay video player instance
    static InOverlayVideoPlayer& GetVideoPlayer();
};

} // namespace ov
