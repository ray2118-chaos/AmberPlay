#include "replay_buffer/replay_buffer_engine.h"
#include "muxer/muxer.h"
#include <iostream>
#include <filesystem>
#include <chrono>
#include <thread>
#include <iomanip>

namespace gsr {

ReplayBufferEngine::ReplayBufferEngine() = default;

ReplayBufferEngine::~ReplayBufferEngine() {
    Destroy();
}

bool ReplayBufferEngine::Init(int maxSeconds) {
    Clear();
    m_maxSeconds = maxSeconds > 0 ? maxSeconds : 30;
    return true;
}

void ReplayBufferEngine::PushVideoPacket(const AVPacket* inPkt, double timestamp) {
    if (!inPkt || !inPkt->data || inPkt->size <= 0) return;

    StoredPacket sp;
    sp.pkt = av_packet_alloc();
    if (!sp.pkt) return;

    if (av_new_packet(sp.pkt, inPkt->size) < 0) {
        av_packet_free(&sp.pkt);
        return;
    }

    memcpy(sp.pkt->data, inPkt->data, inPkt->size);
    av_packet_copy_props(sp.pkt, inPkt);
    sp.pkt->pts = inPkt->pts;
    sp.pkt->dts = inPkt->dts;
    sp.timestamp = timestamp;
    sp.isVideo = true;
    sp.isKeyframe = (inPkt->flags & AV_PKT_FLAG_KEY) != 0;

    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_approxMemoryBytes += inPkt->size + sizeof(StoredPacket);
        m_packets.push_back(sp);
        PruneOldPackets(timestamp);
    }
}

void ReplayBufferEngine::PushAudioPacket(const AVPacket* inPkt, double timestamp, int trackIndex) {
    if (!inPkt || !inPkt->data || inPkt->size <= 0) return;

    StoredPacket sp;
    sp.pkt = av_packet_alloc();
    if (!sp.pkt) return;

    if (av_new_packet(sp.pkt, inPkt->size) < 0) {
        av_packet_free(&sp.pkt);
        return;
    }

    memcpy(sp.pkt->data, inPkt->data, inPkt->size);
    av_packet_copy_props(sp.pkt, inPkt);
    sp.pkt->pts = inPkt->pts;
    sp.pkt->dts = inPkt->dts;
    sp.timestamp = timestamp;
    sp.isVideo = false;
    sp.isKeyframe = false;
    sp.trackIndex = trackIndex;

    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_approxMemoryBytes += inPkt->size + sizeof(StoredPacket);
        m_packets.push_back(sp);
    }
}

void ReplayBufferEngine::PruneOldPackets(double currentTime) {
    double earliestNeeded = currentTime - (double)m_maxSeconds;
    if (earliestNeeded <= 0.0) return;

    // Find the latest video keyframe with timestamp <= earliestNeeded.
    // Every packet before that keyframe is no longer needed to decode
    // any clip within the last m_maxSeconds.
    size_t lastKeyframeIdxBeforeEarliest = (size_t)-1;
    for (size_t i = 0; i < m_packets.size(); ++i) {
        if (m_packets[i].timestamp > earliestNeeded) {
            break;
        }
        if (m_packets[i].isVideo && m_packets[i].isKeyframe) {
            lastKeyframeIdxBeforeEarliest = i;
        }
    }

    if (lastKeyframeIdxBeforeEarliest != (size_t)-1 && lastKeyframeIdxBeforeEarliest > 0) {
        for (size_t i = 0; i < lastKeyframeIdxBeforeEarliest; ++i) {
            auto& sp = m_packets.front();
            if (sp.pkt) {
                if (m_approxMemoryBytes >= (size_t)sp.pkt->size + sizeof(StoredPacket)) {
                    m_approxMemoryBytes -= sp.pkt->size + sizeof(StoredPacket);
                } else {
                    m_approxMemoryBytes = 0;
                }
                av_packet_free(&sp.pkt);
            }
            m_packets.pop_front();
        }
    }
}

bool ReplayBufferEngine::SaveReplaySync(const std::string& outputPath, int seconds,
                                        AVCodecContext* videoCodecCtx,
                                        AVCodecContext* audioCodecCtx,
                                        SavedReplayInfo* outInfo) {
    std::vector<AVCodecContext*> aCtxs;
    if (audioCodecCtx) aCtxs.push_back(audioCodecCtx);
    return SaveReplaySync(outputPath, seconds, videoCodecCtx, aCtxs, outInfo);
}

bool ReplayBufferEngine::SaveReplaySync(const std::string& outputPath, int seconds,
                                        AVCodecContext* videoCodecCtx,
                                        const std::vector<AVCodecContext*>& audioCodecContexts,
                                        SavedReplayInfo* outInfo,
                                        const std::vector<std::string>& trackNames,
                                        const std::string& tempDirectory) {
    std::vector<StoredPacket> slice;
    double clipStartTime = 0.0;
    double latestTime = 0.0;

    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (m_packets.empty() || !videoCodecCtx) {
            return false;
        }

        latestTime = m_packets.back().timestamp;
        double targetStart = (seconds <= 0 || seconds > m_maxSeconds) ? 0.0 : (latestTime - (double)seconds);
        if (targetStart < 0.0) targetStart = 0.0;

        // Find the closest video keyframe at or before targetStart
        size_t keyframeIdx = (size_t)-1;
        for (size_t i = 0; i < m_packets.size(); ++i) {
            if (m_packets[i].isVideo && m_packets[i].isKeyframe) {
                if (m_packets[i].timestamp <= targetStart || keyframeIdx == (size_t)-1) {
                    keyframeIdx = i;
                }
                if (m_packets[i].timestamp > targetStart && keyframeIdx != (size_t)-1) {
                    break;
                }
            }
        }

        if (keyframeIdx == (size_t)-1) {
            std::cerr << "[-] [ReplayBufferEngine] No keyframe found in buffer!" << std::endl;
            return false;
        }

        clipStartTime = m_packets[keyframeIdx].timestamp;

        // Clone all packets: video from keyframeIdx onwards, audio matching clipStartTime
        slice.reserve(m_packets.size());
        for (size_t i = 0; i < m_packets.size(); ++i) {
            const auto& orig = m_packets[i];
            if (orig.isVideo) {
                if (i < keyframeIdx) continue;
            } else {
                if (orig.timestamp < (clipStartTime - 0.02)) continue;
            }

            StoredPacket copy;
            copy.pkt = av_packet_alloc();
            if (copy.pkt && av_new_packet(copy.pkt, orig.pkt->size) >= 0) {
                memcpy(copy.pkt->data, orig.pkt->data, orig.pkt->size);
                av_packet_copy_props(copy.pkt, orig.pkt);
                copy.pkt->pts = orig.pkt->pts;
                copy.pkt->dts = orig.pkt->dts;
                copy.timestamp = orig.timestamp;
                copy.isVideo = orig.isVideo;
                copy.isKeyframe = orig.isKeyframe;
                copy.trackIndex = orig.trackIndex;
                slice.push_back(copy);
            } else {
                if (copy.pkt) av_packet_free(&copy.pkt);
            }
        }
    }

    // Now write out to disk outside the lock
    int64_t videoBasePts = -1;
    int64_t videoBaseDts = -1;
    double videoBaseTime = 0.0;

    std::vector<int64_t> audioBasePts(audioCodecContexts.size(), -1);
    std::vector<double> audioBaseTimes(audioCodecContexts.size(), 0.0);

    for (const auto& sp : slice) {
        if (sp.isVideo && videoBasePts < 0) {
            videoBasePts = sp.pkt->pts;
            videoBaseDts = sp.pkt->dts;
            videoBaseTime = sp.timestamp;
        }
        if (!sp.isVideo && sp.trackIndex >= 0 && sp.trackIndex < (int)audioBasePts.size()) {
            if (audioBasePts[sp.trackIndex] < 0) {
                audioBasePts[sp.trackIndex] = sp.pkt->pts;
                audioBaseTimes[sp.trackIndex] = sp.timestamp;
            }
        }
    }

    if (videoBasePts < 0) {
        for (auto& sp : slice) av_packet_free(&sp.pkt);
        return false;
    }

    // Ensure output parent directory exists
    std::filesystem::path outP(outputPath);
    if (outP.has_parent_path()) {
        std::error_code dirEc;
        std::filesystem::create_directories(outP.parent_path(), dirEc);
    }

    // Use tempDirectory for atomic staging write when configured
    std::string writePath = outputPath;
    bool usingTempFile = false;
    if (!tempDirectory.empty()) {
        std::error_code ecTmp;
        std::filesystem::path tmpDir(tempDirectory);
        std::filesystem::create_directories(tmpDir, ecTmp);
        if (!ecTmp) {
            std::filesystem::path tmpFile = tmpDir / (outP.stem().string() + ".tmp" + outP.extension().string());
            writePath = tmpFile.string();
            usingTempFile = true;
        }
    }

    Muxer muxer;
    ContainerFormat containerFmt = ContainerFormat::MP4;
    {
        std::string ext = outP.extension().string();
        std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return (char)::tolower(c); });
        if (ext == ".mkv") containerFmt = ContainerFormat::MKV;
        else if (ext == ".mov") containerFmt = ContainerFormat::MOV;
        else if (ext == ".webm") containerFmt = ContainerFormat::WebM;
        else if (ext == ".ts") containerFmt = ContainerFormat::MPEGTS;
    }

    if (!muxer.Init(writePath, videoCodecCtx, audioCodecContexts, containerFmt, trackNames)) {
        std::cerr << "[-] [ReplayBufferEngine] Failed to init muxer for: " << writePath << std::endl;
        for (auto& sp : slice) av_packet_free(&sp.pkt);
        return false;
    }

    std::vector<int64_t> audioOffsetUnits(audioCodecContexts.size(), 0);
    for (size_t t = 0; t < audioCodecContexts.size(); ++t) {
        if (audioBasePts[t] >= 0 && audioCodecContexts[t]) {
            double offsetSec = audioBaseTimes[t] - videoBaseTime;
            if (offsetSec > 0.0) {
                audioOffsetUnits[t] = (int64_t)(offsetSec * audioCodecContexts[t]->sample_rate);
            }
        }
    }

    for (auto& sp : slice) {
        if (sp.isVideo) {
            sp.pkt->pts -= videoBasePts;
            sp.pkt->dts -= videoBaseDts;
            if (sp.pkt->dts > sp.pkt->pts) {
                sp.pkt->dts = sp.pkt->pts;
            }
            muxer.WriteVideoPacket(sp.pkt);
        } else if (sp.trackIndex >= 0 && sp.trackIndex < (int)audioCodecContexts.size() && audioBasePts[sp.trackIndex] >= 0) {
            sp.pkt->pts = (sp.pkt->pts - audioBasePts[sp.trackIndex]) + audioOffsetUnits[sp.trackIndex];
            sp.pkt->dts = sp.pkt->pts;
            muxer.WriteAudioPacket(sp.pkt, sp.trackIndex);
        }
        av_packet_free(&sp.pkt);
    }
    slice.clear();

    muxer.Finalize();

    // Move staged temp file to final outputPath (handles cross-volume fallback via copy+remove)
    if (usingTempFile) {
        std::error_code mvEc;
        std::filesystem::rename(writePath, outputPath, mvEc);
        if (mvEc) {
            std::error_code cpEc;
            std::filesystem::copy_file(writePath, outputPath, std::filesystem::copy_options::overwrite_existing, cpEc);
            std::error_code rmEc;
            std::filesystem::remove(writePath, rmEc);
        }
    }

    SavedReplayInfo info;
    info.filePath = outputPath;
    info.durationSeconds = latestTime - clipStartTime;
    std::error_code ec;
    info.fileSizeBytes = std::filesystem::file_size(outputPath, ec);
    info.success = (!ec && info.fileSizeBytes > 0);

    if (outInfo) {
        *outInfo = info;
    }

    std::cout << "[+] [ReplayBufferEngine] Replay saved successfully (" << audioCodecContexts.size() << " audio tracks): "
              << outputPath << " (" << std::fixed << std::setprecision(2)
              << info.durationSeconds << "s, "
              << (info.fileSizeBytes / 1024) << " KB)" << std::endl;

    return info.success;
}

bool ReplayBufferEngine::SaveReplayAsync(const std::string& outputPath, int seconds,
                                        AVCodecContext* videoCodecCtx,
                                        const std::vector<AVCodecContext*>& audioCodecContexts,
                                        ReplaySavedCallback onSaved,
                                        const std::vector<std::string>& trackNames,
                                        const std::string& tempDirectory) {
    // Reap completed save threads cleanly before spawning a new one
    std::lock_guard<std::mutex> lock(m_savesMutex);
    for (auto it = m_pendingSaves.begin(); it != m_pendingSaves.end(); ) {
        if ((*it)->done.load()) {
            if ((*it)->thread.joinable()) (*it)->thread.join();
            it = m_pendingSaves.erase(it);
        } else {
            ++it;
        }
    }

    auto ps = std::make_unique<PendingSave>();
    PendingSave* rawPs = ps.get();
    ps->thread = std::thread([this, rawPs, outputPath, seconds, videoCodecCtx, audioCodecContexts, onSaved, trackNames, tempDirectory]() {
        SavedReplayInfo info;
        SaveReplaySync(outputPath, seconds, videoCodecCtx, audioCodecContexts, &info, trackNames, tempDirectory);
        if (onSaved) {
            onSaved(info);
        }
        rawPs->done.store(true);
    });
    m_pendingSaves.push_back(std::move(ps));
    return true;
}

void ReplayBufferEngine::WaitForPendingSaves() {
    std::vector<std::unique_ptr<PendingSave>> saves;
    {
        std::lock_guard<std::mutex> lock(m_savesMutex);
        saves.swap(m_pendingSaves);
    }
    for (auto& ps : saves) {
        if (ps && ps->thread.joinable()) {
            ps->thread.join();
        }
    }
}

bool ReplayBufferEngine::SaveReplayAsync(const std::string& outputPath, int seconds,
                                        AVCodecContext* videoCodecCtx,
                                        AVCodecContext* audioCodecCtx,
                                        ReplaySavedCallback onSaved) {
    std::vector<AVCodecContext*> aCtxs;
    if (audioCodecCtx) aCtxs.push_back(audioCodecCtx);
    return SaveReplayAsync(outputPath, seconds, videoCodecCtx, aCtxs, onSaved);
}

double ReplayBufferEngine::GetCurrentBufferDuration() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_packets.size() < 2) return 0.0;
    return m_packets.back().timestamp - m_packets.front().timestamp;
}

size_t ReplayBufferEngine::GetTotalPacketsInMemory() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_packets.size();
}

size_t ReplayBufferEngine::GetTotalMemoryUsageBytes() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_approxMemoryBytes;
}

void ReplayBufferEngine::Clear() {
    std::lock_guard<std::mutex> lock(m_mutex);
    for (auto& sp : m_packets) {
        if (sp.pkt) {
            av_packet_free(&sp.pkt);
        }
    }
    m_packets.clear();
    m_approxMemoryBytes = 0;
}

void ReplayBufferEngine::Destroy() {
    WaitForPendingSaves();
    Clear();
}

} // namespace gsr

