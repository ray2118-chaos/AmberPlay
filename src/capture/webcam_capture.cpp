#include "capture/webcam_capture.h"
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <wrl/client.h>
#include <algorithm>
#include <cstring>
#include <iostream>

namespace gsr {

namespace {

inline uint8_t ClampByte(int v) {
    return (uint8_t)(v < 0 ? 0 : (v > 255 ? 255 : v));
}

void Yuy2ToRgba(const uint8_t* src, int srcStride, uint8_t* dst, int w, int h) {
    for (int y = 0; y < h; ++y) {
        const uint8_t* sRow = src + y * srcStride;
        uint8_t* dRow = dst + y * w * 4;
        for (int x = 0; x < w; x += 2) {
            int y0 = sRow[0];
            int u  = sRow[1] - 128;
            int y1 = sRow[2];
            int v  = sRow[3] - 128;
            sRow += 4;

            int c0 = y0 - 16;
            int c1 = y1 - 16;
            int d = u;
            int e = v;

            dRow[0] = ClampByte((298 * c0 + 409 * e + 128) >> 8);
            dRow[1] = ClampByte((298 * c0 - 100 * d - 208 * e + 128) >> 8);
            dRow[2] = ClampByte((298 * c0 + 516 * d + 128) >> 8);
            dRow[3] = 255;

            if (x + 1 < w) {
                dRow[4] = ClampByte((298 * c1 + 409 * e + 128) >> 8);
                dRow[5] = ClampByte((298 * c1 - 100 * d - 208 * e + 128) >> 8);
                dRow[6] = ClampByte((298 * c1 + 516 * d + 128) >> 8);
                dRow[7] = 255;
            }
            dRow += 8;
        }
    }
}

void Nv12ToRgba(const uint8_t* src, int srcStride, uint8_t* dst, int w, int h) {
    const uint8_t* yPlane = src;
    const uint8_t* uvPlane = src + srcStride * h;
    for (int y = 0; y < h; ++y) {
        const uint8_t* yRow = yPlane + y * srcStride;
        const uint8_t* uvRow = uvPlane + (y / 2) * srcStride;
        uint8_t* dRow = dst + y * w * 4;
        for (int x = 0; x < w; ++x) {
            int c = yRow[x] - 16;
            int d = uvRow[(x & ~1) + 0] - 128;
            int e = uvRow[(x & ~1) + 1] - 128;
            dRow[x * 4 + 0] = ClampByte((298 * c + 409 * e + 128) >> 8);
            dRow[x * 4 + 1] = ClampByte((298 * c - 100 * d - 208 * e + 128) >> 8);
            dRow[x * 4 + 2] = ClampByte((298 * c + 516 * d + 128) >> 8);
            dRow[x * 4 + 3] = 255;
        }
    }
}

} // namespace

WebcamCapture::WebcamCapture() = default;

WebcamCapture::~WebcamCapture() {
    Stop();
}

std::vector<WebcamDeviceInfo> WebcamCapture::EnumerateCameras() {
    std::vector<WebcamDeviceInfo> result;
    HRESULT hrCo = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    HRESULT hrMf = MFStartup(MF_VERSION, MFSTARTUP_LITE);
    if (FAILED(hrMf)) {
        if (SUCCEEDED(hrCo)) CoUninitialize();
        return result;
    }

    Microsoft::WRL::ComPtr<IMFAttributes> attr;
    if (SUCCEEDED(MFCreateAttributes(&attr, 1))) {
        if (SUCCEEDED(attr->SetGUID(MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE, MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_GUID))) {
            IMFActivate** devices = nullptr;
            UINT32 count = 0;
            if (SUCCEEDED(MFEnumDeviceSources(attr.Get(), &devices, &count))) {
                for (UINT32 i = 0; i < count; ++i) {
                    WebcamDeviceInfo info{};
                    LPWSTR str = nullptr;
                    UINT32 len = 0;
                    if (SUCCEEDED(devices[i]->GetAllocatedString(MF_DEVSOURCE_ATTRIBUTE_FRIENDLY_NAME, &str, &len)) && str) {
                        info.friendlyName = str;
                        CoTaskMemFree(str);
                    }
                    str = nullptr;
                    if (SUCCEEDED(devices[i]->GetAllocatedString(MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_SYMBOLIC_LINK, &str, &len)) && str) {
                        info.symbolicLink = str;
                        CoTaskMemFree(str);
                    }
                    result.push_back(std::move(info));
                    devices[i]->Release();
                }
                CoTaskMemFree(devices);
            }
        }
    }

    MFShutdown();
    if (SUCCEEDED(hrCo)) CoUninitialize();
    return result;
}

bool WebcamCapture::Start(int deviceIndex, int targetWidth, int targetHeight) {
    Stop();
    SetLastError("");

    auto cams = EnumerateCameras();
    if (cams.empty()) {
        SetLastError("No webcam detected");
        return false;
    }
    int idx = std::clamp(deviceIndex, 0, (int)cams.size() - 1);
    std::wstring link = cams[idx].symbolicLink;

    m_running.store(true);
    m_thread = std::thread(&WebcamCapture::CaptureLoop, this, std::move(link), targetWidth, targetHeight);
    return true;
}

void WebcamCapture::Stop() {
    m_running.store(false);
    if (m_thread.joinable()) {
        m_thread.join();
    }
    m_width.store(0);
    m_height.store(0);
}

bool WebcamCapture::CopyLatestFrame(std::vector<uint8_t>& outRgba, int& outW, int& outH, uint64_t& inOutSeq) {
    std::lock_guard<std::mutex> lock(m_frameMutex);
    if (m_latestRgba.empty() || m_frameSeq == inOutSeq) return false;
    outRgba = m_latestRgba;
    outW = m_width.load();
    outH = m_height.load();
    inOutSeq = m_frameSeq;
    return true;
}

void WebcamCapture::CaptureLoop(std::wstring symbolicLink, int targetW, int targetH) {
    (void)targetW;
    (void)targetH;
    HRESULT hrCo = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    HRESULT hrMf = MFStartup(MF_VERSION, MFSTARTUP_LITE);
    if (FAILED(hrMf)) {
        SetLastError("Media Foundation startup failed");
        m_running.store(false);
        if (SUCCEEDED(hrCo)) CoUninitialize();
        return;
    }

    Microsoft::WRL::ComPtr<IMFAttributes> srcAttr;
    Microsoft::WRL::ComPtr<IMFMediaSource> source;
    if (SUCCEEDED(MFCreateAttributes(&srcAttr, 2))) {
        srcAttr->SetGUID(MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE, MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_GUID);
        if (!symbolicLink.empty()) {
            srcAttr->SetString(MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_SYMBOLIC_LINK, symbolicLink.c_str());
        }
        MFCreateDeviceSource(srcAttr.Get(), &source);
    }

    if (!source) {
        SetLastError("Could not open webcam device");
        m_running.store(false);
        MFShutdown();
        if (SUCCEEDED(hrCo)) CoUninitialize();
        return;
    }

    Microsoft::WRL::ComPtr<IMFAttributes> readerAttr;
    MFCreateAttributes(&readerAttr, 1);
    if (readerAttr) {
        readerAttr->SetUINT32(MF_SOURCE_READER_ENABLE_VIDEO_PROCESSING, TRUE);
    }

    Microsoft::WRL::ComPtr<IMFSourceReader> reader;
    if (FAILED(MFCreateSourceReaderFromMediaSource(source.Get(), readerAttr.Get(), &reader)) || !reader) {
        SetLastError("Could not create webcam source reader");
        source->Shutdown();
        m_running.store(false);
        MFShutdown();
        if (SUCCEEDED(hrCo)) CoUninitialize();
        return;
    }

    // Prefer RGB32 output for direct RGBA conversion; fallback to YUY2/NV12 if needed.
    GUID chosenSubType = MFVideoFormat_RGB32;
    auto trySetSubtype = [&](const GUID& sub) -> bool {
        Microsoft::WRL::ComPtr<IMFMediaType> type;
        if (FAILED(MFCreateMediaType(&type))) return false;
        type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
        type->SetGUID(MF_MT_SUBTYPE, sub);
        if (SUCCEEDED(reader->SetCurrentMediaType(MF_SOURCE_READER_FIRST_VIDEO_STREAM, nullptr, type.Get()))) {
            chosenSubType = sub;
            return true;
        }
        return false;
    };

    if (!trySetSubtype(MFVideoFormat_RGB32) &&
        !trySetSubtype(MFVideoFormat_NV12) &&
        !trySetSubtype(MFVideoFormat_YUY2)) {
        SetLastError("No supported webcam pixel format found");
        source->Shutdown();
        m_running.store(false);
        MFShutdown();
        if (SUCCEEDED(hrCo)) CoUninitialize();
        return;
    }

    UINT32 frameW = 0, frameH = 0;
    Microsoft::WRL::ComPtr<IMFMediaType> curType;
    if (SUCCEEDED(reader->GetCurrentMediaType(MF_SOURCE_READER_FIRST_VIDEO_STREAM, &curType))) {
        MFGetAttributeSize(curType.Get(), MF_MT_FRAME_SIZE, &frameW, &frameH);
        curType->GetGUID(MF_MT_SUBTYPE, &chosenSubType);
    }
    if (frameW == 0 || frameH == 0) {
        SetLastError("Invalid webcam frame size");
        source->Shutdown();
        m_running.store(false);
        MFShutdown();
        if (SUCCEEDED(hrCo)) CoUninitialize();
        return;
    }

    m_width.store((int)frameW);
    m_height.store((int)frameH);
    std::vector<uint8_t> scratch((size_t)frameW * frameH * 4, 255);

    while (m_running.load()) {
        DWORD streamIdx = 0, flags = 0;
        LONGLONG ts = 0;
        Microsoft::WRL::ComPtr<IMFSample> sample;
        HRESULT hr = reader->ReadSample(MF_SOURCE_READER_FIRST_VIDEO_STREAM, 0, &streamIdx, &flags, &ts, &sample);
        if (FAILED(hr) || (flags & MF_SOURCE_READERF_ENDOFSTREAM)) {
            std::this_thread::sleep_for(std::chrono::milliseconds(16));
            continue;
        }
        if (!sample) {
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
            continue;
        }

        Microsoft::WRL::ComPtr<IMFMediaBuffer> buffer;
        if (SUCCEEDED(sample->ConvertToContiguousBuffer(&buffer)) && buffer) {
            BYTE* pData = nullptr;
            DWORD maxLen = 0, curLen = 0;
            if (SUCCEEDED(buffer->Lock(&pData, &maxLen, &curLen)) && pData) {
                int w = (int)frameW;
                int h = (int)frameH;
                if (chosenSubType == MFVideoFormat_RGB32 && curLen >= (DWORD)(w * h * 4)) {
                    for (int y = 0; y < h; ++y) {
                        const uint8_t* srcRow = pData + (size_t)y * w * 4;
                        uint8_t* dstRow = scratch.data() + (size_t)y * w * 4;
                        for (int x = 0; x < w; ++x) {
                            dstRow[x * 4 + 0] = srcRow[x * 4 + 2]; // R
                            dstRow[x * 4 + 1] = srcRow[x * 4 + 1]; // G
                            dstRow[x * 4 + 2] = srcRow[x * 4 + 0]; // B
                            dstRow[x * 4 + 3] = 255;
                        }
                    }
                } else if (chosenSubType == MFVideoFormat_YUY2 && curLen >= (DWORD)(w * h * 2)) {
                    Yuy2ToRgba(pData, w * 2, scratch.data(), w, h);
                } else if (chosenSubType == MFVideoFormat_NV12 && curLen >= (DWORD)(w * h * 3 / 2)) {
                    Nv12ToRgba(pData, w, scratch.data(), w, h);
                }
                buffer->Unlock();

                std::lock_guard<std::mutex> lock(m_frameMutex);
                m_latestRgba = scratch;
                m_frameSeq++;
            }
        }
    }

    source->Shutdown();
    MFShutdown();
    if (SUCCEEDED(hrCo)) CoUninitialize();
}

} // namespace gsr
