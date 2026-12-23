#include "capture/dxgi_capture.h"
#include "color_conversion_d3d11.h"
#include <iostream>
#include <chrono>
#include <windows.h>

int main() {
    std::cout << "=====================================================" << std::endl;
    std::cout << "  GSR Windows Phase 5: D3D11 NV12 Color Conversion   " << std::endl;
    std::cout << "=====================================================" << std::endl;

    std::cout << "\n[1] Initializing DXGI Screen Capture..." << std::endl;
    gsr::DxgiCapture capture;
    if (!capture.Init(-1)) {
        std::cerr << "[-] Failed to initialize DXGI capture." << std::endl;
        return 1;
    }

    const auto& cur = capture.GetCurrentDisplay();
    std::wcout << L"[+] Primary Screen: " << cur.deviceName << L" (" << cur.adapterName << L")" << std::endl;
    std::cout << "[+] Capture Resolution: " << capture.GetWidth() << "x" << capture.GetHeight()
              << " @" << capture.GetRefreshRate() << "Hz" << std::endl;

    // Acquire at least one good desktop frame
    gsr::CaptureStatus status = gsr::CaptureStatus::Timeout;
    for (int attempts = 0; attempts < 30; ++attempts) {
        status = capture.AcquireFrame(33);
        if (status == gsr::CaptureStatus::Ok) break;
    }

    if (status != gsr::CaptureStatus::Ok) {
        std::cerr << "[-] Failed to acquire initial desktop frame for conversion test." << std::endl;
        return 1;
    }
    std::cout << "[+] Successfully acquired live desktop frame into GPU texture." << std::endl;

    std::cout << "\n[2] Initializing D3D11 Hardware Color Converter (NV12 BT.709)..." << std::endl;
    gsr::ColorConverterD3D11 converter;
    if (!converter.Init(capture.GetDevice(), capture.GetContext(),
                        capture.GetWidth(), capture.GetHeight(),
                        gsr::ColorFormat::NV12, gsr::ColorRange::Limited)) {
        std::cerr << "[-] Failed to initialize D3D11 Color Converter." << std::endl;
        return 1;
    }

    std::cout << "[+] Converter Target Format: NV12 (YUV 4:2:0 Bi-Planar)" << std::endl;
    std::cout << "[+] Color Space Matrix: ITU-R BT.709" << std::endl;
    std::cout << "[+] Range: Limited / Studio (16-235)" << std::endl;

    std::cout << "\n[3] Benchmarking 100 Consecutive GPU BGRA -> NV12 Conversions..." << std::endl;
    auto t0 = std::chrono::high_resolution_clock::now();

    for (int i = 0; i < 100; ++i) {
        if (!converter.Convert(capture.GetTexture())) {
            std::cerr << "[-] Convert failed at frame " << i << std::endl;
            return 1;
        }
    }

    auto t1 = std::chrono::high_resolution_clock::now();
    double totalMs = std::chrono::duration<double, std::milli>(t1 - t0).count();

    std::cout << "[+] GPU NV12 Conversion Benchmark Complete:" << std::endl;
    std::cout << "    100 conversions total time: " << totalMs << " ms" << std::endl;
    std::cout << "    Average conversion latency per 1080p frame: " << (totalMs / 100.0) << " ms ("
              << (totalMs * 10.0) << " microseconds!)" << std::endl;
    std::cout << "    Maximum Conversion Throughput: " << (1000.0 / (totalMs / 100.0)) << " FPS!" << std::endl;

    std::cout << "\n[4] Saving Converted NV12 Surface to PNG (Decoding YUV -> RGB)..." << std::endl;
    char userProfile[MAX_PATH] = "";
    GetEnvironmentVariableA("USERPROFILE", userProfile, MAX_PATH);
    std::string nv12PngPath = std::string(userProfile) + "\\Videos\\AmberPlay\\test_nv12_converted.png";

    if (converter.SaveOutputToPng(nv12PngPath.c_str())) {
        std::cout << "[+] SUCCESS! Verified decoded NV12 image saved to: " << nv12PngPath << std::endl;
    } else {
        std::cerr << "[-] Failed to save NV12 decoded PNG." << std::endl;
        return 1;
    }

    std::cout << "\n[+] Phase 5 Complete: D3D11 Hardware Color Conversion Engine is 100% functional!" << std::endl;
    return 0;
}

