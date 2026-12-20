#pragma once
#include <string>
#include <functional>
#include <deque>
#include <cstdint>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavutil/channel_layout.h>
#include <libavutil/opt.h>
}

namespace gsr {

enum class AudioCodec {
    AAC,
    Opus,
    FLAC,
    MP3,
    PCM
};

struct AudioEncoderConfig {
    AudioCodec codec = AudioCodec::AAC;
    int sampleRate = 48000;
    int channels = 2;
    int bitrateBps = 192000; // 192 kbps for AAC, 160 kbps for Opus
};

class AudioEncoder {
public:
    using PacketCallback = std::function<void(AVPacket* pkt)>;

    AudioEncoder();
    ~AudioEncoder();

    // Initialize AAC encoder with 48kHz Stereo configuration
    bool Init(const AudioEncoderConfig& config);

    // Feed 48,000 Hz Planar Float samples (accumulates to 1024-sample AAC frames)
    bool PushSamples(const float* const* planarSamples, int numSamples, int64_t pts);

    // Flush encoder at the end of recording
    bool Flush();

    void SetPacketCallback(PacketCallback callback) { m_packetCallback = std::move(callback); }

    const AudioEncoderConfig& GetConfig() const { return m_config; }
    AVCodecContext* GetCodecContext() const { return m_codecContext; }

    int64_t GetTotalPacketsEncoded() const { return m_packetsEncoded; }
    int64_t GetTotalBytesEncoded() const { return m_bytesEncoded; }

    void Destroy();

private:
    void SendFrame(const float* ch0, const float* ch1, int64_t pts);
    void ProcessPackets();

    AudioEncoderConfig m_config;
    const AVCodec* m_codec = nullptr;
    AVCodecContext* m_codecContext = nullptr;

    AVFrame* m_frame = nullptr;
    AVPacket* m_packet = nullptr;

    // Ring-like accumulation buffer (O(1) pop_front instead of O(N) vector erase)
    std::deque<float> m_bufferL;
    std::deque<float> m_bufferR;
    std::vector<float> m_scratchL;
    std::vector<float> m_scratchR;
    int64_t m_currentPts = 0;

    PacketCallback m_packetCallback;

    int64_t m_packetsEncoded = 0;
    int64_t m_bytesEncoded = 0;
};

} // namespace gsr
