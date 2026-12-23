#pragma once
#include "capture/dxgi_capture.h" // For CaptureStatus
#include <d3d11.h>
#include <wrl/client.h>
#include <string>
#include <vector>
#include <memory>

namespace gsr {

struct WindowInfo {
    HWND hwnd = nullptr;
    std::wstring title;
    std::wstring className;
    RECT rect{};
    bool isVisible = true;
    bool isMinimized = false;
};

class WgcCaptureImpl;

class WgcCapture {
public:
    WgcCapture();
    ~WgcCapture();

    // Check if Windows.Graphics.Capture is supported on this system
    static bool IsSupported();

    // Enumerate capturable top-level application and game windows
    static std::vector<WindowInfo> EnumerateWindows();

    // Initialize WGC capture for a specific window HWND
    bool InitForWindow(HWND hwnd, ID3D11Device* device = nullptr, ID3D11DeviceContext* context = nullptr);

    // Initialize WGC capture for a monitor
    bool InitForMonitor(HMONITOR monitor, ID3D11Device* device = nullptr, ID3D11DeviceContext* context = nullptr);

    // Acquire next frame from GPU
    CaptureStatus AcquireFrame(uint32_t timeoutMs = 8);

    // Release frame after processing
    void ReleaseFrame();

    // Get current captured GPU texture (in DXGI_FORMAT_B8G8R8A8_UNORM)
    ID3D11Texture2D* GetTexture() const;
    ID3D11ShaderResourceView* GetShaderResourceView() const;

    ID3D11Device* GetDevice() const;
    ID3D11DeviceContext* GetContext() const;

    int GetWidth() const;
    int GetHeight() const;

    HWND GetTargetHwnd() const;
    bool IsCapturing() const;

    // Feature toggles
    void SetCaptureCursor(bool capture);
    void SetBorderRequired(bool required);
    // Preferred GPU vendor for self-created D3D11 device:
    // 0 = Auto (prefer discrete GPU: NVIDIA > largest AMD > Intel), 1 = AMD, 2 = NVIDIA, 3 = Intel
    void SetPreferredAdapterVendor(int vendorMode);

    // Save current frame to PNG for verification
    bool SaveFrameToPng(const char* filepath);

    void Destroy();

private:
    std::unique_ptr<WgcCaptureImpl> m_impl;
};

} // namespace gsr

