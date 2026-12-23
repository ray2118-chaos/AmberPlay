#include "capture/dxgi_capture.h"

#define STBIW_WINDOWS_UTF8
#define STB_IMAGE_WRITE_STATIC
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "stb_image_write.h"

#include <d3dcompiler.h>
#include <iostream>
#include <algorithm>
#include <vector>
#include <cmath>
#include <cstring>

namespace gsr {

// Shaders for rendering hardware cursor quad
static const char* g_cursorVSCode = R"(
cbuffer CursorParams : register(b0) {
    float4 cursorRect; // x, y, width, height (pixels)
    float2 screenSize; // width, height (pixels)
    float2 padding;
};

struct VSOutput {
    float4 pos : SV_Position;
    float2 uv : TEXCOORD0;
};

VSOutput main(uint id : SV_VertexID) {
    float2 uvs[6] = {
        float2(0.0f, 0.0f),
        float2(1.0f, 0.0f),
        float2(0.0f, 1.0f),
        float2(0.0f, 1.0f),
        float2(1.0f, 0.0f),
        float2(1.0f, 1.0f)
    };
    float2 uv = uvs[id];
    float2 pixelPos = cursorRect.xy + uv * cursorRect.zw;
    float2 ndc = (pixelPos / screenSize) * float2(2.0f, -2.0f) + float2(-1.0f, 1.0f);

    VSOutput output;
    output.pos = float4(ndc, 0.0f, 1.0f);
    output.uv = uv;
    return output;
}
)";

static const char* g_cursorPSCode = R"(
Texture2D cursorTex : register(t0);
SamplerState cursorSampler : register(s0);

struct PSInput {
    float4 pos : SV_Position;
    float2 uv : TEXCOORD0;
};

float4 main(PSInput input) : SV_Target {
    return cursorTex.Sample(cursorSampler, input.uv);
}
)";

struct CursorParams {
    float cursorRect[4]; // x, y, width, height
    float screenSize[2]; // width, height
    float padding[2];
};

DxgiCapture::DxgiCapture() = default;

DxgiCapture::~DxgiCapture() {
    Destroy();
}

std::vector<DisplayInfo> DxgiCapture::EnumerateDisplays() {
    std::vector<DisplayInfo> displays;

    Microsoft::WRL::ComPtr<IDXGIFactory1> factory;
    HRESULT hr = CreateDXGIFactory1(IID_PPV_ARGS(&factory));
    if (FAILED(hr)) return displays;

    for (UINT aIdx = 0; ; ++aIdx) {
        Microsoft::WRL::ComPtr<IDXGIAdapter1> adapter;
        if (factory->EnumAdapters1(aIdx, &adapter) == DXGI_ERROR_NOT_FOUND)
            break;

        DXGI_ADAPTER_DESC1 aDesc;
        adapter->GetDesc1(&aDesc);

        // Skip software / Microsoft Basic Render adapters
        if (aDesc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE)
            continue;

        for (UINT oIdx = 0; ; ++oIdx) {
            Microsoft::WRL::ComPtr<IDXGIOutput> output;
            if (adapter->EnumOutputs(oIdx, &output) == DXGI_ERROR_NOT_FOUND)
                break;

            DXGI_OUTPUT_DESC oDesc;
            output->GetDesc(&oDesc);

            if (!oDesc.AttachedToDesktop)
                continue;

            DisplayInfo info{};
            info.adapterIndex = (int)aIdx;
            info.outputIndex = (int)oIdx;
            info.adapterName = aDesc.Description;
            info.deviceName = oDesc.DeviceName;
            info.width = oDesc.DesktopCoordinates.right - oDesc.DesktopCoordinates.left;
            info.height = oDesc.DesktopCoordinates.bottom - oDesc.DesktopCoordinates.top;

            MONITORINFOEXW mi{};
            mi.cbSize = sizeof(mi);
            if (GetMonitorInfoW(oDesc.Monitor, &mi)) {
                info.isPrimary = (mi.dwFlags & MONITORINFOF_PRIMARY) != 0;
            }

            DEVMODEW dm{};
            dm.dmSize = sizeof(dm);
            if (EnumDisplaySettingsW(oDesc.DeviceName, ENUM_CURRENT_SETTINGS, &dm)) {
                info.refreshRateNumerator = dm.dmDisplayFrequency;
                info.refreshRateDenominator = 1;
            } else {
                info.refreshRateNumerator = 60;
                info.refreshRateDenominator = 1;
            }

            displays.push_back(info);
        }
    }

    return displays;
}

bool DxgiCapture::Init(int targetDisplayIndex) {
    Destroy();

    auto displays = EnumerateDisplays();
    if (displays.empty()) {
        m_initError = "No active displays found";
        std::cerr << "[DxgiCapture] No active displays found." << std::endl;
        return false;
    }

    int chosenIndex = -1;
    if (targetDisplayIndex >= 0 && targetDisplayIndex < (int)displays.size()) {
        chosenIndex = targetDisplayIndex;
    } else {
        // Choose primary display by default
        for (int i = 0; i < (int)displays.size(); ++i) {
            if (displays[i].isPrimary) {
                chosenIndex = i;
                break;
            }
        }
        if (chosenIndex == -1) chosenIndex = 0;
    }

    m_currentDisplay = displays[chosenIndex];
    m_width = m_currentDisplay.width;
    m_height = m_currentDisplay.height;
    m_refreshRateNumerator = m_currentDisplay.refreshRateNumerator;
    m_refreshRateDenominator = m_currentDisplay.refreshRateDenominator;

    // Get the exact adapter for this output
    Microsoft::WRL::ComPtr<IDXGIFactory1> factory;
    HRESULT hr = CreateDXGIFactory1(IID_PPV_ARGS(&factory));
    if (FAILED(hr)) {
        char b[64]; snprintf(b, sizeof(b), "CreateDXGIFactory1 failed (0x%08lX)", hr);
        m_initError = b;
        return false;
    }

    hr = factory->EnumAdapters1(m_currentDisplay.adapterIndex, &m_adapter);
    if (FAILED(hr)) {
        char b[64]; snprintf(b, sizeof(b), "EnumAdapters1 failed (0x%08lX)", hr);
        m_initError = b;
        return false;
    }

    // Create D3D11 device on this adapter
    D3D_FEATURE_LEVEL featureLevels[] = {
        D3D_FEATURE_LEVEL_11_1,
        D3D_FEATURE_LEVEL_11_0,
    };
    D3D_FEATURE_LEVEL featureLevel;
    UINT createFlags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;

    hr = D3D11CreateDevice(
        m_adapter.Get(),
        D3D_DRIVER_TYPE_UNKNOWN, // Required when passing adapter explicitly
        nullptr,
        createFlags,
        featureLevels,
        ARRAYSIZE(featureLevels),
        D3D11_SDK_VERSION,
        &m_device,
        &featureLevel,
        &m_context
    );
    if (FAILED(hr)) {
        char b[64]; snprintf(b, sizeof(b), "D3D11CreateDevice failed (0x%08lX)", hr);
        m_initError = b;
        std::cerr << "[DxgiCapture] D3D11CreateDevice failed: hr=0x" << std::hex << hr << std::endl;
        return false;
    }

    // Get the output
    Microsoft::WRL::ComPtr<IDXGIOutput> output;
    hr = m_adapter->EnumOutputs(m_currentDisplay.outputIndex, &output);
    if (FAILED(hr)) {
        char b[64]; snprintf(b, sizeof(b), "EnumOutputs failed (0x%08lX)", hr);
        m_initError = b;
        return false;
    }

    hr = output.As(&m_output1);
    if (FAILED(hr)) {
        char b[64]; snprintf(b, sizeof(b), "output.As(&m_output1) failed (0x%08lX)", hr);
        m_initError = b;
        return false;
    }

    // Initialize cursor position from system
    POINT pt{};
    if (GetCursorPos(&pt)) {
        m_cursorPos = pt;
        m_cursorVisible = true;
    }

    return SetupDuplication();
}

bool DxgiCapture::InitCursorRenderer() {
    if (!m_device) return false;

    // Compile Vertex Shader
    Microsoft::WRL::ComPtr<ID3DBlob> vsBlob, errorBlob;
    HRESULT hr = D3DCompile(g_cursorVSCode, strlen(g_cursorVSCode), nullptr, nullptr, nullptr, "main", "vs_5_0", 0, 0, &vsBlob, &errorBlob);
    if (FAILED(hr)) {
        if (errorBlob) std::cerr << "[DxgiCapture] VS compile error: " << (char*)errorBlob->GetBufferPointer() << std::endl;
        return false;
    }
    hr = m_device->CreateVertexShader(vsBlob->GetBufferPointer(), vsBlob->GetBufferSize(), nullptr, &m_cursorVS);
    if (FAILED(hr)) return false;

    // Compile Pixel Shader
    Microsoft::WRL::ComPtr<ID3DBlob> psBlob;
    errorBlob.Reset();
    hr = D3DCompile(g_cursorPSCode, strlen(g_cursorPSCode), nullptr, nullptr, nullptr, "main", "ps_5_0", 0, 0, &psBlob, &errorBlob);
    if (FAILED(hr)) {
        if (errorBlob) std::cerr << "[DxgiCapture] PS compile error: " << (char*)errorBlob->GetBufferPointer() << std::endl;
        return false;
    }
    hr = m_device->CreatePixelShader(psBlob->GetBufferPointer(), psBlob->GetBufferSize(), nullptr, &m_cursorPS);
    if (FAILED(hr)) return false;

    // Constant buffer
    D3D11_BUFFER_DESC cbDesc{};
    cbDesc.ByteWidth = sizeof(CursorParams);
    cbDesc.Usage = D3D11_USAGE_DYNAMIC;
    cbDesc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    cbDesc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    hr = m_device->CreateBuffer(&cbDesc, nullptr, &m_cursorCB);
    if (FAILED(hr)) return false;

    // Alpha Blend State
    D3D11_BLEND_DESC blendDesc{};
    blendDesc.RenderTarget[0].BlendEnable = TRUE;
    blendDesc.RenderTarget[0].SrcBlend = D3D11_BLEND_SRC_ALPHA;
    blendDesc.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
    blendDesc.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
    blendDesc.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE;
    blendDesc.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
    blendDesc.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
    blendDesc.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
    hr = m_device->CreateBlendState(&blendDesc, &m_blendState);
    if (FAILED(hr)) return false;

    // Rasterizer state (no culling)
    D3D11_RASTERIZER_DESC rastDesc{};
    rastDesc.FillMode = D3D11_FILL_SOLID;
    rastDesc.CullMode = D3D11_CULL_NONE;
    hr = m_device->CreateRasterizerState(&rastDesc, &m_rasterizerState);
    if (FAILED(hr)) return false;

    // Sampler state (clamp)
    D3D11_SAMPLER_DESC sampDesc{};
    sampDesc.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    sampDesc.AddressU = D3D11_TEXTURE_ADDRESS_CLAMP;
    sampDesc.AddressV = D3D11_TEXTURE_ADDRESS_CLAMP;
    sampDesc.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    hr = m_device->CreateSamplerState(&sampDesc, &m_samplerState);
    if (FAILED(hr)) return false;

    // Load initial cursor shape so cursor is available immediately
    FallbackCursorShape();

    return true;
}

void DxgiCapture::UpdateCursorTexture(const uint32_t* pixels, UINT width, UINT height) {
    if (!pixels || width == 0 || height == 0 || !m_device) return;

    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = width;
    desc.Height = height;
    desc.MipLevels = 1;
    desc.ArraySize = 1;
    desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.Usage = D3D11_USAGE_DEFAULT;
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;

    D3D11_SUBRESOURCE_DATA initData{};
    initData.pSysMem = pixels;
    initData.SysMemPitch = width * sizeof(uint32_t);

    m_cursorSRV.Reset();
    m_cursorTexture.Reset();

    HRESULT hr = m_device->CreateTexture2D(&desc, &initData, &m_cursorTexture);
    if (FAILED(hr)) return;

    D3D11_SHADER_RESOURCE_VIEW_DESC srvDesc{};
    srvDesc.Format = desc.Format;
    srvDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
    srvDesc.Texture2D.MipLevels = 1;

    m_device->CreateShaderResourceView(m_cursorTexture.Get(), &srvDesc, &m_cursorSRV);
}

void DxgiCapture::FallbackCursorShape() {
    CURSORINFO ci = { sizeof(ci) };
    if (GetCursorInfo(&ci) && (ci.flags & CURSOR_SHOWING) && ci.hCursor) {
        ICONINFO ii = {};
        if (GetIconInfo(ci.hCursor, &ii)) {
            m_cursorHotSpot.x = ii.xHotspot;
            m_cursorHotSpot.y = ii.yHotspot;

            BITMAP bm = {};
            HBITMAP hBmp = ii.hbmColor ? ii.hbmColor : ii.hbmMask;
            if (GetObject(hBmp, sizeof(bm), &bm)) {
                UINT width = bm.bmWidth;
                UINT height = ii.hbmColor ? bm.bmHeight : (bm.bmHeight / 2);
                m_cursorWidth = width;
                m_cursorHeight = height;

                HDC hdcScreen = GetDC(nullptr);
                HDC hdcMem = CreateCompatibleDC(hdcScreen);

                BITMAPINFO bi = {};
                bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
                bi.bmiHeader.biWidth = width;
                bi.bmiHeader.biHeight = -(LONG)height; // top-down
                bi.bmiHeader.biPlanes = 1;
                bi.bmiHeader.biBitCount = 32;
                bi.bmiHeader.biCompression = BI_RGB;

                std::vector<uint32_t> pixels(width * height, 0);
                if (ii.hbmColor) {
                    GetDIBits(hdcMem, ii.hbmColor, 0, height, pixels.data(), &bi, DIB_RGB_COLORS);
                    bool hasAlpha = false;
                    for (uint32_t p : pixels) {
                        if ((p & 0xFF000000) != 0) { hasAlpha = true; break; }
                    }
                    if (!hasAlpha) {
                        for (uint32_t& p : pixels) {
                            if (p != 0) p |= 0xFF000000;
                        }
                    }
                } else if (ii.hbmMask) {
                    HBITMAP hDib = CreateDIBSection(hdcMem, &bi, DIB_RGB_COLORS, nullptr, nullptr, 0);
                    HBITMAP hOld = (HBITMAP)SelectObject(hdcMem, hDib);
                    DrawIconEx(hdcMem, 0, 0, ci.hCursor, width, height, 0, nullptr, DI_NORMAL);
                    GetDIBits(hdcMem, hDib, 0, height, pixels.data(), &bi, DIB_RGB_COLORS);
                    SelectObject(hdcMem, hOld);
                    DeleteObject(hDib);
                }

                DeleteDC(hdcMem);
                ReleaseDC(nullptr, hdcScreen);

                UpdateCursorTexture(pixels.data(), width, height);
            }

            if (ii.hbmColor) DeleteObject(ii.hbmColor);
            if (ii.hbmMask) DeleteObject(ii.hbmMask);
            return;
        }
    }

    CreateDefaultArrowCursor();
}

void DxgiCapture::CreateDefaultArrowCursor() {
    const UINT w = 16, h = 24;
    m_cursorWidth = w;
    m_cursorHeight = h;
    m_cursorHotSpot = { 0, 0 };

    std::vector<uint32_t> pixels(w * h, 0);
    for (UINT y = 0; y < h; ++y) {
        for (UINT x = 0; x < w; ++x) {
            if (x == 0 && y < 16) {
                pixels[y * w + x] = 0xFF000000; // Left black border
            } else if (x == y && y < 16) {
                pixels[y * w + x] = 0xFF000000; // Diagonal black border
            } else if (y == 15 && x < 8) {
                pixels[y * w + x] = 0xFF000000; // Bottom black border
            } else if (x < y && y < 15 && x > 0) {
                pixels[y * w + x] = 0xFFFFFFFF; // White interior
            }
        }
    }
    UpdateCursorTexture(pixels.data(), w, h);
}

void DxgiCapture::UpdateCursorShape(const DXGI_OUTDUPL_FRAME_INFO& frameInfo) {
    if (frameInfo.PointerShapeBufferSize == 0) return;

    std::vector<uint8_t> shapeBuffer(frameInfo.PointerShapeBufferSize);
    UINT requiredSize = 0;
    DXGI_OUTDUPL_POINTER_SHAPE_INFO shapeInfo{};

    HRESULT hr = m_duplication->GetFramePointerShape(
        (UINT)shapeBuffer.size(),
        shapeBuffer.data(),
        &requiredSize,
        &shapeInfo
    );
    if (FAILED(hr)) return;

    m_cursorHotSpot = shapeInfo.HotSpot;
    m_cursorWidth = shapeInfo.Width;
    m_cursorHeight = shapeInfo.Height;

    std::vector<uint32_t> rgbaPixels;

    if (shapeInfo.Type == DXGI_OUTDUPL_POINTER_SHAPE_TYPE_COLOR) {
        rgbaPixels.resize(shapeInfo.Width * shapeInfo.Height);
        const uint8_t* src = shapeBuffer.data();
        for (UINT y = 0; y < shapeInfo.Height; ++y) {
            const uint32_t* srcRow = (const uint32_t*)(src + y * shapeInfo.Pitch);
            uint32_t* dstRow = rgbaPixels.data() + y * shapeInfo.Width;
            memcpy(dstRow, srcRow, shapeInfo.Width * sizeof(uint32_t));
        }
    } else if (shapeInfo.Type == DXGI_OUTDUPL_POINTER_SHAPE_TYPE_MONOCHROME) {
        UINT actualHeight = shapeInfo.Height / 2;
        m_cursorHeight = actualHeight;
        rgbaPixels.resize(shapeInfo.Width * actualHeight);

        const uint8_t* andMask = shapeBuffer.data();
        const uint8_t* xorMask = shapeBuffer.data() + actualHeight * shapeInfo.Pitch;

        for (UINT y = 0; y < actualHeight; ++y) {
            const uint8_t* andRow = andMask + y * shapeInfo.Pitch;
            const uint8_t* xorRow = xorMask + y * shapeInfo.Pitch;
            uint32_t* dstRow = rgbaPixels.data() + y * shapeInfo.Width;

            for (UINT x = 0; x < shapeInfo.Width; ++x) {
                uint8_t andBit = (andRow[x / 8] >> (7 - (x % 8))) & 1;
                uint8_t xorBit = (xorRow[x / 8] >> (7 - (x % 8))) & 1;

                if (andBit == 0 && xorBit == 0) {
                    dstRow[x] = 0xFF000000; // Black opaque
                } else if (andBit == 0 && xorBit == 1) {
                    dstRow[x] = 0xFFFFFFFF; // White opaque
                } else if (andBit == 1 && xorBit == 0) {
                    dstRow[x] = 0x00000000; // Transparent
                } else {
                    dstRow[x] = 0xFFFFFFFF; // Inverted / White
                }
            }
        }
    } else if (shapeInfo.Type == DXGI_OUTDUPL_POINTER_SHAPE_TYPE_MASKED_COLOR) {
        rgbaPixels.resize(shapeInfo.Width * shapeInfo.Height);
        const uint32_t* src = (const uint32_t*)shapeBuffer.data();
        for (UINT i = 0; i < shapeInfo.Width * shapeInfo.Height; ++i) {
            uint32_t pixel = src[i];
            if ((pixel & 0xFF000000) == 0) {
                rgbaPixels[i] = pixel | 0xFF000000;
            } else {
                rgbaPixels[i] = pixel;
            }
        }
    }

    if (!rgbaPixels.empty()) {
        UpdateCursorTexture(rgbaPixels.data(), m_cursorWidth, m_cursorHeight);
    }
}

void DxgiCapture::RenderCursor() {
    if (!m_captureCursor || !m_cursorVisible || !m_cursorSRV || !m_frameRTV || !m_context) return;

    D3D11_VIEWPORT vp{};
    vp.Width = (float)m_width;
    vp.Height = (float)m_height;
    vp.MinDepth = 0.0f;
    vp.MaxDepth = 1.0f;
    vp.TopLeftX = 0.0f;
    vp.TopLeftY = 0.0f;
    m_context->RSSetViewports(1, &vp);
    m_context->RSSetState(m_rasterizerState.Get());

    CursorParams cb{};
    cb.cursorRect[0] = (float)(m_cursorPos.x - m_cursorHotSpot.x);
    cb.cursorRect[1] = (float)(m_cursorPos.y - m_cursorHotSpot.y);
    cb.cursorRect[2] = (float)m_cursorWidth;
    cb.cursorRect[3] = (float)m_cursorHeight;
    cb.screenSize[0] = (float)m_width;
    cb.screenSize[1] = (float)m_height;

    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (SUCCEEDED(m_context->Map(m_cursorCB.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) {
        memcpy(mapped.pData, &cb, sizeof(cb));
        m_context->Unmap(m_cursorCB.Get(), 0);
    }

    ID3D11RenderTargetView* rtvs[1] = { m_frameRTV.Get() };
    m_context->OMSetRenderTargets(1, rtvs, nullptr);

    float blendFactor[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
    m_context->OMSetBlendState(m_blendState.Get(), blendFactor, 0xffffffff);

    m_context->IASetInputLayout(nullptr);
    m_context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);

    ID3D11Buffer* cbs[1] = { m_cursorCB.Get() };
    m_context->VSSetConstantBuffers(0, 1, cbs);
    m_context->VSSetShader(m_cursorVS.Get(), nullptr, 0);

    ID3D11ShaderResourceView* srvs[1] = { m_cursorSRV.Get() };
    m_context->PSSetShaderResources(0, 1, srvs);
    ID3D11SamplerState* samplers[1] = { m_samplerState.Get() };
    m_context->PSSetSamplers(0, 1, samplers);
    m_context->PSSetShader(m_cursorPS.Get(), nullptr, 0);

    m_context->Draw(6, 0);

    // Clean up bindings to avoid D3D11 pipeline hazard warnings
    ID3D11ShaderResourceView* nullSRV[1] = { nullptr };
    m_context->PSSetShaderResources(0, 1, nullSRV);
    ID3D11RenderTargetView* nullRTV[1] = { nullptr };
    m_context->OMSetRenderTargets(1, nullRTV, nullptr);
}

bool DxgiCapture::SetupDuplication() {
    CleanupDuplication();

    if (!m_output1 || !m_device) return false;

    // Ensure the calling thread has access rights to the active input desktop without leaking handles
    HDESK hDesk = OpenInputDesktop(0, FALSE, GENERIC_ALL);
    if (!hDesk) {
        hDesk = OpenInputDesktop(0, FALSE, DESKTOP_READOBJECTS | DESKTOP_SWITCHDESKTOP);
    }
    if (hDesk) {
        if (SetThreadDesktop(hDesk)) {
            if (m_inputDesktop && m_inputDesktop != hDesk) {
                CloseDesktop(m_inputDesktop);
            }
            m_inputDesktop = hDesk;
        } else {
            CloseDesktop(hDesk);
        }
    }

    HRESULT hr = m_output1->DuplicateOutput(m_device.Get(), &m_duplication);
    if (FAILED(hr)) {
        char errBuf[128];
        snprintf(errBuf, sizeof(errBuf), "DuplicateOutput failed (0x%08lX)", hr);
        m_initError = errBuf;
        OutputDebugStringA(errBuf);
        std::cerr << "[DxgiCapture] " << errBuf << std::endl;
        return false;
    }

    DXGI_OUTDUPL_DESC duplDesc{};
    m_duplication->GetDesc(&duplDesc);
    m_width = duplDesc.ModeDesc.Width;
    m_height = duplDesc.ModeDesc.Height;

    // 1. Create clean desktop texture (received directly from DDA without cursor)
    m_desktopFormat = DXGI_FORMAT_B8G8R8A8_UNORM;
    D3D11_TEXTURE2D_DESC texDesc{};
    texDesc.Width = m_width;
    texDesc.Height = m_height;
    texDesc.MipLevels = 1;
    texDesc.ArraySize = 1;
    texDesc.Format = m_desktopFormat;
    texDesc.SampleDesc.Count = 1;
    texDesc.SampleDesc.Quality = 0;
    texDesc.Usage = D3D11_USAGE_DEFAULT;
    texDesc.BindFlags = D3D11_BIND_SHADER_RESOURCE;

    hr = m_device->CreateTexture2D(&texDesc, nullptr, &m_desktopTexture);
    if (FAILED(hr)) {
        std::cerr << "[DxgiCapture] CreateTexture2D for desktop texture failed." << std::endl;
        return false;
    }

    // 2. Create frame texture (with RenderTarget support for compositing cursor)
    texDesc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
    hr = m_device->CreateTexture2D(&texDesc, nullptr, &m_frameTexture);
    if (FAILED(hr)) {
        std::cerr << "[DxgiCapture] CreateTexture2D for composite frame texture failed." << std::endl;
        return false;
    }

    // 3. Create RTV for cursor compositing
    hr = m_device->CreateRenderTargetView(m_frameTexture.Get(), nullptr, &m_frameRTV);
    if (FAILED(hr)) {
        std::cerr << "[DxgiCapture] CreateRenderTargetView failed." << std::endl;
        return false;
    }

    // 4. Create SRV for reading final composited frame (by ImGui or encoder)
    D3D11_SHADER_RESOURCE_VIEW_DESC srvDesc{};
    srvDesc.Format = texDesc.Format;
    srvDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
    srvDesc.Texture2D.MipLevels = 1;
    hr = m_device->CreateShaderResourceView(m_frameTexture.Get(), &srvDesc, &m_srv);
    if (FAILED(hr)) {
        std::cerr << "[DxgiCapture] CreateShaderResourceView failed." << std::endl;
    }

    // 5. Initialize GPU Cursor Pipeline
    if (!InitCursorRenderer()) {
        std::cerr << "[DxgiCapture] InitCursorRenderer failed." << std::endl;
    }

    return true;
}

void DxgiCapture::CleanupDuplication() {
    m_cursorSRV.Reset();
    m_cursorTexture.Reset();
    m_cursorVS.Reset();
    m_cursorPS.Reset();
    m_cursorCB.Reset();
    m_blendState.Reset();
    m_rasterizerState.Reset();
    m_samplerState.Reset();

    m_srv.Reset();
    m_frameRTV.Reset();
    m_frameTexture.Reset();
    m_desktopTexture.Reset();
    m_stagingTexture.Reset();
    m_duplication.Reset();

    m_frameAcquired = false;
    m_hasNewFrame = false;
    m_hasDesktopFrame = false;
    m_dirtyRects.clear();
    m_moveRects.clear();
}

CaptureStatus DxgiCapture::AcquireFrame(uint32_t timeoutMs) {
    if (!m_duplication) {
        if (!SetupDuplication()) return CaptureStatus::Error;
    }

    DXGI_OUTDUPL_FRAME_INFO frameInfo{};
    Microsoft::WRL::ComPtr<IDXGIResource> desktopResource;

    HRESULT hr = m_duplication->AcquireNextFrame(timeoutMs, &frameInfo, &desktopResource);
    if (hr == DXGI_ERROR_WAIT_TIMEOUT) {
        m_hasNewFrame = false;
        return CaptureStatus::Timeout;
    }

    if (hr == DXGI_ERROR_ACCESS_LOST) {
        std::cerr << "[DxgiCapture] Access lost. Reinitializing duplication..." << std::endl;
        SetupDuplication();
        m_hasNewFrame = false;
        return CaptureStatus::AccessLost;
    }

    if (FAILED(hr)) {
        m_hasNewFrame = false;
        return CaptureStatus::Error;
    }

    // 1. Process Screen Damage Tracking (Dirty & Move Rects)
    m_dirtyRects.clear();
    m_moveRects.clear();

    if (frameInfo.TotalMetadataBufferSize > 0) {
        UINT dirtySize = 0;
        hr = m_duplication->GetFrameDirtyRects(0, nullptr, &dirtySize);
        if (dirtySize > 0) {
            m_dirtyRects.resize(dirtySize / sizeof(RECT));
            m_duplication->GetFrameDirtyRects(dirtySize, m_dirtyRects.data(), &dirtySize);
        }

        UINT moveSize = 0;
        hr = m_duplication->GetFrameMoveRects(0, nullptr, &moveSize);
        if (moveSize > 0) {
            m_moveRects.resize(moveSize / sizeof(DXGI_OUTDUPL_MOVE_RECT));
            m_duplication->GetFrameMoveRects(moveSize, m_moveRects.data(), &moveSize);
        }
    }

    // 2. Process Cursor Updates
    if (frameInfo.LastMouseUpdateTime.QuadPart > 0) {
        m_cursorPos = frameInfo.PointerPosition.Position;
        m_cursorVisible = frameInfo.PointerPosition.Visible != 0;
    }

    if (frameInfo.PointerShapeBufferSize > 0) {
        UpdateCursorShape(frameInfo);
    }

    // 3. Update Video Surfaces
    // Only accept desktopResource when LastPresentTime > 0 (zero means no desktop image update — copying it yields black zeros).
    bool gotDesktopImage = false;
    if (desktopResource && frameInfo.LastPresentTime.QuadPart > 0) {
        Microsoft::WRL::ComPtr<ID3D11Texture2D> desktopTex;
        if (SUCCEEDED(desktopResource.As(&desktopTex)) && m_desktopTexture) {
            D3D11_TEXTURE2D_DESC srcDesc{};
            desktopTex->GetDesc(&srcDesc);

            // Handle HDR (R16G16B16A16_FLOAT) / 10-bit (R10G10B10A2_UNORM) / resolution changes cleanly
            // so CopyResource never fails silently due to format or dimension mismatch.
            if (srcDesc.Format != m_desktopFormat ||
                (int)srcDesc.Width != m_width || (int)srcDesc.Height != m_height) {
                m_desktopFormat = srcDesc.Format;
                m_width = (int)srcDesc.Width;
                m_height = (int)srcDesc.Height;

                m_srv.Reset();
                m_frameRTV.Reset();
                m_frameTexture.Reset();
                m_desktopTexture.Reset();
                m_stagingTexture.Reset();

                D3D11_TEXTURE2D_DESC texDesc{};
                texDesc.Width = m_width;
                texDesc.Height = m_height;
                texDesc.MipLevels = 1;
                texDesc.ArraySize = 1;
                texDesc.Format = m_desktopFormat;
                texDesc.SampleDesc.Count = 1;
                texDesc.SampleDesc.Quality = 0;
                texDesc.Usage = D3D11_USAGE_DEFAULT;
                texDesc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
                m_device->CreateTexture2D(&texDesc, nullptr, &m_desktopTexture);

                texDesc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
                if (SUCCEEDED(m_device->CreateTexture2D(&texDesc, nullptr, &m_frameTexture))) {
                    m_device->CreateRenderTargetView(m_frameTexture.Get(), nullptr, &m_frameRTV);
                    D3D11_SHADER_RESOURCE_VIEW_DESC srvDesc{};
                    srvDesc.Format = texDesc.Format;
                    srvDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
                    srvDesc.Texture2D.MipLevels = 1;
                    m_device->CreateShaderResourceView(m_frameTexture.Get(), &srvDesc, &m_srv);
                }
            }

            if (m_desktopTexture) {
                m_context->CopyResource(m_desktopTexture.Get(), desktopTex.Get());
                gotDesktopImage = true;
                m_hasDesktopFrame = true;
            }
        }
    }

    if (!m_hasDesktopFrame) {
        // Desktop duplication has not delivered an initial desktop image yet.
        // Never output or composite onto an empty/uninitialized texture surface!
        m_hasNewFrame = false;
        m_duplication->ReleaseFrame();
        return CaptureStatus::Timeout;
    }

    // Frame has new content if either the desktop image updated OR the cursor moved
    if (gotDesktopImage || frameInfo.LastMouseUpdateTime.QuadPart > 0) {
        m_hasNewFrame = true;
        if (m_desktopTexture && m_frameTexture) {
            // Copy clean desktop to composite surface
            m_context->CopyResource(m_frameTexture.Get(), m_desktopTexture.Get());

            // Composite cursor on GPU if enabled
            if (m_captureCursor && m_cursorVisible) {
                RenderCursor();
            }
        }
    } else {
        m_hasNewFrame = false;
    }

    // Release frame immediately to release desktop lock
    m_duplication->ReleaseFrame();

    return CaptureStatus::Ok;
}

void DxgiCapture::ReleaseFrame() {
    // Desktop lock is automatically released after copy in AcquireFrame
}

static float HalfToFloat(uint16_t h) {
    uint32_t sign = (h & 0x8000u) << 16;
    uint32_t exp  = (h >> 10) & 0x1Fu;
    uint32_t mant = h & 0x3FFu;
    uint32_t bits = 0;
    if (exp == 0) {
        if (mant == 0) {
            bits = sign;
        } else {
            exp = 1;
            while ((mant & 0x400u) == 0) { mant <<= 1; --exp; }
            mant &= 0x3FFu;
            bits = sign | ((exp + 112) << 23) | (mant << 13);
        }
    } else if (exp == 31) {
        bits = sign | 0x7F800000u | (mant << 13);
    } else {
        bits = sign | ((exp + 112) << 23) | (mant << 13);
    }
    float out = 0.0f;
    std::memcpy(&out, &bits, sizeof(out));
    return out;
}

static inline uint8_t LinearToSrgbByte(float v) {
    v = std::clamp(v, 0.0f, 1.0f);
    float s = (v <= 0.0031308f) ? (v * 12.92f) : (1.055f * std::pow(v, 1.0f / 2.4f) - 0.055f);
    return (uint8_t)std::clamp((int)(s * 255.0f + 0.5f), 0, 255);
}

static void ConvertMappedFrameToRgba(const D3D11_MAPPED_SUBRESOURCE& mapped, DXGI_FORMAT fmt, int width, int height, std::vector<uint8_t>& rgba) {
    rgba.resize((size_t)width * height * 4);
    const uint8_t* src = (const uint8_t*)mapped.pData;
    for (int y = 0; y < height; ++y) {
        const uint8_t* rowSrc = src + (size_t)y * mapped.RowPitch;
        uint8_t* rowDst = rgba.data() + (size_t)y * width * 4;
        if (fmt == DXGI_FORMAT_R10G10B10A2_UNORM) {
            const uint32_t* p = (const uint32_t*)rowSrc;
            for (int x = 0; x < width; ++x) {
                uint32_t px = p[x];
                rowDst[x * 4 + 0] = (uint8_t)(((px >> 0)  & 0x3FFu) >> 2);
                rowDst[x * 4 + 1] = (uint8_t)(((px >> 10) & 0x3FFu) >> 2);
                rowDst[x * 4 + 2] = (uint8_t)(((px >> 20) & 0x3FFu) >> 2);
                rowDst[x * 4 + 3] = 255;
            }
        } else if (fmt == DXGI_FORMAT_R16G16B16A16_FLOAT) {
            const uint16_t* p = (const uint16_t*)rowSrc;
            for (int x = 0; x < width; ++x) {
                rowDst[x * 4 + 0] = LinearToSrgbByte(HalfToFloat(p[x * 4 + 0]));
                rowDst[x * 4 + 1] = LinearToSrgbByte(HalfToFloat(p[x * 4 + 1]));
                rowDst[x * 4 + 2] = LinearToSrgbByte(HalfToFloat(p[x * 4 + 2]));
                rowDst[x * 4 + 3] = 255;
            }
        } else if (fmt == DXGI_FORMAT_R8G8B8A8_UNORM || fmt == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB) {
            for (int x = 0; x < width; ++x) {
                rowDst[x * 4 + 0] = rowSrc[x * 4 + 0];
                rowDst[x * 4 + 1] = rowSrc[x * 4 + 1];
                rowDst[x * 4 + 2] = rowSrc[x * 4 + 2];
                rowDst[x * 4 + 3] = 255;
            }
        } else {
            // BGRA8 default
            for (int x = 0; x < width; ++x) {
                rowDst[x * 4 + 0] = rowSrc[x * 4 + 2];
                rowDst[x * 4 + 1] = rowSrc[x * 4 + 1];
                rowDst[x * 4 + 2] = rowSrc[x * 4 + 0];
                rowDst[x * 4 + 3] = 255;
            }
        }
    }
}

bool DxgiCapture::SaveFrameToPng(const char* filepath) {
    if (!m_device || !m_context || !m_frameTexture || m_width <= 0 || m_height <= 0 || !m_hasDesktopFrame)
        return false;

    D3D11_TEXTURE2D_DESC frameDesc{};
    m_frameTexture->GetDesc(&frameDesc);

    bool needStaging = !m_stagingTexture;
    if (m_stagingTexture) {
        D3D11_TEXTURE2D_DESC sd{};
        m_stagingTexture->GetDesc(&sd);
        if (sd.Width != frameDesc.Width || sd.Height != frameDesc.Height || sd.Format != frameDesc.Format) {
            m_stagingTexture.Reset();
            needStaging = true;
        }
    }

    if (needStaging) {
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width = frameDesc.Width;
        desc.Height = frameDesc.Height;
        desc.MipLevels = 1;
        desc.ArraySize = 1;
        desc.Format = frameDesc.Format;
        desc.SampleDesc.Count = 1;
        desc.Usage = D3D11_USAGE_STAGING;
        desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;

        HRESULT hr = m_device->CreateTexture2D(&desc, nullptr, &m_stagingTexture);
        if (FAILED(hr)) return false;
    }

    m_context->CopyResource(m_stagingTexture.Get(), m_frameTexture.Get());

    D3D11_MAPPED_SUBRESOURCE mapped{};
    HRESULT hr = m_context->Map(m_stagingTexture.Get(), 0, D3D11_MAP_READ, 0, &mapped);
    if (FAILED(hr)) return false;

    std::vector<uint8_t> rgba;
    ConvertMappedFrameToRgba(mapped, frameDesc.Format, (int)frameDesc.Width, (int)frameDesc.Height, rgba);
    m_context->Unmap(m_stagingTexture.Get(), 0);

    return stbi_write_png(filepath, (int)frameDesc.Width, (int)frameDesc.Height, 4, rgba.data(), (int)frameDesc.Width * 4) != 0;
}

bool DxgiCapture::CaptureScreenToFile(const char* filepath, bool captureCursor,
                                      int cropX, int cropY, int cropW, int cropH,
                                      int format, int quality, bool copyToClipboard,
                                      int displayIndex) {
    if (!filepath || !filepath[0]) return false;

    // Fast DXGI GPU capture path for full-monitor screenshots (supports exclusive-fullscreen & HDR/10-bit)
    if (cropW <= 0 || cropH <= 0) {
        DxgiCapture dxgi;
        dxgi.SetCaptureCursor(captureCursor);
        if (dxgi.Init(displayIndex)) {
            bool gotFrame = false;
            for (int attempt = 0; attempt < 15; ++attempt) {
                CaptureStatus st = dxgi.AcquireFrame(40);
                if (st == CaptureStatus::Ok && dxgi.HasDesktopFrame() && dxgi.GetTexture()) {
                    gotFrame = true;
                    break;
                }
            }
            if (gotFrame && dxgi.GetTexture()) {
                dxgi.GetContext()->Flush();
                D3D11_TEXTURE2D_DESC fd{};
                dxgi.GetTexture()->GetDesc(&fd);
                fd.BindFlags = 0;
                fd.MiscFlags = 0;
                fd.Usage = D3D11_USAGE_STAGING;
                fd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
                Microsoft::WRL::ComPtr<ID3D11Texture2D> staging;
                if (SUCCEEDED(dxgi.GetDevice()->CreateTexture2D(&fd, nullptr, &staging))) {
                    dxgi.GetContext()->CopyResource(staging.Get(), dxgi.GetTexture());
                    D3D11_MAPPED_SUBRESOURCE mapped{};
                    if (SUCCEEDED(dxgi.GetContext()->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &mapped))) {
                        int w = (int)fd.Width;
                        int h = (int)fd.Height;
                        std::vector<uint8_t> rgba;
                        ConvertMappedFrameToRgba(mapped, fd.Format, w, h, rgba);
                        dxgi.GetContext()->Unmap(staging.Get(), 0);

                        if (copyToClipboard) {
                            BITMAPINFO bmi{};
                            bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
                            bmi.bmiHeader.biWidth = w;
                            bmi.bmiHeader.biHeight = -h;
                            bmi.bmiHeader.biPlanes = 1;
                            bmi.bmiHeader.biBitCount = 32;
                            bmi.bmiHeader.biCompression = BI_RGB;
                            void* bits = nullptr;
                            HBITMAP hbm = CreateDIBSection(nullptr, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
                            if (hbm && bits) {
                                uint8_t* dst = (uint8_t*)bits;
                                for (int i = 0; i < w * h; ++i) {
                                    dst[i * 4 + 0] = rgba[i * 4 + 2];
                                    dst[i * 4 + 1] = rgba[i * 4 + 1];
                                    dst[i * 4 + 2] = rgba[i * 4 + 0];
                                    dst[i * 4 + 3] = 255;
                                }
                                if (OpenClipboard(nullptr)) {
                                    EmptyClipboard();
                                    if (SetClipboardData(CF_BITMAP, hbm) != nullptr) hbm = nullptr;
                                    CloseClipboard();
                                }
                                if (hbm) DeleteObject(hbm);
                            }
                        }

                        int res = 0;
                        if (format == 1) res = stbi_write_jpg(filepath, w, h, 4, rgba.data(), quality > 0 ? quality : 90);
                        else if (format == 2) res = stbi_write_bmp(filepath, w, h, 4, rgba.data());
                        else res = stbi_write_png(filepath, w, h, 4, rgba.data(), w * 4);
                        return res != 0;
                    }
                }
            }
        }
    }

    int virtX = GetSystemMetrics(SM_XVIRTUALSCREEN);
    int virtY = GetSystemMetrics(SM_YVIRTUALSCREEN);
    int virtW = GetSystemMetrics(SM_CXVIRTUALSCREEN);
    int virtH = GetSystemMetrics(SM_CYVIRTUALSCREEN);
    if (virtW <= 0 || virtH <= 0) {
        virtX = 0; virtY = 0;
        virtW = GetSystemMetrics(SM_CXSCREEN);
        virtH = GetSystemMetrics(SM_CYSCREEN);
    }
    if (virtW <= 0 || virtH <= 0) return false;

    int srcX = 0, srcY = 0;
    int finalW = GetSystemMetrics(SM_CXSCREEN);
    int finalH = GetSystemMetrics(SM_CYSCREEN);
    if (finalW <= 0 || finalH <= 0) {
        srcX = virtX; srcY = virtY; finalW = virtW; finalH = virtH;
    }

    if (cropW > 0 && cropH > 0) {
        srcX = std::clamp(cropX, virtX, virtX + virtW - 1);
        srcY = std::clamp(cropY, virtY, virtY + virtH - 1);
        finalW = std::min(cropW, (virtX + virtW) - srcX);
        finalH = std::min(cropH, (virtY + virtH) - srcY);
    }
    if (finalW <= 0 || finalH <= 0) return false;

    HDC hdcScreen = GetDC(nullptr);
    if (!hdcScreen) return false;

    HDC hdcMem = CreateCompatibleDC(hdcScreen);
    if (!hdcMem) {
        ReleaseDC(nullptr, hdcScreen);
        return false;
    }
    HBITMAP hbm = CreateCompatibleBitmap(hdcScreen, finalW, finalH);
    if (!hbm) {
        DeleteDC(hdcMem);
        ReleaseDC(nullptr, hdcScreen);
        return false;
    }
    HGDIOBJ hOld = SelectObject(hdcMem, hbm);

    if (!BitBlt(hdcMem, 0, 0, finalW, finalH, hdcScreen, srcX, srcY, SRCCOPY)) {
        SelectObject(hdcMem, hOld);
        DeleteObject(hbm);
        DeleteDC(hdcMem);
        ReleaseDC(nullptr, hdcScreen);
        return false;
    }

    // Draw mouse cursor if in bounds
    if (captureCursor) {
        CURSORINFO ci{};
        ci.cbSize = sizeof(ci);
        if (GetCursorInfo(&ci) && (ci.flags & CURSOR_SHOWING)) {
            int cx = ci.ptScreenPos.x - srcX;
            int cy = ci.ptScreenPos.y - srcY;
            if (cx >= 0 && cx < finalW && cy >= 0 && cy < finalH) {
                ICONINFO ii{};
                if (GetIconInfo(ci.hCursor, &ii)) {
                    DrawIconEx(hdcMem, cx - ii.xHotspot, cy - ii.yHotspot,
                               ci.hCursor, 0, 0, 0, nullptr, DI_NORMAL);
                    if (ii.hbmMask) DeleteObject(ii.hbmMask);
                    if (ii.hbmColor) DeleteObject(ii.hbmColor);
                } else {
                    DrawIconEx(hdcMem, cx, cy, ci.hCursor, 0, 0, 0, nullptr, DI_NORMAL);
                }
            }
        }
    }

    BITMAPINFOHEADER bih{};
    bih.biSize = sizeof(BITMAPINFOHEADER);
    bih.biWidth = finalW;
    bih.biHeight = -finalH; // top-down
    bih.biPlanes = 1;
    bih.biBitCount = 32;
    bih.biCompression = BI_RGB;

    std::vector<uint8_t> bgra((size_t)finalW * (size_t)finalH * 4);
    GetDIBits(hdcMem, hbm, 0, finalH, bgra.data(), (BITMAPINFO*)&bih, DIB_RGB_COLORS);

    // Deselect hbm BEFORE transferring ownership to the clipboard!
    SelectObject(hdcMem, hOld);
    DeleteDC(hdcMem);
    ReleaseDC(nullptr, hdcScreen);

    // Auto-copy captured image to Windows clipboard (SetClipboardData takes ownership on success!)
    if (copyToClipboard) {
        if (OpenClipboard(nullptr)) {
            EmptyClipboard();
            if (SetClipboardData(CF_BITMAP, hbm) != nullptr) {
                hbm = nullptr; // Clipboard now owns hbm — do NOT DeleteObject it!
            }
            CloseClipboard();
        }
    }
    if (hbm) {
        DeleteObject(hbm);
    }

    // Convert BGRA to RGBA row by row
    for (int i = 0; i < finalW * finalH; ++i) {
        uint8_t b = bgra[i * 4 + 0];
        uint8_t r = bgra[i * 4 + 2];
        bgra[i * 4 + 0] = r;
        bgra[i * 4 + 2] = b;
        bgra[i * 4 + 3] = 255;
    }

    int res = 0;
    if (format == 1) { // JPG
        res = stbi_write_jpg(filepath, finalW, finalH, 4, bgra.data(), quality > 0 ? quality : 90);
    } else if (format == 2) { // BMP
        res = stbi_write_bmp(filepath, finalW, finalH, 4, bgra.data());
    } else { // PNG (Default)
        res = stbi_write_png(filepath, finalW, finalH, 4, bgra.data(), finalW * 4);
    }
    return res != 0;
}

void DxgiCapture::Destroy() {
    CleanupDuplication();
    m_output1.Reset();
    m_adapter.Reset();
    m_context.Reset();
    m_device.Reset();
    if (m_inputDesktop) {
        CloseDesktop(m_inputDesktop);
        m_inputDesktop = nullptr;
    }
}

} // namespace gsr
