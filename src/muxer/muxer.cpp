#include "muxer/muxer.h"
#include <iostream>

namespace gsr {

Muxer::Muxer() = default;

Muxer::~Muxer() {
    Destroy();
}

bool Muxer::Init(const std::string& outputPath,
                 AVCodecContext* videoCodecCtx,
                 AVCodecContext* audioCodecCtx,
                 ContainerFormat format) {
    std::vector<AVCodecContext*> aCtxs;
    if (audioCodecCtx) aCtxs.push_back(audioCodecCtx);
    return Init(outputPath, videoCodecCtx, aCtxs, format);
}

bool Muxer::Init(const std::string& outputPath,
                 AVCodecContext* videoCodecCtx,
                 const std::vector<AVCodecContext*>& audioCodecContexts,
                 ContainerFormat format,
                 const std::vector<std::string>& trackNames) {
    Destroy();

    m_outputPath = outputPath;
    m_format = format;

    const char* formatName = "mp4";
    switch (format) {
    case ContainerFormat::MKV:    formatName = "matroska"; break;
    case ContainerFormat::MOV:    formatName = "mov"; break;
    case ContainerFormat::WebM:   formatName = "webm"; break;
    case ContainerFormat::MPEGTS: formatName = "mpegts"; break;
    case ContainerFormat::MP4:
    default:                      formatName = "mp4"; break;
    }
    int ret = avformat_alloc_output_context2(&m_formatContext, nullptr, formatName, outputPath.c_str());
    if (ret < 0 || !m_formatContext) {
        std::cerr << "[Muxer] avformat_alloc_output_context2 failed: " << ret << std::endl;
        return false;
    }

    // 1. Setup Video Stream
    if (videoCodecCtx) {
        m_videoStream = avformat_new_stream(m_formatContext, nullptr);
        if (!m_videoStream) {
            std::cerr << "[Muxer] Failed to allocate video stream." << std::endl;
            return false;
        }

        m_videoStream->id = 0;
        ret = avcodec_parameters_from_context(m_videoStream->codecpar, videoCodecCtx);
        if (ret < 0) {
            std::cerr << "[Muxer] avcodec_parameters_from_context (video) failed: " << ret << std::endl;
            return false;
        }

        m_videoStream->time_base = videoCodecCtx->time_base;
        m_videoStream->avg_frame_rate = videoCodecCtx->framerate;
        m_videoTimeBase = videoCodecCtx->time_base;
    }

    // 2. Setup Multiple Audio Streams (up to 6 tracks)
    m_audioStreams.clear();
    m_audioTimeBases.clear();

    for (size_t i = 0; i < audioCodecContexts.size(); ++i) {
        AVCodecContext* aCtx = audioCodecContexts[i];
        if (!aCtx) continue;

        AVStream* aStream = avformat_new_stream(m_formatContext, nullptr);
        if (!aStream) {
            std::cerr << "[Muxer] Failed to allocate audio stream " << i << std::endl;
            continue;
        }

        aStream->id = (int)m_formatContext->nb_streams - 1;
        ret = avcodec_parameters_from_context(aStream->codecpar, aCtx);
        if (ret < 0) {
            std::cerr << "[Muxer] avcodec_parameters_from_context (audio " << i << ") failed: " << ret << std::endl;
            continue;
        }

        aStream->time_base = aCtx->time_base;

        // Label stream metadata with title (Premiere Pro / DaVinci Resolve track name)
        if (i < trackNames.size() && !trackNames[i].empty()) {
            av_dict_set(&aStream->metadata, "title", trackNames[i].c_str(), 0);
            av_dict_set(&aStream->metadata, "handler_name", trackNames[i].c_str(), 0);
        }

        m_audioStreams.push_back(aStream);
        m_audioTimeBases.push_back(aCtx->time_base);
    }

    // 3. Configure Container Flags (Faststart / Fragmented recovery)
    if (format == ContainerFormat::MP4 || format == ContainerFormat::MOV) {
        av_opt_set(m_formatContext->priv_data, "movflags", "+faststart", 0);
    }

    // 4. Open destination file
    ret = avio_open(&m_formatContext->pb, outputPath.c_str(), AVIO_FLAG_WRITE);
    if (ret < 0) {
        std::cerr << "[Muxer] avio_open failed for '" << outputPath << "': " << ret << std::endl;
        return false;
    }

    // 5. Write file header
    AVDictionary* options = nullptr;
    av_dict_set(&options, "strict", "experimental", 0);
    ret = avformat_write_header(m_formatContext, &options);
    av_dict_free(&options);

    if (ret < 0) {
        std::cerr << "[Muxer] avformat_write_header failed: " << ret << std::endl;
        avio_closep(&m_formatContext->pb);
        return false;
    }

    m_isOpen = true;
    m_headerWritten = true;
    m_bytesWritten = 0;

    return true;
}

bool Muxer::WriteVideoPacket(AVPacket* pkt) {
    if (!m_isOpen || !m_formatContext || !m_videoStream || !pkt)
        return false;

    std::lock_guard<std::mutex> lock(m_muxMutex);

    // Rescale packet timestamps from encoder timebase to stream timebase
    av_packet_rescale_ts(pkt, m_videoTimeBase, m_videoStream->time_base);
    pkt->stream_index = m_videoStream->index;

    m_bytesWritten += pkt->size;

    int ret = av_interleaved_write_frame(m_formatContext, pkt);
    return ret >= 0;
}

bool Muxer::WriteAudioPacket(AVPacket* pkt, int trackIndex) {
    if (!m_isOpen || !m_formatContext || !pkt)
        return false;
    if (trackIndex < 0 || trackIndex >= (int)m_audioStreams.size())
        return false;

    AVStream* st = m_audioStreams[trackIndex];
    if (!st) return false;

    std::lock_guard<std::mutex> lock(m_muxMutex);

    // Rescale packet timestamps from audio timebase to stream timebase
    av_packet_rescale_ts(pkt, m_audioTimeBases[trackIndex], st->time_base);
    pkt->stream_index = st->index;

    m_bytesWritten += pkt->size;

    int ret = av_interleaved_write_frame(m_formatContext, pkt);
    return ret >= 0;
}

bool Muxer::Finalize() {
    if (!m_isOpen || !m_formatContext) return false;

    std::lock_guard<std::mutex> lock(m_muxMutex);

    if (m_headerWritten) {
        av_write_trailer(m_formatContext);
        m_headerWritten = false;
    }

    if (m_formatContext->pb) {
        avio_closep(&m_formatContext->pb);
    }

    avformat_free_context(m_formatContext);
    m_formatContext = nullptr;
    m_videoStream = nullptr;
    m_audioStreams.clear();
    m_audioTimeBases.clear();
    m_isOpen = false;

    return true;
}

void Muxer::Destroy() {
    Finalize();
}

} // namespace gsr

