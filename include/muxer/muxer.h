#pragma once
#include <string>
#include <vector>
#include <mutex>
#include <cstdint>

extern "C" {
#include <libavformat/avformat.h>
#include <libavcodec/avcodec.h>
#include <libavutil/opt.h>
}

namespace gsr {

enum class ContainerFormat {
    MP4,
    MKV,
    MOV,
    WebM,
    MPEGTS
};

class Muxer {
public:
    Muxer();
    ~Muxer();

    // Initialize container file with video and multiple audio codec contexts (up to 6 tracks)
    bool Init(const std::string& outputPath,
              AVCodecContext* videoCodecCtx,
              const std::vector<AVCodecContext*>& audioCodecContexts,
              ContainerFormat format = ContainerFormat::MP4,
              const std::vector<std::string>& trackNames = {});

    // Overload for single audio track
    bool Init(const std::string& outputPath,
              AVCodecContext* videoCodecCtx,
              AVCodecContext* audioCodecCtx = nullptr,
              ContainerFormat format = ContainerFormat::MP4);

    // Write video packet (thread-safe, handles timestamp rescaling)
    bool WriteVideoPacket(AVPacket* pkt);

    // Write audio packet to specific audio track (0..N-1)
    bool WriteAudioPacket(AVPacket* pkt, int trackIndex = 0);

    // Finalize recording and write trailer
    bool Finalize();

    bool IsOpen() const { return m_isOpen; }
    const std::string& GetFilePath() const { return m_outputPath; }
    int64_t GetTotalBytesWritten() const { return m_bytesWritten; }
    size_t GetAudioStreamCount() const { return m_audioStreams.size(); }

    void Destroy();

private:
    std::string m_outputPath;
    ContainerFormat m_format = ContainerFormat::MP4;

    AVFormatContext* m_formatContext = nullptr;
    AVStream* m_videoStream = nullptr;
    std::vector<AVStream*> m_audioStreams;

    AVRational m_videoTimeBase{ 1, 1000 };
    std::vector<AVRational> m_audioTimeBases;

    std::mutex m_muxMutex;
    bool m_isOpen = false;
    bool m_headerWritten = false;
    int64_t m_bytesWritten = 0;
};

} // namespace gsr

