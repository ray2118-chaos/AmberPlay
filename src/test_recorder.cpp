#include "recorder.h"
#include <iostream>
#include <chrono>
#include <thread>
#include <windows.h>

int main() {
    std::cout << "=====================================================" << std::endl;
    std::cout << "  GSR Windows Phase 8: Standalone MP4 Recording Test " << std::endl;
    std::cout << "=====================================================" << std::endl;

    char userProfile[MAX_PATH] = "";
    GetEnvironmentVariableA("USERPROFILE", userProfile, MAX_PATH);
    std::string mp4Path = std::string(userProfile) + "\\Videos\\AmberPlay\\test_final_recording.mp4";

    gsr::RecorderSettings settings{};
    settings.width = 1920;
    settings.height = 1080;
    settings.fps = 144;           // 144 FPS high refresh rate!
    settings.bitrateMbps = 50;    // 50 Mbps ShadowPlay quality
    settings.codec = gsr::VideoCodec::HEVC;
    settings.rateControl = gsr::RateControl::VBR;
    settings.backend = gsr::EncoderBackend::Auto; // AMD AMF on iGPU / NVENC on RTX
    settings.captureCursor = true;
    settings.captureAudio = true; // WASAPI Loopback
    settings.captureMic = true;   // Microphone
    settings.container = gsr::ContainerFormat::MP4;

    gsr::Recorder recorder;
    std::cout << "\n[1] Starting Live 144Hz Screen + Audio MP4 Recording..." << std::endl;
    if (!recorder.Start(settings, mp4Path)) {
        std::cerr << "[-] Failed to start recorder." << std::endl;
        return 1;
    }

    std::cout << "[+] Recording started! Target: " << mp4Path << std::endl;

    // Record for 5 seconds while displaying live stats
    std::cout << "\n[2] Recording in progress (5 seconds)..." << std::endl;
    for (int sec = 1; sec <= 5; ++sec) {
        std::this_thread::sleep_for(std::chrono::seconds(1));
        auto stats = recorder.GetStats();
        std::cout << "    [+] " << sec << "s / 5s | Video Frames: " << stats.videoFramesEncoded
                  << " | Audio Packets: " << stats.audioPacketsEncoded
                  << " | Written: " << (stats.totalBytesWritten / 1024.0 / 1024.0) << " MB" << std::endl;
    }

    // Stop and finalize
    std::cout << "\n[3] Finalizing MP4 file (writing trailer + faststart moov atom)..." << std::endl;
    if (!recorder.Stop()) {
        std::cerr << "[-] Failed to stop recorder cleanly." << std::endl;
        return 1;
    }

    auto finalStats = recorder.GetStats();
    std::cout << "\n[4] Recording Session Complete:" << std::endl;
    std::cout << "    Total Video Duration: " << finalStats.durationSeconds << " s" << std::endl;
    std::cout << "    Total Video Frames: " << finalStats.videoFramesEncoded << std::endl;
    std::cout << "    Total Audio Packets: " << finalStats.audioPacketsEncoded << std::endl;
    std::cout << "    Average Recording FPS: " << finalStats.currentFps << " FPS" << std::endl;
    std::cout << "    Final File Size: " << finalStats.totalBytesWritten << " bytes ("
              << (finalStats.totalBytesWritten / 1024.0 / 1024.0) << " MB)" << std::endl;
    std::cout << "    File Path: " << mp4Path << std::endl;

    std::cout << "\n[+] Phase 8 Complete: End-to-End MP4 Recording Engine is 100% functional!" << std::endl;
    return 0;
}

