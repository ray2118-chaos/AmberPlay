#include "color_conversion_d3d11.h"

#define STBIW_WINDOWS_UTF8
#define STB_IMAGE_WRITE_STATIC
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "stb_image_write.h"

#include <iostream>
#include <algorithm>
#include <cmath>

namespace gsr {

ColorConverterD3D11::ColorConverterD3D11() = default;

ColorConverterD3D11::~ColorConverterD3D11() {
    Destroy();
}

bool ColorConverterD3D11::Init(ID3D11Device* device, ID3D11DeviceContext* context,
                               int width, int height,
                               ColorFormat destFormat,
                               ColorRange colorRange) {
    Destroy();

    if (!device || !context || width <= 0 || height <= 0)
        return false;

    m_device = device;
    m_context = context;
    m_width = width;
    m_height = height;
    m_destFormat = destFormat;
    m_colorRange = colorRange;

    HRESULT hr = m_device.As(&m_videoDevice);
    if (FAILED(hr)) {
        std::cerr << "[ColorConverterD3D11] ID3D11VideoDevice not supported on this adapter." << std::endl;
        return false;
    }

    hr = m_context.As(&m_videoContext);
    if (FAILED(hr)) {
        std::cerr << "[ColorConverterD3D11] ID3D11VideoContext not supported." << std::endl;
        return false;
    }

    D3D11_VIDEO_PROCESSOR_CONTENT_DESC cpDesc{};
    cpDesc.InputFrameFormat = D3D11_VIDEO_FRAME_FORMAT_PROGRESSIVE;
    cpDesc.InputWidth = width;
    cpDesc.InputHeight = height;
    cpDesc.OutputWidth = width;
    cpDesc.OutputHeight = height;
    cpDesc.Usage = D3D11_VIDEO_USAGE_OPTIMAL_SPEED;

    hr = m_videoDevice->CreateVideoProcessorEnumerator(&cpDesc, &m_enumerator);
    if (FAILED(hr)) {
        std::cerr << "[ColorConverterD3D11] CreateVideoProcessorEnumerator failed." << std::endl;
        return false;
    }

    hr = m_videoDevice->CreateVideoProcessor(m_enumerator.Get(), 0, &m_videoProcessor);
    if (FAILED(hr)) {
        std::cerr << "[ColorConverterD3D11] CreateVideoProcessor failed." << std::endl;
        return false;
    }

    // Create target NV12 / P010 Texture
    DXGI_FORMAT dxgiFormat = (destFormat == ColorFormat::NV12) ? DXGI_FORMAT_NV12 : DXGI_FORMAT_P010;

    D3D11_TEXTURE2D_DESC texDesc{};
    texDesc.Width = width;
    texDesc.Height = height;
    texDesc.MipLevels = 1;
    texDesc.ArraySize = 1;
    texDesc.Format = dxgiFormat;
    texDesc.SampleDesc.Count = 1;
    texDesc.SampleDesc.Quality = 0;
    texDesc.Usage = D3D11_USAGE_DEFAULT;
    texDesc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;

    hr = m_device->CreateTexture2D(&texDesc, nullptr, &m_outputTexture);
    if (FAILED(hr)) {
        std::cerr << "[ColorConverterD3D11] CreateTexture2D for NV12 output failed." << std::endl;
        return false;
    }

    // Create Output View
    D3D11_VIDEO_PROCESSOR_OUTPUT_VIEW_DESC ovDesc{};
    ovDesc.ViewDimension = D3D11_VPOV_DIMENSION_TEXTURE2D;
    ovDesc.Texture2D.MipSlice = 0;

    hr = m_videoDevice->CreateVideoProcessorOutputView(m_outputTexture.Get(), m_enumerator.Get(), &ovDesc, &m_outputView);
    if (FAILED(hr)) {
        std::cerr << "[ColorConverterD3D11] CreateVideoProcessorOutputView failed." << std::endl;
        return false;
    }

    // Disable driver automatic video enhancement (dynamic contrast / skin-tone / color boost)
    // which is ON by default in D3D11 VideoProcessor and darkens shadows / shifts colors.
    m_videoContext->VideoProcessorSetStreamAutoProcessingMode(m_videoProcessor.Get(), 0, FALSE);
    m_videoContext->VideoProcessorSetStreamFrameFormat(m_videoProcessor.Get(), 0, D3D11_VIDEO_FRAME_FORMAT_PROGRESSIVE);

    // Configure SEPARATE Input (RGB Full 0-255) and Output (YCbCr BT.709 Limited/Full) Color Spaces!
    // Bug fix: previously the same struct with Nominal_Range=16_235 was passed to BOTH input and output,
    // telling D3D11 that the 0-255 RGB desktop capture was already 16-235, causing crushed blacks / darker video.
    D3D11_VIDEO_PROCESSOR_COLOR_SPACE inCs{};
    inCs.Usage = 1; // Optimal quality / processing (not playback)
    inCs.RGB_Range = 0; // Full 0-255 RGB source
    inCs.YCbCr_Matrix = 1; // BT.709
    inCs.Nominal_Range = D3D11_VIDEO_PROCESSOR_NOMINAL_RANGE_0_255;

    D3D11_VIDEO_PROCESSOR_COLOR_SPACE outCs{};
    outCs.Usage = 1;
    outCs.RGB_Range = 0;
    outCs.YCbCr_Matrix = 1; // BT.709 (HDTV / Full HD / 4K)
    outCs.Nominal_Range = (colorRange == ColorRange::Limited)
        ? D3D11_VIDEO_PROCESSOR_NOMINAL_RANGE_16_235
        : D3D11_VIDEO_PROCESSOR_NOMINAL_RANGE_0_255;

    m_videoContext->VideoProcessorSetStreamColorSpace(m_videoProcessor.Get(), 0, &inCs);
    m_videoContext->VideoProcessorSetOutputColorSpace(m_videoProcessor.Get(), &outCs);

    // Prefer D3D11.1+ VideoProcessorSet*ColorSpace1 when supported (exact primaries, transfer, & matrix)
    Microsoft::WRL::ComPtr<ID3D11VideoContext1> videoContext1;
    if (SUCCEEDED(m_videoContext.As(&videoContext1))) {
        videoContext1->VideoProcessorSetStreamColorSpace1(
            m_videoProcessor.Get(), 0, DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709);
        videoContext1->VideoProcessorSetOutputColorSpace1(
            m_videoProcessor.Get(),
            (colorRange == ColorRange::Limited)
                ? DXGI_COLOR_SPACE_YCBCR_STUDIO_G22_LEFT_P709
                : DXGI_COLOR_SPACE_YCBCR_FULL_G22_LEFT_P709);
    }

    // Set output target rect explicitly
    RECT outRect = { 0, 0, m_width, m_height };
    m_videoContext->VideoProcessorSetOutputTargetRect(m_videoProcessor.Get(), TRUE, &outRect);
    m_videoContext->VideoProcessorSetStreamDestRect(m_videoProcessor.Get(), 0, TRUE, &outRect);

    m_lastInputTexture = nullptr;
    m_lastInputWidth = 0;
    m_lastInputHeight = 0;
    m_lastInputFormat = DXGI_FORMAT_UNKNOWN;

    return true;
}

void ColorConverterD3D11::SetWebcamPipFrame(const uint8_t* rgba, int w, int h) {
    if (!m_device || !m_context || !m_videoDevice || !m_enumerator || !rgba || w <= 0 || h <= 0) {
        m_pipEnabled = false;
        return;
    }

    if (!m_pipTexture || m_pipWidth != w || m_pipHeight != h) {
        m_pipInputView.Reset();
        m_pipTexture.Reset();
        D3D11_TEXTURE2D_DESC td{};
        td.Width = (UINT)w;
        td.Height = (UINT)h;
        td.MipLevels = 1;
        td.ArraySize = 1;
        td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        td.SampleDesc.Count = 1;
        td.Usage = D3D11_USAGE_DEFAULT;
        td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        if (FAILED(m_device->CreateTexture2D(&td, nullptr, &m_pipTexture))) {
            m_pipEnabled = false;
            return;
        }
        D3D11_VIDEO_PROCESSOR_INPUT_VIEW_DESC ivDesc{};
        ivDesc.ViewDimension = D3D11_VPIV_DIMENSION_TEXTURE2D;
        ivDesc.Texture2D.MipSlice = 0;
        if (FAILED(m_videoDevice->CreateVideoProcessorInputView(m_pipTexture.Get(), m_enumerator.Get(), &ivDesc, &m_pipInputView))) {
            m_pipTexture.Reset();
            m_pipEnabled = false;
            return;
        }
        m_pipWidth = w;
        m_pipHeight = h;
        m_pipFallbackDisabled = false;
    }

    m_context->UpdateSubresource(m_pipTexture.Get(), 0, nullptr, rgba, (UINT)(w * 4), 0);
    m_pipEnabled = true;
}

void ColorConverterD3D11::ClearWebcamPip() {
    m_pipEnabled = false;
}

bool ColorConverterD3D11::Convert(ID3D11Texture2D* bgraTexture) {
    if (!m_videoContext || !m_videoProcessor || !m_outputView || !bgraTexture)
        return false;

    D3D11_TEXTURE2D_DESC inDesc{};
    bgraTexture->GetDesc(&inDesc);

    // Recreate input view / update color space & source rect if texture or its geometry/format changed
    if (bgraTexture != m_lastInputTexture || !m_inputView ||
        inDesc.Width != m_lastInputWidth || inDesc.Height != m_lastInputHeight ||
        inDesc.Format != m_lastInputFormat) {

        m_inputView.Reset();

        // Recreate enumerator/processor if input texture grew beyond initial enumerator dimensions (fixes WGC resize on strict drivers)
        if (inDesc.Width != m_lastInputWidth || inDesc.Height != m_lastInputHeight) {
            D3D11_VIDEO_PROCESSOR_CONTENT_DESC cpDesc{};
            cpDesc.InputFrameFormat = D3D11_VIDEO_FRAME_FORMAT_PROGRESSIVE;
            cpDesc.InputWidth = std::max(inDesc.Width, (UINT)m_width);
            cpDesc.InputHeight = std::max(inDesc.Height, (UINT)m_height);
            cpDesc.OutputWidth = (UINT)m_width;
            cpDesc.OutputHeight = (UINT)m_height;
            cpDesc.Usage = D3D11_VIDEO_USAGE_OPTIMAL_SPEED;

            Microsoft::WRL::ComPtr<ID3D11VideoProcessorEnumerator> newEnum;
            Microsoft::WRL::ComPtr<ID3D11VideoProcessor> newProc;
            Microsoft::WRL::ComPtr<ID3D11VideoProcessorOutputView> newOutView;
            D3D11_VIDEO_PROCESSOR_OUTPUT_VIEW_DESC ovDesc{};
            ovDesc.ViewDimension = D3D11_VPOV_DIMENSION_TEXTURE2D;
            ovDesc.Texture2D.MipSlice = 0;

            if (SUCCEEDED(m_videoDevice->CreateVideoProcessorEnumerator(&cpDesc, &newEnum)) &&
                SUCCEEDED(m_videoDevice->CreateVideoProcessor(newEnum.Get(), 0, &newProc)) &&
                SUCCEEDED(m_videoDevice->CreateVideoProcessorOutputView(m_outputTexture.Get(), newEnum.Get(), &ovDesc, &newOutView))) {
                m_enumerator = newEnum;
                m_videoProcessor = newProc;
                m_outputView = newOutView;
                m_videoContext->VideoProcessorSetStreamAutoProcessingMode(m_videoProcessor.Get(), 0, FALSE);
                m_videoContext->VideoProcessorSetStreamFrameFormat(m_videoProcessor.Get(), 0, D3D11_VIDEO_FRAME_FORMAT_PROGRESSIVE);
                m_lastInputFormat = DXGI_FORMAT_UNKNOWN; // force color space re-apply on new processor
            }

            RECT srcRect = { 0, 0, (LONG)inDesc.Width, (LONG)inDesc.Height };
            RECT dstRect = { 0, 0, m_width, m_height };
            m_videoContext->VideoProcessorSetOutputTargetRect(m_videoProcessor.Get(), TRUE, &dstRect);
            m_videoContext->VideoProcessorSetStreamSourceRect(m_videoProcessor.Get(), 0, TRUE, &srcRect);
            m_videoContext->VideoProcessorSetStreamDestRect(m_videoProcessor.Get(), 0, TRUE, &dstRect);
        }

        // Update input color space for HDR / 10-bit / sRGB surfaces
        if (inDesc.Format != m_lastInputFormat) {
            Microsoft::WRL::ComPtr<ID3D11VideoContext1> videoContext1;
            if (SUCCEEDED(m_videoContext.As(&videoContext1))) {
                DXGI_COLOR_SPACE_TYPE inSpace = DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709;
                if (inDesc.Format == DXGI_FORMAT_R16G16B16A16_FLOAT) {
                    inSpace = DXGI_COLOR_SPACE_RGB_FULL_G10_NONE_P709; // scRGB linear HDR
                } else if (inDesc.Format == DXGI_FORMAT_R10G10B10A2_UNORM) {
                    inSpace = DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020; // HDR10 PQ
                }
                videoContext1->VideoProcessorSetStreamColorSpace1(m_videoProcessor.Get(), 0, inSpace);
                videoContext1->VideoProcessorSetOutputColorSpace1(
                    m_videoProcessor.Get(),
                    (m_colorRange == ColorRange::Limited)
                        ? DXGI_COLOR_SPACE_YCBCR_STUDIO_G22_LEFT_P709
                        : DXGI_COLOR_SPACE_YCBCR_FULL_G22_LEFT_P709);
            }
        }

        D3D11_VIDEO_PROCESSOR_INPUT_VIEW_DESC ivDesc{};
        ivDesc.ViewDimension = D3D11_VPIV_DIMENSION_TEXTURE2D;
        ivDesc.Texture2D.MipSlice = 0;

        HRESULT hr = m_videoDevice->CreateVideoProcessorInputView(bgraTexture, m_enumerator.Get(), &ivDesc, &m_inputView);
        if (FAILED(hr)) {
            std::cerr << "[ColorConverterD3D11] CreateVideoProcessorInputView failed." << std::endl;
            return false;
        }
        m_lastInputTexture = bgraTexture;
        m_lastInputWidth = inDesc.Width;
        m_lastInputHeight = inDesc.Height;
        m_lastInputFormat = inDesc.Format;
    }

    D3D11_VIDEO_PROCESSOR_STREAM streams[2]{};
    streams[0].Enable = TRUE;
    streams[0].pInputSurface = m_inputView.Get();

    if (m_pipEnabled && !m_pipFallbackDisabled && m_pipInputView && m_pipWidth > 0 && m_pipHeight > 0) {
        int pipW = std::max(64, m_width / 5);
        int pipH = std::max(36, (int)((double)pipW * (double)m_pipHeight / (double)m_pipWidth));
        int margin = std::max(8, m_width / 80);
        RECT srcPip = { 0, 0, m_pipWidth, m_pipHeight };
        RECT dstPip = { m_width - pipW - margin, m_height - pipH - margin, m_width - margin, m_height - margin };
        m_videoContext->VideoProcessorSetStreamFrameFormat(m_videoProcessor.Get(), 1, D3D11_VIDEO_FRAME_FORMAT_PROGRESSIVE);
        m_videoContext->VideoProcessorSetStreamAutoProcessingMode(m_videoProcessor.Get(), 1, FALSE);
        m_videoContext->VideoProcessorSetStreamSourceRect(m_videoProcessor.Get(), 1, TRUE, &srcPip);
        m_videoContext->VideoProcessorSetStreamDestRect(m_videoProcessor.Get(), 1, TRUE, &dstPip);
        streams[1].Enable = TRUE;
        streams[1].pInputSurface = m_pipInputView.Get();

        HRESULT hr = m_videoContext->VideoProcessorBlt(m_videoProcessor.Get(), m_outputView.Get(), 0, 2, streams);
        if (SUCCEEDED(hr)) return true;
        // Driver does not support 2-stream VideoProcessorBlt; gracefully disable PiP stream
        m_pipFallbackDisabled = true;
    }

    HRESULT hr = m_videoContext->VideoProcessorBlt(m_videoProcessor.Get(), m_outputView.Get(), 0, 1, streams);
    return SUCCEEDED(hr);
}

bool ColorConverterD3D11::SaveOutputToPng(const char* filepath) {
    if (!m_device || !m_context || !m_outputTexture || m_width <= 0 || m_height <= 0)
        return false;

    // Create staging texture if not exists
    if (!m_stagingTexture) {
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width = m_width;
        desc.Height = m_height;
        desc.MipLevels = 1;
        desc.ArraySize = 1;
        desc.Format = (m_destFormat == ColorFormat::NV12) ? DXGI_FORMAT_NV12 : DXGI_FORMAT_P010;
        desc.SampleDesc.Count = 1;
        desc.Usage = D3D11_USAGE_STAGING;
        desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;

        HRESULT hr = m_device->CreateTexture2D(&desc, nullptr, &m_stagingTexture);
        if (FAILED(hr)) return false;
    }

    // Copy NV12 texture to staging
    m_context->CopyResource(m_stagingTexture.Get(), m_outputTexture.Get());

    // Map Subresource 0 (unified memory for both Y and UV planes)
    D3D11_MAPPED_SUBRESOURCE mapped{};
    HRESULT hr = m_context->Map(m_stagingTexture.Get(), 0, D3D11_MAP_READ, 0, &mapped);
    if (FAILED(hr)) return false;

    const uint8_t* pData = (const uint8_t*)mapped.pData;
    UINT rowPitch = mapped.RowPitch;

    std::vector<uint8_t> rgba(m_width * m_height * 4);

    bool isLimited = (m_colorRange == ColorRange::Limited);
    bool isP010 = (m_destFormat == ColorFormat::P010);

    // Decode NV12 (8-bit) or P010 (10-bit stored in upper bits of uint16_t) back to RGBA
    for (int y = 0; y < m_height; ++y) {
        uint8_t* rgbaRow = rgba.data() + y * m_width * 4;

        for (int x = 0; x < m_width; ++x) {
            float yNorm, uNorm, vNorm;
            if (isP010) {
                const uint16_t* yRow16 = (const uint16_t*)(pData + (size_t)y * rowPitch);
                const uint16_t* uvRow16 = (const uint16_t*)(pData + (size_t)(m_height + y / 2) * rowPitch);
                float yVal = (float)(yRow16[x] >> 6);
                float uVal = (float)(uvRow16[(x / 2) * 2 + 0] >> 6);
                float vVal = (float)(uvRow16[(x / 2) * 2 + 1] >> 6);
                if (isLimited) {
                    yNorm = (yVal - 64.0f) / 876.0f;
                    uNorm = (uVal - 512.0f) / 448.0f;
                    vNorm = (vVal - 512.0f) / 448.0f;
                } else {
                    yNorm = yVal / 1023.0f;
                    uNorm = (uVal - 512.0f) / 512.0f;
                    vNorm = (vVal - 512.0f) / 512.0f;
                }
            } else {
                const uint8_t* yRow = pData + (size_t)y * rowPitch;
                const uint8_t* uvRow = pData + (size_t)(m_height + y / 2) * rowPitch;
                float yVal = (float)yRow[x];
                float uVal = (float)uvRow[(x / 2) * 2 + 0];
                float vVal = (float)uvRow[(x / 2) * 2 + 1];
                if (isLimited) {
                    yNorm = (yVal - 16.0f) / 219.0f;
                    uNorm = (uVal - 128.0f) / 112.0f;
                    vNorm = (vVal - 128.0f) / 112.0f;
                } else {
                    yNorm = yVal / 255.0f;
                    uNorm = (uVal - 128.0f) / 128.0f;
                    vNorm = (vVal - 128.0f) / 128.0f;
                }
            }

            // ITU-R BT.709 Inverse Matrix
            float r = yNorm + 1.5748f * vNorm;
            float g = yNorm - 0.1873f * uNorm - 0.4681f * vNorm;
            float b = yNorm + 1.8556f * uNorm;

            int ir = std::clamp((int)(r * 255.0f + 0.5f), 0, 255);
            int ig = std::clamp((int)(g * 255.0f + 0.5f), 0, 255);
            int ib = std::clamp((int)(b * 255.0f + 0.5f), 0, 255);

            rgbaRow[x * 4 + 0] = (uint8_t)ir;
            rgbaRow[x * 4 + 1] = (uint8_t)ig;
            rgbaRow[x * 4 + 2] = (uint8_t)ib;
            rgbaRow[x * 4 + 3] = 255;
        }
    }

    m_context->Unmap(m_stagingTexture.Get(), 0);

    return stbi_write_png(filepath, m_width, m_height, 4, rgba.data(), m_width * 4) != 0;
}

void ColorConverterD3D11::Destroy() {
    m_pipInputView.Reset();
    m_pipTexture.Reset();
    m_pipWidth = m_pipHeight = 0;
    m_pipEnabled = false;
    m_pipFallbackDisabled = false;
    m_stagingTexture.Reset();
    m_inputView.Reset();
    m_lastInputTexture = nullptr;
    m_lastInputWidth = 0;
    m_lastInputHeight = 0;
    m_lastInputFormat = DXGI_FORMAT_UNKNOWN;
    m_outputView.Reset();
    m_outputTexture.Reset();
    m_videoProcessor.Reset();
    m_enumerator.Reset();
    m_videoContext.Reset();
    m_videoDevice.Reset();
    m_context.Reset();
    m_device.Reset();
}

} // namespace gsr
