#pragma once
#include <windows.h>
#include <d3d11.h>
#include <string>
#include <vector>
#include <thread>
#include <atomic>
#include <mutex>
#include <cstdint>

namespace gsr {

struct WebcamDeviceInfo {
    std::wstring symbolicLink;
    std::wstring friendlyName;
};

class WebcamCapture {
public:
    WebcamCapture();
    ~WebcamCapture();

    static std::vector<WebcamDeviceInfo> EnumerateCameras();

    bool Start(int deviceIndex = 0, int targetWidth = 640, int targetHeight = 360);
    void Stop();

    bool IsRunning() const { return m_running.load(); }
    int  GetWidth() const { return m_width.load(); }
    int  GetHeight() const { return m_height.load(); }
    std::string GetLastError() const { std::lock_guard<std::mutex> lock(m_errorMutex); return m_lastError; }

    // Copies the latest RGBA frame if a new frame has arrived since last call.
    bool CopyLatestFrame(std::vector<uint8_t>& outRgba, int& outW, int& outH, uint64_t& inOutSeq);

private:
    void CaptureLoop(std::wstring symbolicLink, int targetW, int targetH);

    std::thread m_thread;
    std::atomic<bool> m_running{ false };
    std::atomic<int>  m_width{ 0 };
    std::atomic<int>  m_height{ 0 };
    std::mutex m_frameMutex;
    std::vector<uint8_t> m_latestRgba;
    uint64_t m_frameSeq = 0;
    mutable std::mutex m_errorMutex;
    std::string m_lastError;
    void SetLastError(const std::string& err) { std::lock_guard<std::mutex> lock(m_errorMutex); m_lastError = err; }
};

} // namespace gsr
