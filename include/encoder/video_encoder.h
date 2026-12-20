#pragma once
#include "color_conversion_d3d11.h"
#include <d3d11.h>
#include <wrl/client.h>
#include <string>
#include <functional>
#include <cstdint>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavutil/hwcontext.h>
#include <libavutil/hwcontext_d3d11va.h>
#include <libavutil/opt.h>
}

namespace gsr {

enum class VideoCodec {
    HEVC, // H.265 (High quality, lower bitrate)
    H264, // H.264 (Maximum compatibility)
    AV1,  // AV1 (Next-gen efficiency: RTX 40+, RX 7000+, Intel Arc/Meteor Lake+)
    VP9   // VP9 (WebM / browser friendly)
};

enum class RateControl {
    CBR, // Constant Bitrate
    VBR, // Variable Bitrate (Recommended)
    CQP  // Constant Quality
};

enum class EncoderBackend {
    Auto,         // Automatically detect best encoder (AMF, NVENC, or Intel QSV)
    AMD_AMF,      // AMD VCN Hardware Encoder
    NVIDIA_NVENC, // NVIDIA NVENC Hardware Encoder
    Intel_QSV     // Intel Quick Sync Video Hardware Encoder
};

struct VideoEncoderConfig {
    int width = 1920;
    int height = 1080;
    int fps = 60;
    int bitrateMbps = 50;
    VideoCodec codec = VideoCodec::HEVC;
    RateControl rateControl = RateControl::VBR;
    EncoderBackend backend = EncoderBackend::Auto;
    int qp = 23;                  // Used if RateControl == CQP
    ColorRange colorRange = ColorRange::Limited;
    std::string preset = "speed"; // "speed", "balanced", "quality"
};

class VideoEncoder {
public:
    using PacketCallback = std::function<void(AVPacket* pkt)>;

    VideoEncoder();
    ~VideoEncoder();

    // Initialize hardware encoder on given D3D11 device (falls back to libx264/libx265 software encoder if unavailable)
    bool Init(ID3D11Device* device, ID3D11DeviceContext* context, const VideoEncoderConfig& config);

    // Send an NV12 GPU texture frame to the encoder
    bool EncodeFrame(ID3D11Texture2D* nv12Texture, int64_t pts);

    // Request next encoded frame to be an IDR keyframe (used for clean auto-segment splits)
    void RequestKeyFrame() { m_forceKeyFrame = true; }

    // Flush encoder at the end of capture/stream
    bool Flush();

    // Set callback to receive encoded packets
    void SetPacketCallback(PacketCallback callback) { m_packetCallback = std::move(callback); }

    const VideoEncoderConfig& GetConfig() const { return m_config; }
    const std::string& GetEncoderName() const { return m_encoderName; }
    AVCodecContext* GetCodecContext() const { return m_codecContext; }

    int64_t GetTotalFramesEncoded() const { return m_framesEncoded; }
    int64_t GetTotalBytesEncoded() const { return m_bytesEncoded; }

    void Destroy();

private:
    void ProcessPackets();

    Microsoft::WRL::ComPtr<ID3D11Device> m_device;
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> m_context;

    VideoEncoderConfig m_config;
    std::string m_encoderName;

    AVBufferRef* m_hwDeviceCtx = nullptr;
    AVBufferRef* m_hwFramesCtx = nullptr;
    AVCodecContext* m_codecContext = nullptr;
    const AVCodec* m_codec = nullptr;

    AVFrame* m_hwFrame = nullptr;
    AVFrame* m_swFrame = nullptr;
    AVPacket* m_packet = nullptr;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> m_swStagingTex;
    bool m_isSoftwareEncoder = false;
    bool m_forceKeyFrame = false;

    PacketCallback m_packetCallback;

    int64_t m_framesEncoded = 0;
    int64_t m_bytesEncoded = 0;
};

} // namespace gsr

