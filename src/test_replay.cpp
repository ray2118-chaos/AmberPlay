#include "recorder.h"
#include <iostream>
#include <iomanip>
#include <thread>
#include <chrono>
#include <atomic>
#include <filesystem>
#include <objbase.h>

int main() {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);

    std::cout << "============================================================" << std::endl;
    std::cout << "  GSR Windows Native - Phase 9 Instant Replay Buffer Test   " << std::endl;
    std::cout << "============================================================" << std::endl;

    gsr::Recorder recorder;
    gsr::RecorderSettings settings{};
    settings.fps = 144; // Test with high refresh rate (144Hz)
    settings.bitrateMbps = 40;
    settings.codec = gsr::VideoCodec::HEVC;
    settings.rateControl = gsr::RateControl::VBR;
    settings.backend = gsr::EncoderBackend::Auto;
    settings.captureCursor = true;
    settings.captureAudio = true;
    settings.captureMic = false;
    settings.container = gsr::ContainerFormat::MP4;

    char userProfile[MAX_PATH] = "";
    GetEnvironmentVariableA("USERPROFILE", userProfile, MAX_PATH);
    std::string testReplayPath = std::string(userProfile) + "\\Videos\\AmberPlay\\test_replay_clip.mp4";

    // Clean up previous test file if exists
    if (std::filesystem::exists(testReplayPath)) {
        std::filesystem::remove(testReplayPath);
    }

    // 1. Start Replay Buffer in RAM (capacity = 10 seconds)
    std::cout << "\n[1] Starting rolling Instant Replay Buffer (Capacity: 10 seconds)..." << std::endl;
    if (!recorder.StartReplayBuffer(settings, 10)) {
        std::cerr << "[-] Failed to start Instant Replay Buffer!" << std::endl;
        CoUninitialize();
        return 1;
    }

    std::cout << "[+] Replay Buffer is running live in RAM!" << std::endl;

    // 2. Accumulate frames in RAM for 6 seconds
    std::cout << "\n[2] Accumulating frames in rolling RAM buffer for 6 seconds..." << std::endl;
    for (int i = 1; i <= 6; ++i) {
        std::this_thread::sleep_for(std::chrono::seconds(1));
        double dur = recorder.GetReplayBufferDuration();
        size_t memBytes = recorder.GetReplayBufferMemoryBytes();
        std::cout << "    [Live T=" << i << "s] Buffer Duration: "
                  << std::fixed << std::setprecision(2) << dur
                  << "s | RAM: " << (memBytes / 1024 / 1024) << " MB" << std::endl;
    }

    // 3. Trigger Asynchronous Save of past 4 seconds
    std::cout << "\n[3] Triggering Asynchronous Replay Save (Last 4 seconds) to: " << testReplayPath << std::endl;
    std::atomic<bool> saveCompleted{ false };
    gsr::SavedReplayInfo savedInfo{};

    bool saveTriggered = recorder.SaveInstantReplay(4, testReplayPath, [&](const gsr::SavedReplayInfo& info) {
        savedInfo = info;
        saveCompleted = true;
        std::cout << "\n>>> [CALLBACK RECEIVED] Replay Saved Callback Fired! <<<" << std::endl;
        std::cout << "    Path: " << info.filePath << std::endl;
        std::cout << "    Duration: " << std::fixed << std::setprecision(2) << info.durationSeconds << " s" << std::endl;
        std::cout << "    Size: " << (info.fileSizeBytes / 1024) << " KB" << std::endl;
        std::cout << "    Success: " << (info.success ? "YES" : "NO") << std::endl;
    });

    if (!saveTriggered) {
        std::cerr << "[-] SaveInstantReplay failed to trigger!" << std::endl;
    } else {
        std::cout << "[+] SaveInstantReplay dispatched to background worker thread." << std::endl;
    }

    // 4. Continue live recording for 3 more seconds to prove no freezing
    std::cout << "\n[4] Continuing live buffer recording for 3 more seconds (verifying non-blocking capture)..." << std::endl;
    for (int i = 7; i <= 9; ++i) {
        std::this_thread::sleep_for(std::chrono::seconds(1));
        double dur = recorder.GetReplayBufferDuration();
        size_t memBytes = recorder.GetReplayBufferMemoryBytes();
        std::cout << "    [Live T=" << i << "s] Buffer Duration: "
                  << std::fixed << std::setprecision(2) << dur
                  << "s | RAM: " << (memBytes / 1024 / 1024) << " MB" << std::endl;
    }

    // Wait for save callback if not done yet
    int waitMs = 0;
    while (!saveCompleted && waitMs < 5000) {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        waitMs += 100;
    }

    // 5. Stop Replay Buffer
    std::cout << "\n[5] Stopping Instant Replay Buffer..." << std::endl;
    recorder.StopReplayBuffer();
    std::cout << "[+] Replay Buffer stopped successfully." << std::endl;

    // 6. Verify Results
    std::cout << "\n============================================================" << std::endl;
    std::cout << "                       TEST RESULTS                         " << std::endl;
    std::cout << "============================================================" << std::endl;

    if (std::filesystem::exists(testReplayPath)) {
        auto fileSize = std::filesystem::file_size(testReplayPath);
        std::cout << "[PASS] Replay file exists on disk: " << testReplayPath << std::endl;
        std::cout << "[PASS] File size: " << fileSize << " bytes (" << (fileSize / 1024) << " KB)" << std::endl;
        if (fileSize > 50000 && saveCompleted) {
            std::cout << "\n>>> ALL REPLAY BUFFER CHECKS PASSED SUCCESSFULLY! <<<" << std::endl;
        } else {
            std::cerr << "[-] File size too small or callback did not complete." << std::endl;
        }
    } else {
        std::cerr << "[-] Replay file was NOT created!" << std::endl;
    }

    recorder.Destroy();
    CoUninitialize();
    return 0;
}

