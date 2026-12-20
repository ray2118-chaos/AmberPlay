#pragma once
#include <d3d11.h>
#include <d3d11_1.h>
#include <dxgi1_2.h>
#include <wrl/client.h>
#include <string>
#include <vector>

namespace gsr {

enum class ColorFormat {
    NV12, // 8-bit YUV 4:2:0 (Standard for H.264 / HEVC)
    P010  // 10-bit YUV 4:2:0 (Standard for HDR10 / HEVC Main10)
};

enum class ColorRange {
    Limited, // Studio (16-235 for Y, 16-240 for UV) - Standard for video players/broadcast
    Full     // Full Range (0-255)
};

class ColorConverterD3D11 {
public:
    ColorConverterD3D11();
    ~ColorConverterD3D11();

    // Initialize converter with D3D11 device and target output dimensions
    bool Init(ID3D11Device* device, ID3D11DeviceContext* context, int width, int height,
              ColorFormat destFormat = ColorFormat::NV12,
              ColorRange colorRange = ColorRange::Limited);

    // Convert input RGB texture (BGRA/R10G10B10A2/R16G16B16A16F) to destination NV12/P010 surface on GPU
    // Optionally composites a secondary RGBA webcam PiP stream in the bottom-right corner.
    bool Convert(ID3D11Texture2D* bgraTexture);
    void SetWebcamPipFrame(const uint8_t* rgba, int w, int h);
    void ClearWebcamPip();

    // Get the converted output texture (NV12 / P010)
    ID3D11Texture2D* GetOutputTexture() const { return m_outputTexture.Get(); }

    int GetWidth() const { return m_width; }
    int GetHeight() const { return m_height; }
    ColorFormat GetFormat() const { return m_destFormat; }
    ColorRange GetRange() const { return m_colorRange; }

    // Save current NV12 surface to PNG (decodes YUV to RGB for visual verification)
    bool SaveOutputToPng(const char* filepath);

    void Destroy();

private:
    Microsoft::WRL::ComPtr<ID3D11Device> m_device;
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> m_context;
    Microsoft::WRL::ComPtr<ID3D11VideoDevice> m_videoDevice;
    Microsoft::WRL::ComPtr<ID3D11VideoContext> m_videoContext;

    Microsoft::WRL::ComPtr<ID3D11VideoProcessorEnumerator> m_enumerator;
    Microsoft::WRL::ComPtr<ID3D11VideoProcessor> m_videoProcessor;

    Microsoft::WRL::ComPtr<ID3D11Texture2D> m_outputTexture;
    Microsoft::WRL::ComPtr<ID3D11VideoProcessorOutputView> m_outputView;

    // Cache input view for current source texture
    ID3D11Texture2D* m_lastInputTexture = nullptr;
    UINT m_lastInputWidth = 0;
    UINT m_lastInputHeight = 0;
    DXGI_FORMAT m_lastInputFormat = DXGI_FORMAT_UNKNOWN;
    Microsoft::WRL::ComPtr<ID3D11VideoProcessorInputView> m_inputView;

    // Staging texture for PNG verification
    Microsoft::WRL::ComPtr<ID3D11Texture2D> m_stagingTexture;

    // Optional GPU webcam PiP overlay (Stream 1)
    Microsoft::WRL::ComPtr<ID3D11Texture2D> m_pipTexture;
    Microsoft::WRL::ComPtr<ID3D11VideoProcessorInputView> m_pipInputView;
    int m_pipWidth = 0;
    int m_pipHeight = 0;
    bool m_pipEnabled = false;
    bool m_pipFallbackDisabled = false;

    int m_width = 0;
    int m_height = 0;
    ColorFormat m_destFormat = ColorFormat::NV12;
    ColorRange m_colorRange = ColorRange::Limited;
};

} // namespace gsr

