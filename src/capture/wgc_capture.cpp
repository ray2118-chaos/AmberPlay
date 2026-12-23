#include "capture/wgc_capture.h"

#include <windows.h>
#include <dwmapi.h>
#include <d3d11.h>
#include <d3d11_4.h>
#include <dxgi1_2.h>
#include <wrl/client.h>
#include <mutex>
#include <iostream>
#include <vector>
#include <algorithm>

// WinRT & C++/WinRT headers
#include <unknwn.h>
#include <winrt/base.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Graphics.Capture.h>
#include <winrt/Windows.Graphics.DirectX.h>
#include <winrt/Windows.Graphics.DirectX.Direct3D11.h>

#include <Windows.Graphics.Capture.Interop.h>
#include <windows.graphics.directx.direct3d11.interop.h>

#define STBIW_WINDOWS_UTF8
#define STB_IMAGE_WRITE_STATIC
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "stb_image_write.h"

namespace gsr {

class WgcCaptureImpl {
public:
    WgcCaptureImpl() = default;
    ~WgcCaptureImpl() { Destroy(); }

    bool InitForWindow(HWND hwnd, ID3D11Device* device, ID3D11DeviceContext* context) {
        Destroy();

        if (!IsWindow(hwnd)) {
            std::cerr << "[-] [WgcCapture] Invalid window handle HWND: " << hwnd << std::endl;
            return false;
        }

        m_targetHwnd = hwnd;

        try {
            winrt::init_apartment(winrt::apartment_type::multi_threaded);
        } catch (...) {}

        if (!SetupD3D11(device, context)) {
            return false;
        }

        // 1. Create GraphicsCaptureItem via Interop
        auto factory = winrt::get_activation_factory<winrt::Windows::Graphics::Capture::GraphicsCaptureItem, IGraphicsCaptureItemInterop>();
        winrt::Windows::Graphics::Capture::GraphicsCaptureItem item{ nullptr };
        HRESULT hr = factory->CreateForWindow(hwnd, winrt::guid_of<winrt::Windows::Graphics::Capture::GraphicsCaptureItem>(), winrt::put_abi(item));
        if (FAILED(hr) || !item) {
            std::cerr << "[-] [WgcCapture] CreateForWindow failed for HWND " << hwnd << " hr=" << std::hex << hr << std::dec << std::endl;
            return false;
        }

        m_item = item;
        return StartCaptureSession();
    }

    bool InitForMonitor(HMONITOR monitor, ID3D11Device* device, ID3D11DeviceContext* context) {
        Destroy();

        if (!monitor) {
            monitor = MonitorFromPoint(POINT{ 0, 0 }, MONITOR_DEFAULTTOPRIMARY);
        }
        if (!monitor) return false;
        m_targetHwnd = nullptr;

        try {
            winrt::init_apartment(winrt::apartment_type::multi_threaded);
        } catch (...) {}

        if (!SetupD3D11(device, context)) {
            return false;
        }

        auto factory = winrt::get_activation_factory<winrt::Windows::Graphics::Capture::GraphicsCaptureItem, IGraphicsCaptureItemInterop>();
        winrt::Windows::Graphics::Capture::GraphicsCaptureItem item{ nullptr };
        HRESULT hr = factory->CreateForMonitor(monitor, winrt::guid_of<winrt::Windows::Graphics::Capture::GraphicsCaptureItem>(), winrt::put_abi(item));
        if (FAILED(hr) || !item) {
            std::cerr << "[-] [WgcCapture] CreateForMonitor failed hr=" << std::hex << hr << std::dec << std::endl;
            return false;
        }

        m_item = item;
        return StartCaptureSession();
    }

    CaptureStatus AcquireFrame(uint32_t timeoutMs) {
        if (!m_isCapturing || !m_framePool) return CaptureStatus::Error;

        DWORD waitRes = WaitForSingleObject(m_frameEvent, timeoutMs);

        winrt::Windows::Graphics::Capture::Direct3D11CaptureFrame frame{ nullptr };
        try {
            // Drain queue so we always acquire the freshest frame and release previous buffers
            while (auto next = m_framePool.TryGetNextFrame()) {
                if (frame) {
                    try { frame.Close(); } catch (...) {}
                }
                frame = next;
            }
        } catch (...) {}

        if (!frame) {
            return (waitRes == WAIT_OBJECT_0) ? CaptureStatus::Ok : CaptureStatus::Timeout;
        }

        // Handle possible frame pool size mismatch (e.g. window resize)
        auto contentSize = frame.ContentSize();
        int curW = contentSize.Width;
        int curH = contentSize.Height;
        if (curW % 2 != 0) curW++;
        if (curH % 2 != 0) curH++;

        if (curW > 0 && curH > 0 && (curW != m_poolWidth || curH != m_poolHeight)) {
            m_poolWidth = curW;
            m_poolHeight = curH;
            m_width = curW;
            m_height = curH;
            // Close frame before recreating pool
            try { frame.Close(); } catch (...) {}
            frame = nullptr;
            m_currentTexture.Reset();
            m_srv.Reset();
            CreateCurrentTexture(curW, curH);
            try {
                winrt::Windows::Graphics::SizeInt32 newSize{ curW, curH };
                m_framePool.Recreate(m_winrtDevice,
                                     winrt::Windows::Graphics::DirectX::DirectXPixelFormat::B8G8R8A8UIntNormalized,
                                     3,
                                     newSize);
            } catch (...) {}
            return CaptureStatus::Timeout;
        }

        // Extract native ID3D11Texture2D from WinRT surface
        try {
            auto surface = frame.Surface();
            auto access = surface.as<Windows::Graphics::DirectX::Direct3D11::IDirect3DDxgiInterfaceAccess>();
            Microsoft::WRL::ComPtr<ID3D11Texture2D> frameTex;
            HRESULT hr = access->GetInterface(IID_PPV_ARGS(&frameTex));
            if (SUCCEEDED(hr) && frameTex) {
                D3D11_TEXTURE2D_DESC fDesc{};
                frameTex->GetDesc(&fDesc);

                if (fDesc.Width == (UINT)m_width && fDesc.Height == (UINT)m_height) {
                    m_context->CopyResource(m_currentTexture.Get(), frameTex.Get());
                } else {
                    D3D11_BOX box{};
                    box.left = 0;
                    box.top = 0;
                    box.front = 0;
                    box.right = std::min((UINT)m_width, fDesc.Width);
                    box.bottom = std::min((UINT)m_height, fDesc.Height);
                    box.back = 1;
                    m_context->CopySubresourceRegion(m_currentTexture.Get(), 0, 0, 0, 0, frameTex.Get(), 0, &box);
                }
            }
        } catch (...) {}

        try { frame.Close(); } catch (...) {}
        return CaptureStatus::Ok;
    }

    void ReleaseFrame() {
    }

    bool SaveFrameToPng(const char* filepath) {
        if (!m_currentTexture || !m_context || !m_device || m_width <= 0 || m_height <= 0)
            return false;

        D3D11_TEXTURE2D_DESC sDesc{};
        sDesc.Width = m_width;
        sDesc.Height = m_height;
        sDesc.MipLevels = 1;
        sDesc.ArraySize = 1;
        sDesc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        sDesc.SampleDesc.Count = 1;
        sDesc.Usage = D3D11_USAGE_STAGING;
        sDesc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;

        Microsoft::WRL::ComPtr<ID3D11Texture2D> staging;
        HRESULT hr = m_device->CreateTexture2D(&sDesc, nullptr, &staging);
        if (FAILED(hr)) return false;

        m_context->CopyResource(staging.Get(), m_currentTexture.Get());

        D3D11_MAPPED_SUBRESOURCE mapped{};
        hr = m_context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &mapped);
        if (FAILED(hr)) return false;

        std::vector<uint8_t> rgba(m_width * m_height * 4);
        const uint8_t* src = (const uint8_t*)mapped.pData;
        for (int y = 0; y < m_height; ++y) {
            const uint8_t* rowSrc = src + y * mapped.RowPitch;
            uint8_t* rowDst = rgba.data() + y * m_width * 4;
            for (int x = 0; x < m_width; ++x) {
                rowDst[x * 4 + 0] = rowSrc[x * 4 + 2]; // R
                rowDst[x * 4 + 1] = rowSrc[x * 4 + 1]; // G
                rowDst[x * 4 + 2] = rowSrc[x * 4 + 0]; // B
                rowDst[x * 4 + 3] = 255;               // A
            }
        }
        m_context->Unmap(staging.Get(), 0);

        return stbi_write_png(filepath, m_width, m_height, 4, rgba.data(), m_width * 4) != 0;
    }

    void Destroy() {
        m_isCapturing = false;

        if (m_framePool && m_frameArrivedToken.value != 0) {
            try { m_framePool.FrameArrived(m_frameArrivedToken); } catch (...) {}
            m_frameArrivedToken = {};
        }

        if (m_session) {
            try { m_session.Close(); } catch (...) {}
            m_session = nullptr;
        }

        if (m_framePool) {
            try { m_framePool.Close(); } catch (...) {}
            m_framePool = nullptr;
        }

        if (m_frameEvent) {
            SetEvent(m_frameEvent);
            CloseHandle(m_frameEvent);
            m_frameEvent = nullptr;
        }

        m_currentTexture.Reset();
        m_srv.Reset();
        m_item = nullptr;
        m_winrtDevice = nullptr;
        m_targetHwnd = nullptr;
        m_width = 0;
        m_height = 0;
        m_poolWidth = 0;
        m_poolHeight = 0;
    }

    ID3D11Texture2D* GetTexture() const { return m_currentTexture.Get(); }
    ID3D11ShaderResourceView* GetSRV() const { return m_srv.Get(); }
    ID3D11Device* GetDevice() const { return m_device.Get(); }
    ID3D11DeviceContext* GetContext() const { return m_context.Get(); }
    int GetWidth() const { return m_width; }
    int GetHeight() const { return m_height; }
    HWND GetTargetHwnd() const { return m_targetHwnd; }
    bool IsCapturing() const { return m_isCapturing; }

    void SetCaptureCursor(bool capture) {
        m_captureCursor = capture;
        if (m_session) {
            try { m_session.IsCursorCaptureEnabled(capture); } catch (...) {}
        }
    }

    void SetBorderRequired(bool required) {
        m_borderRequired = required;
        if (m_session) {
            try { m_session.IsBorderRequired(required); } catch (...) {}
        }
    }

    void SetPreferredAdapterVendor(int vendorMode) {
        m_preferredVendor = vendorMode;
    }

private:
    static Microsoft::WRL::ComPtr<IDXGIAdapter1> SelectPreferredAdapter(int vendorMode) {
        Microsoft::WRL::ComPtr<IDXGIFactory1> factory;
        if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory))) || !factory) return nullptr;

        Microsoft::WRL::ComPtr<IDXGIAdapter1> best;
        int bestScore = -1;
        SIZE_T bestVram = 0;

        for (UINT i = 0; ; ++i) {
            Microsoft::WRL::ComPtr<IDXGIAdapter1> adapter;
            if (factory->EnumAdapters1(i, &adapter) == DXGI_ERROR_NOT_FOUND) break;
            DXGI_ADAPTER_DESC1 desc{};
            if (FAILED(adapter->GetDesc1(&desc))) continue;
            if (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) continue;

            std::wstring name = desc.Description;
            bool isNvidia = (name.find(L"NVIDIA") != std::wstring::npos || name.find(L"GeForce") != std::wstring::npos);
            bool isAmd    = (name.find(L"AMD") != std::wstring::npos || name.find(L"Radeon") != std::wstring::npos);
            bool isIntel  = (name.find(L"Intel") != std::wstring::npos || name.find(L"Arc") != std::wstring::npos);

            int score = 0;
            if (vendorMode == 2) { // NVIDIA preferred
                score = isNvidia ? 100 : 10;
            } else if (vendorMode == 1) { // AMD preferred
                score = isAmd ? 100 : 10;
            } else if (vendorMode == 3) { // Intel preferred
                score = isIntel ? 100 : 10;
            } else { // Auto: prefer discrete GPU (NVIDIA > largest-VRAM GPU) so muxless laptops use NVENC!
                if (isNvidia) score = 100;
                else if (isAmd && desc.DedicatedVideoMemory >= (2ULL * 1024 * 1024 * 1024)) score = 90;
                else if (isIntel && desc.DedicatedVideoMemory >= (2ULL * 1024 * 1024 * 1024)) score = 85;
                else if (isAmd) score = 40;
                else if (isIntel) score = 30;
                else score = 20;
            }

            if (score > bestScore || (score == bestScore && desc.DedicatedVideoMemory > bestVram)) {
                bestScore = score;
                bestVram = desc.DedicatedVideoMemory;
                best = adapter;
            }
        }
        return best;
    }

    bool SetupD3D11(ID3D11Device* device, ID3D11DeviceContext* context) {
        if (device && context) {
            m_device = device;
            m_context = context;
        } else {
            D3D_FEATURE_LEVEL featureLevels[] = { D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0 };
            D3D_FEATURE_LEVEL featureLevel;
            UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;

            Microsoft::WRL::ComPtr<IDXGIAdapter1> chosenAdapter = SelectPreferredAdapter(m_preferredVendor);
            HRESULT hr = E_FAIL;
            if (chosenAdapter) {
                DXGI_ADAPTER_DESC1 desc{};
                chosenAdapter->GetDesc1(&desc);
                std::wcout << L"[WgcCapture] Using D3D11 adapter: " << desc.Description
                           << L" (" << (desc.DedicatedVideoMemory / (1024 * 1024)) << L" MB VRAM)" << std::endl;
                hr = D3D11CreateDevice(chosenAdapter.Get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr, flags,
                                       featureLevels, 2, D3D11_SDK_VERSION,
                                       &m_device, &featureLevel, &m_context);
            }
            if (FAILED(hr)) {
                hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, flags,
                                       featureLevels, 2, D3D11_SDK_VERSION,
                                       &m_device, &featureLevel, &m_context);
            }
            if (FAILED(hr)) {
                std::cerr << "[-] [WgcCapture] D3D11CreateDevice failed." << std::endl;
                return false;
            }
        }

        // Enable multithread protection on D3D11 device
        Microsoft::WRL::ComPtr<ID3D11Multithread> multithread;
        if (SUCCEEDED(m_device.As(&multithread))) {
            multithread->SetMultithreadProtected(TRUE);
        }

        // Create WinRT Direct3DDevice wrapper
        Microsoft::WRL::ComPtr<IDXGIDevice> dxgiDevice;
        HRESULT hr = m_device.As(&dxgiDevice);
        if (FAILED(hr)) return false;

        winrt::com_ptr<::IInspectable> inspectable;
        hr = CreateDirect3D11DeviceFromDXGIDevice(dxgiDevice.Get(), inspectable.put());
        if (FAILED(hr)) {
            std::cerr << "[-] [WgcCapture] CreateDirect3D11DeviceFromDXGIDevice failed: " << std::hex << hr << std::dec << std::endl;
            return false;
        }

        m_winrtDevice = inspectable.as<winrt::Windows::Graphics::DirectX::Direct3D11::IDirect3DDevice>();
        return true;
    }

    bool StartCaptureSession() {
        winrt::Windows::Graphics::SizeInt32 itemSize = m_item.Size();
        if (itemSize.Width <= 0 || itemSize.Height <= 0) {
            if (m_targetHwnd) {
                RECT rc;
                GetClientRect(m_targetHwnd, &rc);
                itemSize.Width = std::max(2, (int)(rc.right - rc.left));
                itemSize.Height = std::max(2, (int)(rc.bottom - rc.top));
            } else {
                itemSize.Width = 1920;
                itemSize.Height = 1080;
            }
        }

        if (itemSize.Width % 2 != 0) itemSize.Width++;
        if (itemSize.Height % 2 != 0) itemSize.Height++;

        m_width = itemSize.Width;
        m_height = itemSize.Height;

        if (!CreateCurrentTexture(m_width, m_height)) {
            std::cerr << "[-] [WgcCapture] Failed to create output texture." << std::endl;
            return false;
        }

        m_poolWidth = itemSize.Width;
        m_poolHeight = itemSize.Height;

        // Create Frame Pool (3 buffers so pool never starves on foreground focus transitions)
        m_framePool = winrt::Windows::Graphics::Capture::Direct3D11CaptureFramePool::CreateFreeThreaded(
            m_winrtDevice,
            winrt::Windows::Graphics::DirectX::DirectXPixelFormat::B8G8R8A8UIntNormalized,
            3,
            itemSize
        );

        // Create Session
        m_session = m_framePool.CreateCaptureSession(m_item);

        try {
            m_session.IsBorderRequired(m_borderRequired);
        } catch (...) {}

        try {
            m_session.IsCursorCaptureEnabled(m_captureCursor);
        } catch (...) {}

        m_frameEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);

        m_frameArrivedToken = m_framePool.FrameArrived([this](auto&&, auto&&) {
            if (m_frameEvent) {
                SetEvent(m_frameEvent);
            }
        });

        m_session.StartCapture();
        m_isCapturing = true;

        std::cout << "[+] [WgcCapture] Session started (" << m_width << "x" << m_height << ") Border="
                  << (m_borderRequired ? "ON" : "OFF") << " Cursor=" << (m_captureCursor ? "ON" : "OFF") << std::endl;
        return true;
    }

    bool CreateCurrentTexture(int width, int height) {
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width = width;
        desc.Height = height;
        desc.MipLevels = 1;
        desc.ArraySize = 1;
        desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        desc.SampleDesc.Count = 1;
        desc.Usage = D3D11_USAGE_DEFAULT;
        desc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;

        HRESULT hr = m_device->CreateTexture2D(&desc, nullptr, &m_currentTexture);
        if (FAILED(hr)) return false;

        D3D11_SHADER_RESOURCE_VIEW_DESC srvDesc{};
        srvDesc.Format = desc.Format;
        srvDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
        srvDesc.Texture2D.MipLevels = 1;
        hr = m_device->CreateShaderResourceView(m_currentTexture.Get(), &srvDesc, &m_srv);
        return SUCCEEDED(hr);
    }

    HWND m_targetHwnd = nullptr;
    int m_width = 0;
    int m_height = 0;
    int m_poolWidth = 0;
    int m_poolHeight = 0;
    bool m_isCapturing = false;
    bool m_captureCursor = true;
    bool m_borderRequired = false;
    int m_preferredVendor = 0; // 0 = Auto (prefer dGPU), 1 = AMD, 2 = NVIDIA, 3 = Intel // Disable yellow border by default!

    Microsoft::WRL::ComPtr<ID3D11Device> m_device;
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> m_context;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> m_currentTexture;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> m_srv;

    winrt::Windows::Graphics::Capture::GraphicsCaptureItem m_item{ nullptr };
    winrt::Windows::Graphics::DirectX::Direct3D11::IDirect3DDevice m_winrtDevice{ nullptr };
    winrt::Windows::Graphics::Capture::Direct3D11CaptureFramePool m_framePool{ nullptr };
    winrt::Windows::Graphics::Capture::GraphicsCaptureSession m_session{ nullptr };
    winrt::event_token m_frameArrivedToken{};

    HANDLE m_frameEvent = nullptr;
};

// ---------------------------------------------------------------------------
// WgcCapture Public Interface (Bridge to PIMPL)
// ---------------------------------------------------------------------------

WgcCapture::WgcCapture() : m_impl(std::make_unique<WgcCaptureImpl>()) {}
WgcCapture::~WgcCapture() = default;

bool WgcCapture::IsSupported() {
    try {
        winrt::init_apartment(winrt::apartment_type::multi_threaded);
        return winrt::Windows::Graphics::Capture::GraphicsCaptureSession::IsSupported();
    } catch (...) {
        return false;
    }
}

std::vector<WindowInfo> WgcCapture::EnumerateWindows() {
    std::vector<WindowInfo> result;

    HDESK hOldDesk = GetThreadDesktop(GetCurrentThreadId());
    HDESK hDesk = OpenInputDesktop(0, FALSE, DESKTOP_READOBJECTS | DESKTOP_ENUMERATE);
    if (hDesk) {
        if (!SetThreadDesktop(hDesk)) {
            CloseDesktop(hDesk);
            hDesk = nullptr;
        }
    }

    EnumWindows([](HWND hwnd, LPARAM lParam) -> BOOL {
        auto* list = reinterpret_cast<std::vector<WindowInfo>*>(lParam);

        if (!IsWindow(hwnd) || !IsWindowVisible(hwnd)) {
            return TRUE;
        }

        // Check cloaked state (DWM)
        int cloaked = 0;
        if (SUCCEEDED(DwmGetWindowAttribute(hwnd, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && cloaked != 0) {
            return TRUE;
        }

        LONG exStyle = GetWindowLongW(hwnd, GWL_EXSTYLE);
        if (exStyle & WS_EX_TOOLWINDOW) {
            return TRUE;
        }

        int len = GetWindowTextLengthW(hwnd);
        if (len == 0) {
            return TRUE;
        }

        std::vector<wchar_t> titleBuf(len + 1);
        GetWindowTextW(hwnd, titleBuf.data(), len + 1);
        std::wstring title = titleBuf.data();

        wchar_t classBuf[256] = {};
        GetClassNameW(hwnd, classBuf, 256);
        std::wstring className = classBuf;

        // Skip system shell helpers
        if (className == L"Progman" || className == L"Shell_TrayWnd") {
            return TRUE;
        }

        RECT rc{};
        GetWindowRect(hwnd, &rc);
        if ((rc.right - rc.left) <= 32 || (rc.bottom - rc.top) <= 32) {
            return TRUE;
        }

        WindowInfo info{};
        info.hwnd = hwnd;
        info.title = title;
        info.className = className;
        info.rect = rc;
        info.isVisible = true;
        info.isMinimized = IsIconic(hwnd) != FALSE;

        list->push_back(info);
        return TRUE;
    }, reinterpret_cast<LPARAM>(&result));

    if (hDesk) {
        if (hOldDesk) SetThreadDesktop(hOldDesk);
        CloseDesktop(hDesk);
    }

    return result;
}

bool WgcCapture::InitForWindow(HWND hwnd, ID3D11Device* device, ID3D11DeviceContext* context) {
    return m_impl->InitForWindow(hwnd, device, context);
}

bool WgcCapture::InitForMonitor(HMONITOR monitor, ID3D11Device* device, ID3D11DeviceContext* context) {
    return m_impl->InitForMonitor(monitor, device, context);
}

CaptureStatus WgcCapture::AcquireFrame(uint32_t timeoutMs) {
    return m_impl->AcquireFrame(timeoutMs);
}

void WgcCapture::ReleaseFrame() {
    m_impl->ReleaseFrame();
}

ID3D11Texture2D* WgcCapture::GetTexture() const {
    return m_impl->GetTexture();
}

ID3D11ShaderResourceView* WgcCapture::GetShaderResourceView() const {
    return m_impl->GetSRV();
}

ID3D11Device* WgcCapture::GetDevice() const {
    return m_impl->GetDevice();
}

ID3D11DeviceContext* WgcCapture::GetContext() const {
    return m_impl->GetContext();
}

int WgcCapture::GetWidth() const {
    return m_impl->GetWidth();
}

int WgcCapture::GetHeight() const {
    return m_impl->GetHeight();
}

HWND WgcCapture::GetTargetHwnd() const {
    return m_impl->GetTargetHwnd();
}

bool WgcCapture::IsCapturing() const {
    return m_impl->IsCapturing();
}

void WgcCapture::SetCaptureCursor(bool capture) {
    m_impl->SetCaptureCursor(capture);
}

void WgcCapture::SetBorderRequired(bool required) {
    m_impl->SetBorderRequired(required);
}

void WgcCapture::SetPreferredAdapterVendor(int vendorMode) {
    m_impl->SetPreferredAdapterVendor(vendorMode);
}

bool WgcCapture::SaveFrameToPng(const char* filepath) {
    return m_impl->SaveFrameToPng(filepath);
}

void WgcCapture::Destroy() {
    m_impl->Destroy();
}

} // namespace gsr
