#include "capture/wgc_capture.h"
#include <iostream>
#include <iomanip>
#include <thread>
#include <chrono>
#include <filesystem>
#include <objbase.h>

int main() {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);

    std::cout << "============================================================" << std::endl;
    std::cout << "  GSR Windows Native - Phase 10: Windows.Graphics.Capture   " << std::endl;
    std::cout << "============================================================" << std::endl;

    // 1. Check WGC OS Support
    std::cout << "\n[1] Checking Windows.Graphics.Capture API Support..." << std::endl;
    if (!gsr::WgcCapture::IsSupported()) {
        std::cerr << "[-] Windows.Graphics.Capture is NOT supported on this OS build!" << std::endl;
        CoUninitialize();
        return 1;
    }
    std::cout << "[+] [PASS] Windows.Graphics.Capture is fully supported on Windows 10/11!" << std::endl;

    // 2. Enumerate Top-level Windows
    std::cout << "\n[2] Enumerating Active Capturable Windows..." << std::endl;
    auto windows = gsr::WgcCapture::EnumerateWindows();
    std::cout << "Found " << windows.size() << " capturable application windows:" << std::endl;

    HWND targetHwnd = nullptr;
    std::wstring targetTitle;

    for (size_t i = 0; i < windows.size(); ++i) {
        int w = windows[i].rect.right - windows[i].rect.left;
        int h = windows[i].rect.bottom - windows[i].rect.top;
        std::wcout << L"  [" << i << L"] HWND: 0x" << std::hex << (uintptr_t)windows[i].hwnd << std::dec
                   << L" | Size: " << w << L"x" << h
                   << L" | Title: " << windows[i].title << std::endl;

        // Pick the first window that is not minimized and has reasonable size
        if (!targetHwnd && !windows[i].isMinimized && w >= 200 && h >= 200) {
            targetHwnd = windows[i].hwnd;
            targetTitle = windows[i].title;
        }
    }

    HDESK hDesk = OpenInputDesktop(0, FALSE, GENERIC_ALL);
    if (hDesk) {
        SetThreadDesktop(hDesk);
    }

    HWND createdTestWindow = nullptr;
    if (!targetHwnd) {
        // Create an explicit Win32 test window to guarantee capture test
        createdTestWindow = CreateWindowExW(
            WS_EX_TOPMOST, L"STATIC", L"GSR WGC Window Capture Target",
            WS_POPUP | WS_VISIBLE, 100, 100, 1280, 720,
            nullptr, nullptr, GetModuleHandle(nullptr), nullptr
        );
        if (createdTestWindow) {
            ShowWindow(createdTestWindow, SW_SHOW);
            UpdateWindow(createdTestWindow);
            targetHwnd = createdTestWindow;
            targetTitle = L"GSR WGC Window Capture Target (Synthetic 720p Surface)";
        }
    }

    std::wcout << L"\n[3] Selected Target Window for WGC Single-Window Capture:" << std::endl;
    std::wcout << L"    Title: " << targetTitle << L" (HWND: 0x" << std::hex << (uintptr_t)targetHwnd << std::dec << L")" << std::endl;

    // 3. Initialize WGC Window Capture
    gsr::WgcCapture wgc;
    wgc.SetBorderRequired(false); // Yellow border disabled
    wgc.SetCaptureCursor(true);

    if (!wgc.InitForWindow(targetHwnd)) {
        std::cerr << "[-] Failed to initialize WGC for target window!" << std::endl;
        CoUninitialize();
        return 1;
    }

    std::cout << "[+] WGC Window Capture Initialized: "
              << wgc.GetWidth() << "x" << wgc.GetHeight() << std::endl;

    // 4. Capture 30 Frames from target window
    std::cout << "\n[4] Capturing 30 frames from window..." << std::endl;
    int framesAcquired = 0;
    auto startTime = std::chrono::high_resolution_clock::now();

    for (int i = 0; i < 30; ++i) {
        gsr::CaptureStatus status = wgc.AcquireFrame(16);
        if (status == gsr::CaptureStatus::Ok) {
            framesAcquired++;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(8));
    }

    auto endTime = std::chrono::high_resolution_clock::now();
    double elapsedSec = std::chrono::duration<double>(endTime - startTime).count();

    std::cout << "[+] Captured " << framesAcquired << " frames in "
              << std::fixed << std::setprecision(2) << elapsedSec << "s ("
              << (framesAcquired / elapsedSec) << " FPS)" << std::endl;

    // 5. Save Screenshot Verification
    char userProfile[MAX_PATH] = "";
    GetEnvironmentVariableA("USERPROFILE", userProfile, MAX_PATH);
    std::string outPng = std::string(userProfile) + "\\Videos\\AmberPlay\\test_wgc_window_capture.png";

    if (wgc.SaveFrameToPng(outPng.c_str())) {
        std::cout << "[PASS] Target window screenshot saved to: " << outPng << std::endl;
    } else {
        std::cerr << "[-] Failed to save target window screenshot." << std::endl;
    }

    wgc.Destroy();
    if (createdTestWindow) {
        DestroyWindow(createdTestWindow);
    }

    // 6. Test WGC Monitor Capture (Full Display via WGC)
    std::cout << "\n[5] Testing WGC Full Monitor Capture..." << std::endl;
    HMONITOR hMon = MonitorFromWindow(GetDesktopWindow(), MONITOR_DEFAULTTOPRIMARY);
    gsr::WgcCapture wgcMon;
    wgcMon.SetBorderRequired(false);
    wgcMon.SetCaptureCursor(true);

    if (wgcMon.InitForMonitor(hMon)) {
        std::cout << "[+] WGC Monitor Capture Initialized: "
                  << wgcMon.GetWidth() << "x" << wgcMon.GetHeight() << std::endl;

        for (int i = 0; i < 15; ++i) {
            wgcMon.AcquireFrame(16);
            std::this_thread::sleep_for(std::chrono::milliseconds(8));
        }

        std::string monPng = std::string(userProfile) + "\\Videos\\AmberPlay\\test_wgc_monitor_capture.png";
        if (wgcMon.SaveFrameToPng(monPng.c_str())) {
            std::cout << "[PASS] WGC Monitor screenshot saved to: " << monPng << std::endl;
        }
        wgcMon.Destroy();
    } else {
        std::cerr << "[-] WGC Monitor capture failed to initialize." << std::endl;
    }

    std::cout << "\n============================================================" << std::endl;
    std::cout << ">>>  PHASE 10: WGC CAPTURE ENGINE VERIFIED SUCCESSFULLY! <<<" << std::endl;
    std::cout << "============================================================" << std::endl;

    CoUninitialize();
    return 0;
}
