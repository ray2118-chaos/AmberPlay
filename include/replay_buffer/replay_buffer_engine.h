#pragma once
#include <vector>
#include <deque>
#include <mutex>
#include <string>
#include <functional>
#include <memory>
#include <thread>
#include <atomic>
#include <cstdint>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
}

namespace gsr {

struct SavedReplayInfo {
    std::string filePath;
    double durationSeconds = 0.0;
    int64_t fileSizeBytes = 0;
    bool success = false;
};

class ReplayBufferEngine {
public:
    using ReplaySavedCallback = std::function<void(const SavedReplayInfo& info)>;

    ReplayBufferEngine();
    ~ReplayBufferEngine();

    // Initialize buffer with maximum seconds capacity (e.g. 15 to 300 seconds)
    bool Init(int maxSeconds = 30);

    // Push live encoded packets into rolling RAM buffer
    void PushVideoPacket(const AVPacket* pkt, double timestamp);
    void PushAudioPacket(const AVPacket* pkt, double timestamp, int trackIndex = 0);

    // Save replay of the past 'seconds' (0 = full buffer) to disk asynchronously
    bool SaveReplayAsync(const std::string& outputPath, int seconds,
                         AVCodecContext* videoCodecCtx,
                         const std::vector<AVCodecContext*>& audioCodecContexts,
                         ReplaySavedCallback onSaved = nullptr,
                         const std::vector<std::string>& trackNames = {},
                         const std::string& tempDirectory = "");

    bool SaveReplayAsync(const std::string& outputPath, int seconds,
                         AVCodecContext* videoCodecCtx,
                         AVCodecContext* audioCodecCtx,
                         ReplaySavedCallback onSaved = nullptr);

    // Synchronous save
    bool SaveReplaySync(const std::string& outputPath, int seconds,
                        AVCodecContext* videoCodecCtx,
                        const std::vector<AVCodecContext*>& audioCodecContexts,
                        SavedReplayInfo* outInfo = nullptr,
                        const std::vector<std::string>& trackNames = {},
                        const std::string& tempDirectory = "");

    bool SaveReplaySync(const std::string& outputPath, int seconds,
                        AVCodecContext* videoCodecCtx,
                        AVCodecContext* audioCodecCtx,
                        SavedReplayInfo* outInfo = nullptr);

    void Clear();
    void WaitForPendingSaves();
    void Destroy();

    int GetMaxSeconds() const { return m_maxSeconds; }
    double GetCurrentBufferDuration() const;
    size_t GetTotalPacketsInMemory() const;
    size_t GetTotalMemoryUsageBytes() const;

private:
    struct StoredPacket {
        AVPacket* pkt = nullptr;
        double timestamp = 0.0;
        bool isVideo = false;
        bool isKeyframe = false;
        int trackIndex = 0;
    };

    void PruneOldPackets(double currentTime);

    int m_maxSeconds = 30;
    std::deque<StoredPacket> m_packets;
    mutable std::mutex m_mutex;
    size_t m_approxMemoryBytes = 0;

    struct PendingSave {
        std::thread thread;
        std::atomic<bool> done{ false };
    };
    std::vector<std::unique_ptr<PendingSave>> m_pendingSaves;
    std::mutex m_savesMutex;
};

} // namespace gsr
