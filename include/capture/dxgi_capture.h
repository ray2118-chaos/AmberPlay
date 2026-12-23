#pragma once
#include <d3d11.h>
#include <dxgi1_2.h>
#include <wrl/client.h>
#include <string>
#include <vector>

namespace gsr {

enum class CaptureStatus {
    Ok,
    Timeout,
    AccessLost,
    Error
};

struct DisplayInfo {
    int adapterIndex = 0;
    int outputIndex = 0;
    std::wstring adapterName;
    std::wstring deviceName; // e.g. \\.\DISPLAY1
    int width = 0;
    int height = 0;
    int refreshRateNumerator = 0;
    int refreshRateDenominator = 1;
    bool isPrimary = false;
};

class DxgiCapture {
public:
    DxgiCapture();
    ~DxgiCapture();

    // Enumerate all active displays across all adapters
    static std::vector<DisplayInfo> EnumerateDisplays();

    // Initialize capture on target display (-1 = primary display)
    bool Init(int displayIndex = -1);

    // Acquire next frame from GPU
    CaptureStatus AcquireFrame(uint32_t timeoutMs = 7);

    // Release frame after processing
    void ReleaseFrame();

    // Get current captured GPU texture (composited with cursor if enabled)
    ID3D11Texture2D* GetTexture() const { return m_frameTexture.Get(); }
    ID3D11ShaderResourceView* GetShaderResourceView() const { return m_srv.Get(); }

    ID3D11Device* GetDevice() const { return m_device.Get(); }
    ID3D11DeviceContext* GetContext() const { return m_context.Get(); }

    int GetWidth() const { return m_width; }
    int GetHeight() const { return m_height; }
    int GetRefreshRate() const { return m_refreshRateNumerator / (m_refreshRateDenominator ? m_refreshRateDenominator : 1); }
    const std::string& GetInitError() const { return m_initError; }
    const DisplayInfo& GetCurrentDisplay() const { return m_currentDisplay; }

    bool HasNewFrame() const { return m_hasNewFrame; }

    // Phase 4: Cursor Controls & Properties
    void SetCaptureCursor(bool capture) { m_captureCursor = capture; }
    bool GetCaptureCursor() const { return m_captureCursor; }
    bool IsCursorVisible() const { return m_cursorVisible; }
    POINT GetCursorPosition() const { return m_cursorPos; }
    POINT GetCursorHotSpot() const { return m_cursorHotSpot; }
    int GetCursorWidth() const { return (int)m_cursorWidth; }
    int GetCursorHeight() const { return (int)m_cursorHeight; }

    // Phase 4: Screen Damage Tracking
    const std::vector<RECT>& GetDirtyRects() const { return m_dirtyRects; }
    const std::vector<DXGI_OUTDUPL_MOVE_RECT>& GetMoveRects() const { return m_moveRects; }
    bool HasDamage() const { return !m_dirtyRects.empty() || !m_moveRects.empty(); }

    // Save frame to PNG (for screenshot verification)
    bool SaveFrameToPng(const char* filepath);
    bool HasDesktopFrame() const { return m_hasDesktopFrame; }

    // Robust screen capture (Fullscreen or Region Crop, multi-format PNG/JPG/BMP, clipboard)
    static bool CaptureScreenToFile(const char* filepath, bool captureCursor = true,
                                    int cropX = 0, int cropY = 0, int cropW = 0, int cropH = 0,
                                    int format = 0, int quality = 90, bool copyToClipboard = true,
                                    int displayIndex = -1);

    void Destroy();

private:
    bool SetupDuplication();
    void CleanupDuplication();

    // Cursor renderer helpers
    bool InitCursorRenderer();
    void RenderCursor();
    void UpdateCursorShape(const DXGI_OUTDUPL_FRAME_INFO& frameInfo);
    void UpdateCursorTexture(const uint32_t* pixels, UINT width, UINT height);
    void FallbackCursorShape();
    void CreateDefaultArrowCursor();

    Microsoft::WRL::ComPtr<ID3D11Device> m_device;
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> m_context;
    Microsoft::WRL::ComPtr<IDXGIAdapter1> m_adapter;
    Microsoft::WRL::ComPtr<IDXGIOutput1> m_output1;
    Microsoft::WRL::ComPtr<IDXGIOutputDuplication> m_duplication;

    // Clean desktop texture (from DDA without burned cursor)
    Microsoft::WRL::ComPtr<ID3D11Texture2D> m_desktopTexture;

    // Final composited frame texture (desktop + cursor)
    Microsoft::WRL::ComPtr<ID3D11Texture2D> m_frameTexture;
    Microsoft::WRL::ComPtr<ID3D11RenderTargetView> m_frameRTV;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> m_srv;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> m_stagingTexture;

    // GPU Cursor Pipeline Resources
    Microsoft::WRL::ComPtr<ID3D11Texture2D> m_cursorTexture;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> m_cursorSRV;
    Microsoft::WRL::ComPtr<ID3D11VertexShader> m_cursorVS;
    Microsoft::WRL::ComPtr<ID3D11PixelShader> m_cursorPS;
    Microsoft::WRL::ComPtr<ID3D11Buffer> m_cursorCB;
    Microsoft::WRL::ComPtr<ID3D11BlendState> m_blendState;
    Microsoft::WRL::ComPtr<ID3D11RasterizerState> m_rasterizerState;
    Microsoft::WRL::ComPtr<ID3D11SamplerState> m_samplerState;

    DisplayInfo m_currentDisplay;
    int m_width = 0;
    int m_height = 0;
    DXGI_FORMAT m_desktopFormat = DXGI_FORMAT_B8G8R8A8_UNORM;
    HDESK m_inputDesktop = nullptr;
    int m_refreshRateNumerator = 0;
    int m_refreshRateDenominator = 1;
    bool m_hasNewFrame = false;
    bool m_frameAcquired = false;
    bool m_hasDesktopFrame = false;

    // Cursor state
    bool m_captureCursor = true;
    bool m_cursorVisible = true;
    POINT m_cursorPos{ 0, 0 };
    POINT m_cursorHotSpot{ 0, 0 };
    UINT m_cursorWidth = 32;
    UINT m_cursorHeight = 32;

    // Damage tracking
    std::vector<RECT> m_dirtyRects;
    std::vector<DXGI_OUTDUPL_MOVE_RECT> m_moveRects;
    std::string m_initError;
};

} // namespace gsr

