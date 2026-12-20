#include "encoder/audio_encoder.h"
#include <iostream>
#include <algorithm>
#include <cstring>

namespace gsr {

AudioEncoder::AudioEncoder() = default;

AudioEncoder::~AudioEncoder() {
    Destroy();
}

bool AudioEncoder::Init(const AudioEncoderConfig& config) {
    Destroy();

    m_config = config;
    const char* label = "AAC";

    switch (config.codec) {
    case AudioCodec::Opus:
        label = "Opus";
        m_codec = avcodec_find_encoder(AV_CODEC_ID_OPUS);
        if (!m_codec) m_codec = avcodec_find_encoder_by_name("libopus");
        if (!m_codec) m_codec = avcodec_find_encoder_by_name("opus");
        break;
    case AudioCodec::FLAC:
        label = "FLAC";
        m_codec = avcodec_find_encoder(AV_CODEC_ID_FLAC);
        break;
    case AudioCodec::MP3:
        label = "MP3";
        m_codec = avcodec_find_encoder_by_name("libmp3lame");
        if (!m_codec) m_codec = avcodec_find_encoder(AV_CODEC_ID_MP3);
        break;
    case AudioCodec::PCM:
        label = "PCM";
        m_codec = avcodec_find_encoder(AV_CODEC_ID_PCM_S16LE);
        break;
    case AudioCodec::AAC:
    default:
        label = "AAC";
        m_codec = avcodec_find_encoder(AV_CODEC_ID_AAC);
        break;
    }

    if (!m_codec) {
        std::cerr << "[AudioEncoder] " << label << " encoder not found in FFmpeg." << std::endl;
        return false;
    }

    m_codecContext = avcodec_alloc_context3(m_codec);
    if (!m_codecContext) {
        std::cerr << "[AudioEncoder] avcodec_alloc_context3 failed." << std::endl;
        return false;
    }

    m_codecContext->sample_rate = config.sampleRate;
    enum AVSampleFormat bestFmt = AV_SAMPLE_FMT_FLTP;
    const void* configs = nullptr;
    int numConfigs = 0;
    if (avcodec_get_supported_config(m_codecContext, m_codec, AV_CODEC_CONFIG_SAMPLE_FORMAT, 0, &configs, &numConfigs) >= 0 && configs && numConfigs > 0) {
        const enum AVSampleFormat* fmts = (const enum AVSampleFormat*)configs;
        bestFmt = fmts[0];
        for (int i = 0; i < numConfigs && fmts[i] != AV_SAMPLE_FMT_NONE; ++i) {
            if (fmts[i] == AV_SAMPLE_FMT_FLTP) { bestFmt = AV_SAMPLE_FMT_FLTP; break; }
            if (fmts[i] == AV_SAMPLE_FMT_FLT)  { bestFmt = AV_SAMPLE_FMT_FLT; }
            else if (fmts[i] == AV_SAMPLE_FMT_S16 && bestFmt != AV_SAMPLE_FMT_FLT) { bestFmt = AV_SAMPLE_FMT_S16; }
            else if (fmts[i] == AV_SAMPLE_FMT_S16P && bestFmt != AV_SAMPLE_FMT_FLT && bestFmt != AV_SAMPLE_FMT_S16) { bestFmt = AV_SAMPLE_FMT_S16P; }
        }
    }
    m_codecContext->sample_fmt = bestFmt;
    if (config.codec != AudioCodec::FLAC && config.codec != AudioCodec::PCM) {
        m_codecContext->bit_rate = config.bitrateBps;
    }
    av_channel_layout_default(&m_codecContext->ch_layout, config.channels);
    m_codecContext->time_base = AVRational{ 1, config.sampleRate };

    int ret = avcodec_open2(m_codecContext, m_codec, nullptr);
    if (ret < 0) {
        std::cerr << "[AudioEncoder] avcodec_open2 failed for " << label << ": " << ret << std::endl;
        return false;
    }

    m_frame = av_frame_alloc();
    int defFrame = (config.codec == AudioCodec::Opus || config.codec == AudioCodec::PCM) ? 960 : 1024;
    m_frame->nb_samples = m_codecContext->frame_size > 0 ? m_codecContext->frame_size : defFrame;
    m_frame->format = m_codecContext->sample_fmt;
    av_channel_layout_copy(&m_frame->ch_layout, &m_codecContext->ch_layout);

    ret = av_frame_get_buffer(m_frame, 0);
    if (ret < 0) {
        std::cerr << "[AudioEncoder] av_frame_get_buffer failed: " << ret << std::endl;
        return false;
    }

    m_packet = av_packet_alloc();
    m_scratchL.assign(m_frame->nb_samples, 0.0f);
    m_scratchR.assign(m_frame->nb_samples, 0.0f);

    m_bufferL.clear();
    m_bufferR.clear();
    m_currentPts = 0;
    m_packetsEncoded = 0;
    m_bytesEncoded = 0;

    return true;
}

bool AudioEncoder::PushSamples(const float* const* planarSamples, int numSamples, int64_t pts) {
    if (!m_codecContext || !planarSamples || numSamples <= 0) return false;

    if (m_bufferL.empty() && m_packetsEncoded == 0 && pts > 0) {
        m_currentPts = pts;
    }

    const float* inL = planarSamples[0];
    const float* inR = (m_config.channels > 1 && planarSamples[1]) ? planarSamples[1] : planarSamples[0];

    m_bufferL.insert(m_bufferL.end(), inL, inL + numSamples);
    m_bufferR.insert(m_bufferR.end(), inR, inR + numSamples);

    int frameSize = m_frame->nb_samples;
    while (m_bufferL.size() >= (size_t)frameSize) {
        for (int i = 0; i < frameSize; ++i) {
            m_scratchL[i] = m_bufferL[i];
            m_scratchR[i] = m_bufferR[i];
        }
        m_bufferL.erase(m_bufferL.begin(), m_bufferL.begin() + frameSize);
        m_bufferR.erase(m_bufferR.begin(), m_bufferR.begin() + frameSize);

        SendFrame(m_scratchL.data(), m_scratchR.data(), m_currentPts);
        m_currentPts += frameSize;
    }

    return true;
}

void AudioEncoder::SendFrame(const float* ch0, const float* ch1, int64_t pts) {
    int frameSize = m_frame->nb_samples;

    av_frame_make_writable(m_frame);

    if (m_codecContext->sample_fmt == AV_SAMPLE_FMT_FLTP) {
        memcpy(m_frame->data[0], ch0, frameSize * sizeof(float));
        if (m_config.channels > 1 && m_frame->data[1]) {
            memcpy(m_frame->data[1], ch1, frameSize * sizeof(float));
        }
    } else if (m_codecContext->sample_fmt == AV_SAMPLE_FMT_FLT) {
        float* dst = (float*)m_frame->data[0];
        for (int i = 0; i < frameSize; ++i) {
            dst[i * 2 + 0] = ch0[i];
            dst[i * 2 + 1] = ch1[i];
        }
    } else if (m_codecContext->sample_fmt == AV_SAMPLE_FMT_S16) {
        int16_t* dst = (int16_t*)m_frame->data[0];
        for (int i = 0; i < frameSize; ++i) {
            float s0 = std::clamp(ch0[i], -1.0f, 1.0f);
            float s1 = std::clamp(ch1[i], -1.0f, 1.0f);
            dst[i * 2 + 0] = (int16_t)(s0 * 32767.0f);
            dst[i * 2 + 1] = (int16_t)(s1 * 32767.0f);
        }
    } else if (m_codecContext->sample_fmt == AV_SAMPLE_FMT_S16P) {
        int16_t* dst0 = (int16_t*)m_frame->data[0];
        int16_t* dst1 = (m_config.channels > 1 && m_frame->data[1]) ? (int16_t*)m_frame->data[1] : dst0;
        for (int i = 0; i < frameSize; ++i) {
            dst0[i] = (int16_t)(std::clamp(ch0[i], -1.0f, 1.0f) * 32767.0f);
            dst1[i] = (int16_t)(std::clamp(ch1[i], -1.0f, 1.0f) * 32767.0f);
        }
    } else if (m_codecContext->sample_fmt == AV_SAMPLE_FMT_S32) {
        int32_t* dst = (int32_t*)m_frame->data[0];
        for (int i = 0; i < frameSize; ++i) {
            dst[i * 2 + 0] = (int32_t)(std::clamp(ch0[i], -1.0f, 1.0f) * 2147483647.0f);
            dst[i * 2 + 1] = (int32_t)(std::clamp(ch1[i], -1.0f, 1.0f) * 2147483647.0f);
        }
    } else if (m_codecContext->sample_fmt == AV_SAMPLE_FMT_S32P) {
        int32_t* dst0 = (int32_t*)m_frame->data[0];
        int32_t* dst1 = (m_config.channels > 1 && m_frame->data[1]) ? (int32_t*)m_frame->data[1] : dst0;
        for (int i = 0; i < frameSize; ++i) {
            dst0[i] = (int32_t)(std::clamp(ch0[i], -1.0f, 1.0f) * 2147483647.0f);
            dst1[i] = (int32_t)(std::clamp(ch1[i], -1.0f, 1.0f) * 2147483647.0f);
        }
    }

    m_frame->pts = pts;

    int ret = avcodec_send_frame(m_codecContext, m_frame);
    if (ret < 0 && ret != AVERROR(EAGAIN)) {
        std::cerr << "[AudioEncoder] avcodec_send_frame failed: " << ret << std::endl;
        return;
    }

    ProcessPackets();
}

void AudioEncoder::ProcessPackets() {
    if (!m_codecContext || !m_packet) return;

    while (avcodec_receive_packet(m_codecContext, m_packet) == 0) {
        m_packetsEncoded++;
        m_bytesEncoded += m_packet->size;

        if (m_packetCallback) {
            m_packetCallback(m_packet);
        }

        av_packet_unref(m_packet);
    }
}

bool AudioEncoder::Flush() {
    if (!m_codecContext) return false;

    int frameSize = m_frame->nb_samples;
    if (!m_bufferL.empty()) {
        for (int i = 0; i < frameSize; ++i) {
            m_scratchL[i] = (i < (int)m_bufferL.size()) ? m_bufferL[i] : 0.0f;
            m_scratchR[i] = (i < (int)m_bufferR.size()) ? m_bufferR[i] : 0.0f;
        }
        SendFrame(m_scratchL.data(), m_scratchR.data(), m_currentPts);
        m_bufferL.clear();
        m_bufferR.clear();
    }

    avcodec_send_frame(m_codecContext, nullptr);
    ProcessPackets();
    return true;
}

void AudioEncoder::Destroy() {
    if (m_codecContext) {
        Flush();
        avcodec_free_context(&m_codecContext);
    }

    if (m_frame) {
        av_frame_free(&m_frame);
    }
    if (m_packet) {
        av_packet_free(&m_packet);
    }

    m_codec = nullptr;
    m_bufferL.clear();
    m_bufferR.clear();
}

} // namespace gsr
