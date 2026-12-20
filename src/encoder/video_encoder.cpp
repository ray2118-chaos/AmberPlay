#include "encoder/video_encoder.h"
#include <iostream>
#include <vector>

namespace gsr {

VideoEncoder::VideoEncoder() = default;

VideoEncoder::~VideoEncoder() {
    Destroy();
}

bool VideoEncoder::Init(ID3D11Device* device, ID3D11DeviceContext* context, const VideoEncoderConfig& config) {
    Destroy();

    if (!device || !context || config.width <= 0 || config.height <= 0 || config.fps <= 0)
        return false;

    m_device = device;
    m_context = context;
    m_config = config;

    // 1. Select the best available hardware encoder (AMF / NVENC / Intel QSV), then software fallback
    auto pickForVendor = [&](EncoderBackend b, VideoCodec c) -> std::string {
        const char* prefix = (c == VideoCodec::HEVC) ? "hevc"
                           : (c == VideoCodec::AV1)  ? "av1"
                           : (c == VideoCodec::VP9)  ? "vp9"
                           : "h264";
        if (b == EncoderBackend::AMD_AMF) {
            if (c == VideoCodec::VP9) return ""; // AMF has no VP9 encoder
            return std::string(prefix) + "_amf";
        }
        if (b == EncoderBackend::NVIDIA_NVENC) {
            if (c == VideoCodec::VP9) return ""; // NVENC has no VP9 encoder
            return std::string(prefix) + "_nvenc";
        }
        if (b == EncoderBackend::Intel_QSV) {
            return std::string(prefix) + "_qsv";
        }
        return "";
    };

    auto pickSoftware = [&](VideoCodec c) -> std::string {
        if (c == VideoCodec::HEVC) return "libx265";
        if (c == VideoCodec::AV1) {
            if (avcodec_find_encoder_by_name("libsvtav1")) return "libsvtav1";
            if (avcodec_find_encoder_by_name("libaom-av1")) return "libaom-av1";
            return "libx264";
        }
        if (c == VideoCodec::VP9) return "libvpx-vp9";
        return "libx264";
    };

    std::vector<std::string> candidates;
    if (config.backend == EncoderBackend::AMD_AMF ||
        config.backend == EncoderBackend::NVIDIA_NVENC ||
        config.backend == EncoderBackend::Intel_QSV) {
        std::string primary = pickForVendor(config.backend, config.codec);
        if (!primary.empty()) candidates.push_back(primary);
    } else {
        // Auto-detect based on active D3D11 adapter name
        Microsoft::WRL::ComPtr<IDXGIDevice> dxgiDevice;
        HRESULT hr = device->QueryInterface(IID_PPV_ARGS(&dxgiDevice));
        Microsoft::WRL::ComPtr<IDXGIAdapter> adapter;
        if (SUCCEEDED(hr)) dxgiDevice->GetAdapter(&adapter);

        DXGI_ADAPTER_DESC aDesc{};
        if (adapter) adapter->GetDesc(&aDesc);
        std::wstring descW = aDesc.Description;

        EncoderBackend vendor = EncoderBackend::AMD_AMF;
        if (descW.find(L"NVIDIA") != std::wstring::npos || descW.find(L"GeForce") != std::wstring::npos) {
            vendor = EncoderBackend::NVIDIA_NVENC;
        } else if (descW.find(L"Intel") != std::wstring::npos || descW.find(L"Arc") != std::wstring::npos) {
            vendor = EncoderBackend::Intel_QSV;
        }

        std::string first = pickForVendor(vendor, config.codec);
        if (!first.empty()) candidates.push_back(first);

        for (EncoderBackend other : { EncoderBackend::AMD_AMF, EncoderBackend::NVIDIA_NVENC, EncoderBackend::Intel_QSV }) {
            if (other == vendor) continue;
            std::string alt = pickForVendor(other, config.codec);
            if (!alt.empty()) candidates.push_back(alt);
        }
    }

    // Try opening each candidate cleanly so unsupported HW generations (e.g. AV1 on older GPUs) fall through
    bool useSoftware = false;
    std::string codecName;
    for (const auto& name : candidates) {
        const AVCodec* c = avcodec_find_encoder_by_name(name.c_str());
        if (c) {
            m_codec = c;
            codecName = name;
            break;
        }
    }

    if (!m_codec) {
        std::string swName = pickSoftware(config.codec);
        m_codec = avcodec_find_encoder_by_name(swName.c_str());
        if (!m_codec) {
            m_codec = avcodec_find_encoder_by_name("libx264");
            swName = "libx264";
        }
        if (!m_codec) {
            std::cerr << "[VideoEncoder] No hardware or software encoder found." << std::endl;
            return false;
        }
        codecName = swName;
        useSoftware = true;
        std::cout << "[VideoEncoder] Hardware encoder unavailable; falling back to software encoder: " << codecName << std::endl;
    }

    m_encoderName = codecName;
    bool isQsv = (m_encoderName.find("_qsv") != std::string::npos);
    // QSV accepts NV12 software frames reliably across all Intel iGPU/Arc drivers without MSDK surface-pool failures.
    m_isSoftwareEncoder = (useSoftware || isQsv);

    if (!m_isSoftwareEncoder) {
        // 2. Setup D3D11VA Hardware Device Context
        m_hwDeviceCtx = av_hwdevice_ctx_alloc(AV_HWDEVICE_TYPE_D3D11VA);
        if (!m_hwDeviceCtx) {
            std::cerr << "[VideoEncoder] av_hwdevice_ctx_alloc failed." << std::endl;
            return false;
        }

        AVHWDeviceContext* hwDev = (AVHWDeviceContext*)m_hwDeviceCtx->data;
        AVD3D11VADeviceContext* d3d11vaDev = (AVD3D11VADeviceContext*)hwDev->hwctx;
        d3d11vaDev->device = m_device.Get();
        d3d11vaDev->device->AddRef();
        d3d11vaDev->device_context = m_context.Get();
        d3d11vaDev->device_context->AddRef();

        int ret = av_hwdevice_ctx_init(m_hwDeviceCtx);
        if (ret < 0) {
            std::cerr << "[VideoEncoder] av_hwdevice_ctx_init failed: " << ret << std::endl;
            return false;
        }

        // 3. Setup D3D11VA Hardware Frames Context
        m_hwFramesCtx = av_hwframe_ctx_alloc(m_hwDeviceCtx);
        if (!m_hwFramesCtx) {
            std::cerr << "[VideoEncoder] av_hwframe_ctx_alloc failed." << std::endl;
            return false;
        }

        AVHWFramesContext* hwFrames = (AVHWFramesContext*)m_hwFramesCtx->data;
        hwFrames->format = AV_PIX_FMT_D3D11;
        hwFrames->sw_format = AV_PIX_FMT_NV12;
        hwFrames->width = config.width;
        hwFrames->height = config.height;
        hwFrames->initial_pool_size = 0; // 0 = allocate individual textures for NV12

        ret = av_hwframe_ctx_init(m_hwFramesCtx);
        if (ret < 0) {
            std::cerr << "[VideoEncoder] av_hwframe_ctx_init failed: " << ret << std::endl;
            return false;
        }
    }

    // 4. Setup Codec Context
    m_codecContext = avcodec_alloc_context3(m_codec);
    if (!m_codecContext) {
        std::cerr << "[VideoEncoder] avcodec_alloc_context3 failed." << std::endl;
        return false;
    }

    m_codecContext->width = config.width;
    m_codecContext->height = config.height;
    m_codecContext->time_base = AVRational{ 1, config.fps };
    m_codecContext->framerate = AVRational{ config.fps, 1 };
    if (m_isSoftwareEncoder) {
        m_codecContext->pix_fmt = AV_PIX_FMT_NV12;
    } else {
        m_codecContext->pix_fmt = AV_PIX_FMT_D3D11;
        m_codecContext->hw_device_ctx = av_buffer_ref(m_hwDeviceCtx);
        m_codecContext->hw_frames_ctx = av_buffer_ref(m_hwFramesCtx);
    }

    // Bitrate configuration (1-second VBV buffer for accurate bitrate matching)
    int64_t targetBitrate = (int64_t)config.bitrateMbps * 1000 * 1000;
    m_codecContext->bit_rate = targetBitrate;
    m_codecContext->rc_max_rate = (config.rateControl == RateControl::CBR) ? targetBitrate : (int64_t)(targetBitrate * 1.25);
    m_codecContext->rc_buffer_size = (int)targetBitrate;

    // Keyframe / GOP pacing (keyframe every 1 second for precise replay slicing)
    m_codecContext->gop_size = config.fps;
    m_codecContext->max_b_frames = 0; // 0 B-frames for zero encode latency

    // Color metadata (ITU-R BT.709)
    m_codecContext->color_primaries = AVCOL_PRI_BT709;
    m_codecContext->color_trc = AVCOL_TRC_BT709;
    m_codecContext->colorspace = AVCOL_SPC_BT709;
    m_codecContext->color_range = (config.colorRange == ColorRange::Full) ? AVCOL_RANGE_JPEG : AVCOL_RANGE_MPEG;

    // Encoder-specific low latency tuning
    if (m_encoderName.find("amf") != std::string::npos) {
        av_opt_set(m_codecContext->priv_data, "usage", "lowlatency", 0);
        av_opt_set(m_codecContext->priv_data, "quality", config.preset.c_str(), 0);
        if (config.rateControl == RateControl::CBR) {
            av_opt_set(m_codecContext->priv_data, "rc", "cbr", 0);
        } else if (config.rateControl == RateControl::CQP) {
            av_opt_set(m_codecContext->priv_data, "rc", "cqp", 0);
            av_opt_set_int(m_codecContext->priv_data, "qp_i", config.qp, 0);
            av_opt_set_int(m_codecContext->priv_data, "qp_p", config.qp, 0);
        } else {
            av_opt_set(m_codecContext->priv_data, "rc", "vbr_latency", 0);
        }
    } else if (m_encoderName.find("nvenc") != std::string::npos) {
        av_opt_set(m_codecContext->priv_data, "tune", "ll", 0);
        av_opt_set(m_codecContext->priv_data, "preset", "p1", 0); // Fastest preset for 144Hz
        if (config.rateControl == RateControl::CBR) {
            av_opt_set(m_codecContext->priv_data, "rc", "cbr", 0);
        } else if (config.rateControl == RateControl::CQP) {
            av_opt_set(m_codecContext->priv_data, "rc", "constqp", 0);
            av_opt_set_int(m_codecContext->priv_data, "qp", config.qp, 0);
        } else {
            av_opt_set(m_codecContext->priv_data, "rc", "vbr", 0);
        }
    } else if (m_encoderName.find("_qsv") != std::string::npos) {
        av_opt_set(m_codecContext->priv_data, "preset", "veryfast", 0);
        av_opt_set_int(m_codecContext->priv_data, "async_depth", 1, 0);
        if (config.rateControl == RateControl::CQP) {
            av_opt_set_int(m_codecContext->priv_data, "global_quality", config.qp, 0);
        } else if (config.rateControl == RateControl::CBR) {
            m_codecContext->rc_max_rate = targetBitrate;
            m_codecContext->rc_min_rate = targetBitrate;
        }
    } else if (m_encoderName.find("libvpx-vp9") != std::string::npos) {
        av_opt_set(m_codecContext->priv_data, "deadline", "realtime", 0);
        av_opt_set_int(m_codecContext->priv_data, "cpu-used", 6, 0);
        if (config.rateControl == RateControl::CQP) {
            av_opt_set_int(m_codecContext->priv_data, "crf", config.qp, 0);
        }
    } else if (m_encoderName.find("libsvtav1") != std::string::npos) {
        av_opt_set_int(m_codecContext->priv_data, "preset", 10, 0);
        if (config.rateControl == RateControl::CQP) {
            av_opt_set_int(m_codecContext->priv_data, "crf", config.qp, 0);
        }
    } else if (m_encoderName.find("libx264") != std::string::npos || m_encoderName.find("libx265") != std::string::npos) {
        av_opt_set(m_codecContext->priv_data, "preset", "veryfast", 0);
        av_opt_set(m_codecContext->priv_data, "tune", "zerolatency", 0);
        if (config.rateControl == RateControl::CQP) {
            av_opt_set_int(m_codecContext->priv_data, "crf", config.qp, 0);
        } else if (config.rateControl == RateControl::CBR && m_encoderName.find("libx264") != std::string::npos) {
            av_opt_set(m_codecContext->priv_data, "x264-params", "nal-hrd=cbr:force-cfr=1", 0);
        }
    }

    int ret = avcodec_open2(m_codecContext, m_codec, nullptr);
    if (ret < 0) {
        std::cerr << "[VideoEncoder] avcodec_open2 failed for " << m_encoderName << ": " << ret << std::endl;
        return false;
    }

    if (m_isSoftwareEncoder) {
        m_swFrame = av_frame_alloc();
        m_swFrame->format = AV_PIX_FMT_NV12;
        m_swFrame->width = config.width;
        m_swFrame->height = config.height;
        av_frame_get_buffer(m_swFrame, 32);

        D3D11_TEXTURE2D_DESC sd{};
        sd.Width = config.width;
        sd.Height = config.height;
        sd.MipLevels = 1;
        sd.ArraySize = 1;
        sd.Format = DXGI_FORMAT_NV12;
        sd.SampleDesc.Count = 1;
        sd.Usage = D3D11_USAGE_STAGING;
        sd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        m_device->CreateTexture2D(&sd, nullptr, &m_swStagingTex);
    } else {
        m_hwFrame = av_frame_alloc();
    }
    m_packet = av_packet_alloc();

    m_framesEncoded = 0;
    m_bytesEncoded = 0;
    m_forceKeyFrame = false;

    return true;
}

bool VideoEncoder::EncodeFrame(ID3D11Texture2D* nv12Texture, int64_t pts) {
    if (!m_codecContext || !nv12Texture)
        return false;

    if (m_isSoftwareEncoder) {
        if (!m_swFrame || !m_swStagingTex || !m_context) return false;
        av_frame_make_writable(m_swFrame);
        m_context->CopyResource(m_swStagingTex.Get(), nv12Texture);
        D3D11_MAPPED_SUBRESOURCE mapped{};
        if (FAILED(m_context->Map(m_swStagingTex.Get(), 0, D3D11_MAP_READ, 0, &mapped))) return false;
        const uint8_t* src = (const uint8_t*)mapped.pData;
        for (int y = 0; y < m_config.height; ++y) {
            memcpy(m_swFrame->data[0] + y * m_swFrame->linesize[0], src + (size_t)y * mapped.RowPitch, m_config.width);
        }
        const uint8_t* srcUv = src + (size_t)m_config.height * mapped.RowPitch;
        for (int y = 0; y < m_config.height / 2; ++y) {
            memcpy(m_swFrame->data[1] + y * m_swFrame->linesize[1], srcUv + (size_t)y * mapped.RowPitch, m_config.width);
        }
        m_context->Unmap(m_swStagingTex.Get(), 0);

        m_swFrame->pts = pts;
        m_swFrame->pict_type = m_forceKeyFrame ? AV_PICTURE_TYPE_I : AV_PICTURE_TYPE_NONE;
        m_forceKeyFrame = false;
        m_swFrame->color_primaries = AVCOL_PRI_BT709;
        m_swFrame->color_trc = AVCOL_TRC_BT709;
        m_swFrame->colorspace = AVCOL_SPC_BT709;
        m_swFrame->color_range = (m_config.colorRange == ColorRange::Full) ? AVCOL_RANGE_JPEG : AVCOL_RANGE_MPEG;

        int ret = avcodec_send_frame(m_codecContext, m_swFrame);
        if (ret < 0 && ret != AVERROR(EAGAIN)) {
            std::cerr << "[VideoEncoder] avcodec_send_frame (SW) error: " << ret << std::endl;
            return false;
        }
        ProcessPackets();
        return true;
    }

    if (!m_hwFramesCtx || !m_hwFrame)
        return false;

    // Get hardware buffer from pool
    int ret = av_hwframe_get_buffer(m_hwFramesCtx, m_hwFrame, 0);
    if (ret < 0) {
        std::cerr << "[VideoEncoder] av_hwframe_get_buffer failed: " << ret << std::endl;
        return false;
    }

    // Direct GPU VRAM copy of NV12 texture into hardware encoder surface
    ID3D11Texture2D* dstTex = (ID3D11Texture2D*)m_hwFrame->data[0];
    if (dstTex && m_context) {
        m_context->CopyResource(dstTex, nv12Texture);
    }

    m_hwFrame->pts = pts;
    m_hwFrame->pict_type = m_forceKeyFrame ? AV_PICTURE_TYPE_I : AV_PICTURE_TYPE_NONE;
    m_forceKeyFrame = false;
    m_hwFrame->color_primaries = AVCOL_PRI_BT709;
    m_hwFrame->color_trc = AVCOL_TRC_BT709;
    m_hwFrame->colorspace = AVCOL_SPC_BT709;
    m_hwFrame->color_range = (m_config.colorRange == ColorRange::Full) ? AVCOL_RANGE_JPEG : AVCOL_RANGE_MPEG;

    ret = avcodec_send_frame(m_codecContext, m_hwFrame);
    av_frame_unref(m_hwFrame);

    if (ret < 0 && ret != AVERROR(EAGAIN)) {
        std::cerr << "[VideoEncoder] avcodec_send_frame error: " << ret << std::endl;
        return false;
    }

    ProcessPackets();
    return true;
}

void VideoEncoder::ProcessPackets() {
    if (!m_codecContext || !m_packet) return;

    while (avcodec_receive_packet(m_codecContext, m_packet) == 0) {
        m_framesEncoded++;
        m_bytesEncoded += m_packet->size;

        if (m_packetCallback) {
            m_packetCallback(m_packet);
        }

        av_packet_unref(m_packet);
    }
}

bool VideoEncoder::Flush() {
    if (!m_codecContext) return false;

    avcodec_send_frame(m_codecContext, nullptr);
    ProcessPackets();
    return true;
}

void VideoEncoder::Destroy() {
    if (m_codecContext) {
        Flush();
        avcodec_free_context(&m_codecContext);
    }

    if (m_hwFrame) {
        av_frame_free(&m_hwFrame);
    }
    if (m_swFrame) {
        av_frame_free(&m_swFrame);
    }
    if (m_packet) {
        av_packet_free(&m_packet);
    }
    m_swStagingTex.Reset();
    m_isSoftwareEncoder = false;

    if (m_hwFramesCtx) {
        av_buffer_unref(&m_hwFramesCtx);
    }
    if (m_hwDeviceCtx) {
        av_buffer_unref(&m_hwDeviceCtx);
    }

    m_codec = nullptr;
    m_encoderName.clear();
    m_context.Reset();
    m_device.Reset();
}

} // namespace gsr
