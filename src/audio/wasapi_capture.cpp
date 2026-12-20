#include "audio/wasapi_capture.h"
#include <audiopolicy.h>
#include <audioclientactivationparams.h>
#include <functiondiscoverykeys_devpkey.h>
#include <avrt.h>
#include <iostream>
#include <algorithm>
#include <cmath>
#include <cwctype>
#include <map>

namespace gsr {

namespace {

inline float SoftLimit(float x) {
    if (x > 0.85f) return 0.85f + 0.15f * std::tanh((x - 0.85f) / 0.15f);
    if (x < -0.85f) return -0.85f + 0.15f * std::tanh((x + 0.85f) / 0.15f);
    return x;
}

std::wstring ToLowerWide(std::wstring s) {
    std::transform(s.begin(), s.end(), s.begin(), [](wchar_t c) { return (wchar_t)towlower(c); });
    return s;
}

std::wstring StripExeExtension(const std::wstring& exeName) {
    std::wstring lower = ToLowerWide(exeName);
    if (lower.size() > 4 && lower.compare(lower.size() - 4, 4, L".exe") == 0) {
        return exeName.substr(0, exeName.size() - 4);
    }
    return exeName;
}

std::wstring GetProcessExeName(DWORD pid) {
    if (pid == 0) return L"";
    HANDLE hProc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!hProc) return L"";

    wchar_t pathBuf[MAX_PATH] = {};
    DWORD size = MAX_PATH;
    std::wstring exeName;
    if (QueryFullProcessImageNameW(hProc, 0, pathBuf, &size)) {
        std::wstring full(pathBuf, size);
        size_t pos = full.find_last_of(L"\\/");
        exeName = (pos != std::wstring::npos) ? full.substr(pos + 1) : full;
    }
    CloseHandle(hProc);
    return exeName;
}

// Lightweight agile COM completion handler for ActivateAudioInterfaceAsync
class ProcessLoopbackActivationHandler final : public IActivateAudioInterfaceCompletionHandler, public IAgileObject {
public:
    ProcessLoopbackActivationHandler()
        : m_refCount(1), m_doneEvent(CreateEventW(nullptr, TRUE, FALSE, nullptr)) {}

    ~ProcessLoopbackActivationHandler() {
        if (m_doneEvent) CloseHandle(m_doneEvent);
    }

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppvObject) override {
        if (!ppvObject) return E_POINTER;
        if (riid == __uuidof(IUnknown) || riid == __uuidof(IActivateAudioInterfaceCompletionHandler)) {
            *ppvObject = static_cast<IActivateAudioInterfaceCompletionHandler*>(this);
            AddRef();
            return S_OK;
        }
        if (riid == __uuidof(IAgileObject)) {
            *ppvObject = static_cast<IAgileObject*>(this);
            AddRef();
            return S_OK;
        }
        *ppvObject = nullptr;
        return E_NOINTERFACE;
    }

    ULONG STDMETHODCALLTYPE AddRef() override {
        return (ULONG)++m_refCount;
    }

    ULONG STDMETHODCALLTYPE Release() override {
        ULONG res = (ULONG)--m_refCount;
        if (res == 0) delete this;
        return res;
    }

    HRESULT STDMETHODCALLTYPE ActivateCompleted(IActivateAudioInterfaceAsyncOperation* operation) override {
        HRESULT hrActivate = E_FAIL;
        Microsoft::WRL::ComPtr<IUnknown> punkClient;
        if (operation) {
            HRESULT hr = operation->GetActivateResult(&hrActivate, &punkClient);
            if (SUCCEEDED(hr) && SUCCEEDED(hrActivate) && punkClient) {
                punkClient.As(&m_audioClient);
            }
        }
        m_activateHr = hrActivate;
        if (m_doneEvent) SetEvent(m_doneEvent);
        return S_OK;
    }

    HANDLE GetEvent() const { return m_doneEvent; }
    HRESULT GetResult() const { return m_activateHr; }
    Microsoft::WRL::ComPtr<IAudioClient> GetClient() const { return m_audioClient; }

private:
    std::atomic<ULONG> m_refCount;
    HANDLE m_doneEvent = nullptr;
    HRESULT m_activateHr = E_FAIL;
    Microsoft::WRL::ComPtr<IAudioClient> m_audioClient;
};

} // namespace

WasapiCapture::WasapiCapture() {
    for (int i = 0; i < MAX_AUDIO_TRACKS; ++i) {
        m_trackVolumes[i].store(1.0f);
        m_trackMuted[i].store(false);
    }
}

WasapiCapture::~WasapiCapture() {
    Destroy();
}

void WasapiCapture::SetTrackVolume(int trackIdx, float vol) {
    if (trackIdx >= 0 && trackIdx < MAX_AUDIO_TRACKS) {
        m_trackVolumes[trackIdx].store(std::clamp(vol, 0.0f, 2.0f));
    }
}

void WasapiCapture::SetTrackMuted(int trackIdx, bool muted) {
    if (trackIdx >= 0 && trackIdx < MAX_AUDIO_TRACKS) {
        m_trackMuted[trackIdx].store(muted);
    }
}

void WasapiCapture::SetDesktopVolume(float vol) {
    float clamped = std::clamp(vol, 0.0f, 2.0f);
    for (size_t i = 0; i < m_tracks.size() && i < (size_t)MAX_AUDIO_TRACKS; ++i) {
        if (m_tracks[i].kind == AudioSourceKind::Desktop) {
            m_trackVolumes[i].store(clamped);
        }
    }
}

void WasapiCapture::SetMicVolume(float vol) {
    float clamped = std::clamp(vol, 0.0f, 2.0f);
    for (size_t i = 0; i < m_tracks.size() && i < (size_t)MAX_AUDIO_TRACKS; ++i) {
        if (m_tracks[i].kind == AudioSourceKind::Microphone) {
            m_trackVolumes[i].store(clamped);
        }
    }
}

std::vector<AudioDeviceInfo> WasapiCapture::EnumerateRenderDevices() {
    std::vector<AudioDeviceInfo> devices;
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);

    Microsoft::WRL::ComPtr<IMMDeviceEnumerator> enumerator;
    HRESULT hr = CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&enumerator));
    if (FAILED(hr)) return devices;

    Microsoft::WRL::ComPtr<IMMDevice> defaultDevice;
    enumerator->GetDefaultAudioEndpoint(eRender, eConsole, &defaultDevice);
    LPWSTR defaultId = nullptr;
    if (defaultDevice) defaultDevice->GetId(&defaultId);

    Microsoft::WRL::ComPtr<IMMDeviceCollection> collection;
    hr = enumerator->EnumAudioEndpoints(eRender, DEVICE_STATE_ACTIVE, &collection);
    if (FAILED(hr)) {
        if (defaultId) CoTaskMemFree(defaultId);
        return devices;
    }

    UINT count = 0;
    collection->GetCount(&count);
    for (UINT i = 0; i < count; ++i) {
        Microsoft::WRL::ComPtr<IMMDevice> dev;
        if (FAILED(collection->Item(i, &dev))) continue;

        LPWSTR id = nullptr;
        dev->GetId(&id);

        AudioDeviceInfo info{};
        if (id) {
            info.id = id;
            if (defaultId && wcscmp(id, defaultId) == 0) info.isDefault = true;
            CoTaskMemFree(id);
        }

        Microsoft::WRL::ComPtr<IPropertyStore> props;
        if (SUCCEEDED(dev->OpenPropertyStore(STGM_READ, &props))) {
            PROPVARIANT var;
            PropVariantInit(&var);
            if (SUCCEEDED(props->GetValue(PKEY_Device_FriendlyName, &var)) && var.pwszVal) {
                info.name = var.pwszVal;
            }
            PropVariantClear(&var);
        }

        devices.push_back(std::move(info));
    }

    if (defaultId) CoTaskMemFree(defaultId);
    return devices;
}

std::vector<AudioDeviceInfo> WasapiCapture::EnumerateCaptureDevices() {
    std::vector<AudioDeviceInfo> devices;
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);

    Microsoft::WRL::ComPtr<IMMDeviceEnumerator> enumerator;
    HRESULT hr = CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&enumerator));
    if (FAILED(hr)) return devices;

    Microsoft::WRL::ComPtr<IMMDevice> defaultDevice;
    enumerator->GetDefaultAudioEndpoint(eCapture, eConsole, &defaultDevice);
    LPWSTR defaultId = nullptr;
    if (defaultDevice) defaultDevice->GetId(&defaultId);

    Microsoft::WRL::ComPtr<IMMDeviceCollection> collection;
    hr = enumerator->EnumAudioEndpoints(eCapture, DEVICE_STATE_ACTIVE, &collection);
    if (FAILED(hr)) {
        if (defaultId) CoTaskMemFree(defaultId);
        return devices;
    }

    UINT count = 0;
    collection->GetCount(&count);
    for (UINT i = 0; i < count; ++i) {
        Microsoft::WRL::ComPtr<IMMDevice> dev;
        if (FAILED(collection->Item(i, &dev))) continue;

        LPWSTR id = nullptr;
        dev->GetId(&id);

        AudioDeviceInfo info{};
        if (id) {
            info.id = id;
            if (defaultId && wcscmp(id, defaultId) == 0) info.isDefault = true;
            CoTaskMemFree(id);
        }

        Microsoft::WRL::ComPtr<IPropertyStore> props;
        if (SUCCEEDED(dev->OpenPropertyStore(STGM_READ, &props))) {
            PROPVARIANT var;
            PropVariantInit(&var);
            if (SUCCEEDED(props->GetValue(PKEY_Device_FriendlyName, &var)) && var.pwszVal) {
                info.name = var.pwszVal;
            }
            PropVariantClear(&var);
        }

        devices.push_back(std::move(info));
    }

    if (defaultId) CoTaskMemFree(defaultId);
    return devices;
}

std::vector<AudioAppInfo> WasapiCapture::EnumerateAudioApps() {
    std::vector<AudioAppInfo> apps;
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);

    DWORD selfPid = GetCurrentProcessId();
    std::map<std::wstring, AudioAppInfo> byExeLower;

    Microsoft::WRL::ComPtr<IMMDeviceEnumerator> enumerator;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&enumerator)))) {
        return apps;
    }

    Microsoft::WRL::ComPtr<IMMDeviceCollection> collection;
    if (FAILED(enumerator->EnumAudioEndpoints(eRender, DEVICE_STATE_ACTIVE, &collection))) {
        return apps;
    }

    UINT devCount = 0;
    collection->GetCount(&devCount);

    for (UINT d = 0; d < devCount; ++d) {
        Microsoft::WRL::ComPtr<IMMDevice> dev;
        if (FAILED(collection->Item(d, &dev)) || !dev) continue;

        Microsoft::WRL::ComPtr<IAudioSessionManager2> mgr;
        if (FAILED(dev->Activate(__uuidof(IAudioSessionManager2), CLSCTX_ALL, nullptr, (void**)&mgr)) || !mgr) {
            continue;
        }

        Microsoft::WRL::ComPtr<IAudioSessionEnumerator> sessionEnum;
        if (FAILED(mgr->GetSessionEnumerator(&sessionEnum)) || !sessionEnum) {
            continue;
        }

        int sessionCount = 0;
        sessionEnum->GetCount(&sessionCount);

        for (int s = 0; s < sessionCount; ++s) {
            Microsoft::WRL::ComPtr<IAudioSessionControl> ctrl;
            if (FAILED(sessionEnum->GetSession(s, &ctrl)) || !ctrl) continue;

            AudioSessionState state = AudioSessionStateInactive;
            if (SUCCEEDED(ctrl->GetState(&state)) && state == AudioSessionStateExpired) {
                continue;
            }

            Microsoft::WRL::ComPtr<IAudioSessionControl2> ctrl2;
            if (FAILED(ctrl.As(&ctrl2)) || !ctrl2) continue;

            // Skip system sounds pseudo-session (PID 0)
            if (ctrl2->IsSystemSoundsSession() == S_OK) continue;

            DWORD pid = 0;
            if (FAILED(ctrl2->GetProcessId(&pid)) || pid == 0 || pid == selfPid) continue;

            std::wstring exeName = GetProcessExeName(pid);
            if (exeName.empty()) continue;

            std::wstring key = ToLowerWide(exeName);
            bool active = (state == AudioSessionStateActive);

            auto it = byExeLower.find(key);
            if (it == byExeLower.end()) {
                AudioAppInfo info{};
                info.pid = pid;
                info.exeName = exeName;
                info.displayName = StripExeExtension(exeName);
                info.isActive = active;
                byExeLower[key] = std::move(info);
            } else if (active && !it->second.isActive) {
                it->second.pid = pid;
                it->second.isActive = true;
            }
        }
    }

    apps.reserve(byExeLower.size());
    for (auto& kv : byExeLower) {
        apps.push_back(std::move(kv.second));
    }

    std::sort(apps.begin(), apps.end(), [](const AudioAppInfo& a, const AudioAppInfo& b) {
        if (a.isActive != b.isActive) return a.isActive > b.isActive;
        return ToLowerWide(a.displayName) < ToLowerWide(b.displayName);
    });

    return apps;
}

bool WasapiCapture::CreateResampler(WAVEFORMATEX* format, SwrContext*& resampler) {
    if (!format) return false;

    AVSampleFormat inSampleFmt = AV_SAMPLE_FMT_FLT;
    if (format->wFormatTag == WAVE_FORMAT_EXTENSIBLE) {
        WAVEFORMATEXTENSIBLE* wfex = reinterpret_cast<WAVEFORMATEXTENSIBLE*>(format);
        if (IsEqualGUID(wfex->SubFormat, KSDATAFORMAT_SUBTYPE_IEEE_FLOAT)) {
            inSampleFmt = AV_SAMPLE_FMT_FLT;
        } else if (IsEqualGUID(wfex->SubFormat, KSDATAFORMAT_SUBTYPE_PCM)) {
            if (format->wBitsPerSample == 16) inSampleFmt = AV_SAMPLE_FMT_S16;
            else if (format->wBitsPerSample == 32) inSampleFmt = AV_SAMPLE_FMT_S32;
        }
    } else if (format->wFormatTag == WAVE_FORMAT_IEEE_FLOAT) {
        inSampleFmt = AV_SAMPLE_FMT_FLT;
    } else if (format->wFormatTag == WAVE_FORMAT_PCM) {
        if (format->wBitsPerSample == 16) inSampleFmt = AV_SAMPLE_FMT_S16;
        else if (format->wBitsPerSample == 32) inSampleFmt = AV_SAMPLE_FMT_S32;
    } else if (format->wBitsPerSample == 16) {
        inSampleFmt = AV_SAMPLE_FMT_S16;
    }

    AVChannelLayout inLayout;
    av_channel_layout_default(&inLayout, format->nChannels);
    AVChannelLayout outLayout = AV_CHANNEL_LAYOUT_STEREO;

    swr_alloc_set_opts2(&resampler,
                        &outLayout, AV_SAMPLE_FMT_FLTP, 48000,
                        &inLayout, inSampleFmt, format->nSamplesPerSec,
                        0, nullptr);

    if (!resampler || swr_init(resampler) < 0) {
        std::cerr << "[WasapiCapture] swr_init failed for audio endpoint." << std::endl;
        return false;
    }
    return true;
}

bool WasapiCapture::InitDeviceEndpoint(EDataFlow flow, bool isLoopback,
                                       const std::wstring& deviceId,
                                       std::wstring& outName,
                                       Microsoft::WRL::ComPtr<IAudioClient>& client,
                                       Microsoft::WRL::ComPtr<IAudioCaptureClient>& captureClient,
                                       WAVEFORMATEX*& mixFormat,
                                       SwrContext*& resampler) {
    Microsoft::WRL::ComPtr<IMMDeviceEnumerator> enumerator;
    HRESULT hr = CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&enumerator));
    if (FAILED(hr)) return false;

    Microsoft::WRL::ComPtr<IMMDevice> device;
    if (!deviceId.empty()) {
        hr = enumerator->GetDevice(deviceId.c_str(), &device);
        if (FAILED(hr) || !device) {
            std::wcerr << L"[WasapiCapture] Requested device not found, falling back to default." << std::endl;
            hr = enumerator->GetDefaultAudioEndpoint(flow, eConsole, &device);
        }
    } else {
        hr = enumerator->GetDefaultAudioEndpoint(flow, eConsole, &device);
    }
    if (FAILED(hr) || !device) return false;

    Microsoft::WRL::ComPtr<IPropertyStore> props;
    if (SUCCEEDED(device->OpenPropertyStore(STGM_READ, &props))) {
        PROPVARIANT var;
        PropVariantInit(&var);
        if (SUCCEEDED(props->GetValue(PKEY_Device_FriendlyName, &var)) && var.pwszVal) {
            outName = var.pwszVal;
        }
        PropVariantClear(&var);
    }

    hr = device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, (void**)&client);
    if (FAILED(hr)) return false;

    hr = client->GetMixFormat(&mixFormat);
    if (FAILED(hr)) return false;

    DWORD flags = isLoopback ? AUDCLNT_STREAMFLAGS_LOOPBACK : 0;
    REFERENCE_TIME bufferDuration = 1000000; // 100 ms

    hr = client->Initialize(AUDCLNT_SHAREMODE_SHARED, flags, bufferDuration, 0, mixFormat, nullptr);
    if (FAILED(hr)) return false;

    hr = client->GetService(IID_PPV_ARGS(&captureClient));
    if (FAILED(hr)) return false;

    if (!CreateResampler(mixFormat, resampler)) return false;

    std::wcout << L"[WasapiCapture] Initialized device: " << outName
               << L" (" << mixFormat->nSamplesPerSec << L"Hz, "
               << mixFormat->nChannels << L"ch, "
               << mixFormat->wBitsPerSample << L"-bit -> 48kHz Stereo FLTP)" << std::endl;
    return true;
}

bool WasapiCapture::InitProcessLoopbackEndpoint(DWORD pid,
                                                const std::wstring& processName,
                                                Microsoft::WRL::ComPtr<IAudioClient>& client,
                                                Microsoft::WRL::ComPtr<IAudioCaptureClient>& captureClient,
                                                WAVEFORMATEX*& mixFormat,
                                                SwrContext*& resampler) {
    if (pid == 0) {
        std::wcerr << L"[WasapiCapture] Process loopback requested with PID 0 (" << processName << L")." << std::endl;
        return false;
    }

    AUDIOCLIENT_ACTIVATION_PARAMS params{};
    params.ActivationType = AUDIOCLIENT_ACTIVATION_TYPE_PROCESS_LOOPBACK;
    params.ProcessLoopbackParams.TargetProcessId = pid;
    params.ProcessLoopbackParams.ProcessLoopbackMode = PROCESS_LOOPBACK_MODE_INCLUDE_TARGET_PROCESS_TREE;

    PROPVARIANT activateParams{};
    activateParams.vt = VT_BLOB;
    activateParams.blob.cbSize = sizeof(params);
    activateParams.blob.pBlobData = reinterpret_cast<BYTE*>(&params);

    ProcessLoopbackActivationHandler* handler = new ProcessLoopbackActivationHandler();
    Microsoft::WRL::ComPtr<IActivateAudioInterfaceAsyncOperation> asyncOp;

    HRESULT hr = ActivateAudioInterfaceAsync(
        VIRTUAL_AUDIO_DEVICE_PROCESS_LOOPBACK,
        __uuidof(IAudioClient),
        &activateParams,
        handler,
        &asyncOp
    );

    if (FAILED(hr)) {
        std::wcerr << L"[WasapiCapture] ActivateAudioInterfaceAsync failed for " << processName
                   << L" (PID " << pid << L"), hr=0x" << std::hex << hr << std::dec << std::endl;
        handler->Release();
        return false;
    }

    DWORD waitRes = WaitForSingleObject(handler->GetEvent(), 3000);
    if (waitRes != WAIT_OBJECT_0 || FAILED(handler->GetResult()) || !handler->GetClient()) {
        std::wcerr << L"[WasapiCapture] Process loopback activation failed/timed out for " << processName
                   << L" (PID " << pid << L"), hr=0x" << std::hex << handler->GetResult() << std::dec << std::endl;
        handler->Release();
        return false;
    }

    client = handler->GetClient();
    handler->Release();

    // Process loopback requires an explicit capture format; try 48kHz 32-bit IEEE float first, then 16-bit PCM.
    auto tryInitFormat = [&](WORD fmtTag, WORD bitsPerSample) -> bool {
        WAVEFORMATEX* wf = (WAVEFORMATEX*)CoTaskMemAlloc(sizeof(WAVEFORMATEX));
        if (!wf) return false;
        ZeroMemory(wf, sizeof(WAVEFORMATEX));
        wf->wFormatTag = fmtTag;
        wf->nChannels = 2;
        wf->nSamplesPerSec = 48000;
        wf->wBitsPerSample = bitsPerSample;
        wf->nBlockAlign = (wf->nChannels * wf->wBitsPerSample) / 8;
        wf->nAvgBytesPerSec = wf->nSamplesPerSec * wf->nBlockAlign;

        DWORD streamFlags = AUDCLNT_STREAMFLAGS_LOOPBACK
                          | AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM
                          | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY;
        REFERENCE_TIME bufferDuration = 1000000; // 100 ms
        HRESULT ihr = client->Initialize(AUDCLNT_SHAREMODE_SHARED, streamFlags, bufferDuration, 0, wf, nullptr);
        if (SUCCEEDED(ihr)) {
            mixFormat = wf;
            return true;
        }
        CoTaskMemFree(wf);
        return false;
    };

    if (!tryInitFormat(WAVE_FORMAT_IEEE_FLOAT, 32) && !tryInitFormat(WAVE_FORMAT_PCM, 16)) {
        std::wcerr << L"[WasapiCapture] IAudioClient::Initialize failed for process loopback " << processName
                   << L" (PID " << pid << L")." << std::endl;
        client.Reset();
        return false;
    }

    hr = client->GetService(IID_PPV_ARGS(&captureClient));
    if (FAILED(hr)) {
        CoTaskMemFree(mixFormat);
        mixFormat = nullptr;
        client.Reset();
        return false;
    }

    if (!CreateResampler(mixFormat, resampler)) {
        CoTaskMemFree(mixFormat);
        mixFormat = nullptr;
        captureClient.Reset();
        client.Reset();
        return false;
    }

    std::wcout << L"[WasapiCapture] Initialized Process Loopback: " << processName
               << L" (PID " << pid << L", " << mixFormat->nSamplesPerSec << L"Hz, "
               << mixFormat->nChannels << L"ch, " << mixFormat->wBitsPerSample
               << L"-bit -> 48kHz Stereo FLTP)" << std::endl;
    return true;
}

bool WasapiCapture::Init(const std::vector<AudioTrackConfig>& tracks) {
    Destroy();
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);

    m_legacyMixMode = false;
    int count = std::min((int)tracks.size(), MAX_AUDIO_TRACKS);
    m_tracks.clear();
    m_tracks.reserve(count);

    bool anyActive = false;
    for (int i = 0; i < count; ++i) {
        const auto& cfg = tracks[i];
        m_trackVolumes[i].store(std::clamp(cfg.volume, 0.0f, 2.0f));
        m_trackMuted[i].store(cfg.muted);

        TrackEndpoint ep{};
        ep.kind = cfg.kind;
        ep.label = cfg.label;
        ep.deviceId = cfg.deviceId;
        ep.processId = cfg.processId;
        ep.processName = cfg.processName;

        bool ok = false;
        if (cfg.kind == AudioSourceKind::Desktop) {
            std::wstring devName;
            ok = InitDeviceEndpoint(eRender, true, cfg.deviceId, devName,
                                    ep.client, ep.capture, ep.mixFormat, ep.resampler);
            if (ep.label.empty()) ep.label = devName.empty() ? L"System Audio" : devName;
        } else if (cfg.kind == AudioSourceKind::Microphone) {
            std::wstring devName;
            ok = InitDeviceEndpoint(eCapture, false, cfg.deviceId, devName,
                                    ep.client, ep.capture, ep.mixFormat, ep.resampler);
            if (ep.label.empty()) ep.label = devName.empty() ? L"Microphone" : devName;
        } else if (cfg.kind == AudioSourceKind::ProcessLoopback) {
            DWORD targetPid = cfg.processId;
            // Re-resolve live PID by exe name if targetPid exited or was 0
            if (!cfg.processName.empty()) {
                bool alive = false;
                if (targetPid != 0) {
                    HANDLE hp = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, targetPid);
                    if (hp) {
                        DWORD code = 0;
                        alive = (GetExitCodeProcess(hp, &code) && code == STILL_ACTIVE);
                        CloseHandle(hp);
                    }
                }
                if (!alive) {
                    std::wstring wantLower = ToLowerWide(cfg.processName);
                    auto apps = EnumerateAudioApps();
                    for (const auto& a : apps) {
                        if (ToLowerWide(a.exeName) == wantLower || ToLowerWide(a.displayName) == wantLower) {
                            targetPid = a.pid;
                            break;
                        }
                    }
                }
            }
            ep.processId = targetPid;
            ok = InitProcessLoopbackEndpoint(targetPid, cfg.processName.empty() ? cfg.label : cfg.processName,
                                             ep.client, ep.capture, ep.mixFormat, ep.resampler);
        }

        ep.active = ok;
        if (ok) {
            anyActive = true;
        } else {
            std::wcerr << L"[!] [WasapiCapture] Track " << (i + 1) << L" (" << ep.label
                       << L") failed to initialize; outputting silence on this track." << std::endl;
        }
        m_tracks.push_back(std::move(ep));
    }

    return anyActive || m_tracks.empty();
}

bool WasapiCapture::Init(bool captureDesktop, bool captureMic) {
    std::vector<AudioTrackConfig> tracks;
    if (captureDesktop) {
        AudioTrackConfig d{};
        d.kind = AudioSourceKind::Desktop;
        d.label = L"System Audio";
        tracks.push_back(std::move(d));
    }
    if (captureMic) {
        AudioTrackConfig m{};
        m.kind = AudioSourceKind::Microphone;
        m.label = L"Microphone";
        tracks.push_back(std::move(m));
    }
    bool ok = Init(tracks);
    m_legacyMixMode = (captureDesktop && captureMic);
    return ok;
}

bool WasapiCapture::Start() {
    if (m_running) return true;
    m_running = true;
    m_thread = std::thread(&WasapiCapture::CaptureThreadFunc, this);
    return true;
}

void WasapiCapture::Stop() {
    if (!m_running) return;
    m_running = false;
    if (m_thread.joinable()) {
        m_thread.join();
    }
}

void WasapiCapture::CaptureThreadFunc() {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);

    DWORD taskIndex = 0;
    HANDLE hTask = AvSetMmThreadCharacteristicsW(L"Pro Audio", &taskIndex);

    for (auto& ep : m_tracks) {
        if (ep.active && ep.client) {
            ep.client->Start();
        }
        ep.queueL.clear();
        ep.queueR.clear();
    }

    const int maxDstSamples = 4800; // 100 ms max per swr_convert call
    std::vector<float> tmpL(maxDstSamples);
    std::vector<float> tmpR(maxDstSamples);
    uint8_t* tmpPlanes[2] = { reinterpret_cast<uint8_t*>(tmpL.data()), reinterpret_cast<uint8_t*>(tmpR.data()) };

    LARGE_INTEGER freq{}, startQpc{};
    QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&startQpc);

    int64_t totalSamplesDelivered = 0;
    const size_t blockSize = 480; // 10 ms at 48 kHz

    while (m_running.load()) {
        bool globalMicMuted = m_globalMicMuted.load();

        // 1. ALWAYS drain ALL active track endpoints (including muted tracks) so WASAPI buffers never overflow.
        for (size_t t = 0; t < m_tracks.size(); ++t) {
            auto& ep = m_tracks[t];
            if (!ep.active || !ep.capture || !ep.mixFormat) continue;

            bool isMuted = m_trackMuted[t].load() || (ep.kind == AudioSourceKind::Microphone && globalMicMuted);
            float gain = m_trackVolumes[t].load();

            UINT32 packetSize = 0;
            while (SUCCEEDED(ep.capture->GetNextPacketSize(&packetSize)) && packetSize > 0) {
                BYTE* pData = nullptr;
                UINT32 numFrames = 0;
                DWORD flags = 0;
                HRESULT hr = ep.capture->GetBuffer(&pData, &numFrames, &flags, nullptr, nullptr);
                if (SUCCEEDED(hr)) {
                    if (isMuted || (flags & AUDCLNT_BUFFERFLAGS_SILENT) || !pData) {
                        int converted = (int)((int64_t)numFrames * 48000 / ep.mixFormat->nSamplesPerSec);
                        if (converted > 0) {
                            ep.queueL.insert(ep.queueL.end(), converted, 0.0f);
                            ep.queueR.insert(ep.queueR.end(), converted, 0.0f);
                        }
                    } else {
                        const uint8_t* inData[1] = { reinterpret_cast<const uint8_t*>(pData) };
                        int converted = swr_convert(ep.resampler, tmpPlanes, maxDstSamples, inData, numFrames);
                        if (converted > 0) {
                            for (int i = 0; i < converted; ++i) {
                                ep.queueL.push_back(tmpL[i] * gain);
                                ep.queueR.push_back(tmpR[i] * gain);
                            }
                        }
                    }
                    ep.capture->ReleaseBuffer(numFrames);
                } else {
                    break;
                }
            }

            // Cap runaway queues (~1 second) to avoid unbounded memory growth
            if (ep.queueL.size() > 48000) {
                size_t drop = ep.queueL.size() - 4800;
                ep.queueL.erase(ep.queueL.begin(), ep.queueL.begin() + drop);
                ep.queueR.erase(ep.queueR.begin(), ep.queueR.begin() + drop);
            }
        }

        // 2. Pace output on a steady 48 kHz QPC master clock so silent apps or idle mics never stall recording.
        LARGE_INTEGER curQpc{};
        QueryPerformanceCounter(&curQpc);
        int64_t expectedSamples = (int64_t)((double)(curQpc.QuadPart - startQpc.QuadPart) * 48000.0 / (double)freq.QuadPart);

        if (m_paused.load()) {
            // While paused, discard buffered audio so resuming starts clean without stale bursts or gaps.
            for (auto& ep : m_tracks) {
                ep.queueL.clear();
                ep.queueR.clear();
            }
            QueryPerformanceCounter(&startQpc);
            startQpc.QuadPart -= (LONGLONG)((double)totalSamplesDelivered * (double)freq.QuadPart / 48000.0);
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
            continue;
        }

        while (expectedSamples - totalSamplesDelivered >= (int64_t)blockSize) {
            std::vector<float> masterL(blockSize, 0.0f);
            std::vector<float> masterR(blockSize, 0.0f);
            std::vector<float> trackL(blockSize, 0.0f);
            std::vector<float> trackR(blockSize, 0.0f);

            for (size_t t = 0; t < m_tracks.size(); ++t) {
                auto& ep = m_tracks[t];
                std::fill(trackL.begin(), trackL.end(), 0.0f);
                std::fill(trackR.begin(), trackR.end(), 0.0f);

                size_t avail = std::min(blockSize, ep.queueL.size());
                if (avail > 0) {
                    std::copy(ep.queueL.begin(), ep.queueL.begin() + avail, trackL.begin());
                    std::copy(ep.queueR.begin(), ep.queueR.begin() + avail, trackR.begin());
                    ep.queueL.erase(ep.queueL.begin(), ep.queueL.begin() + avail);
                    ep.queueR.erase(ep.queueR.begin(), ep.queueR.begin() + avail);
                }

                for (size_t i = 0; i < blockSize; ++i) {
                    masterL[i] += trackL[i];
                    masterR[i] += trackR[i];
                }

                if (m_multiTrackCallback && !m_legacyMixMode) {
                    const float* planes[2] = { trackL.data(), trackR.data() };
                    m_multiTrackCallback((int)t, planes, (int)blockSize, totalSamplesDelivered);
                }
            }

            for (size_t i = 0; i < blockSize; ++i) {
                masterL[i] = SoftLimit(masterL[i]);
                masterR[i] = SoftLimit(masterR[i]);
            }
            const float* masterPlanes[2] = { masterL.data(), masterR.data() };

            if (m_multiTrackCallback && m_legacyMixMode) {
                m_multiTrackCallback(0, masterPlanes, (int)blockSize, totalSamplesDelivered);
            }
            if (m_callback) {
                m_callback(masterPlanes, (int)blockSize, totalSamplesDelivered);
            }

            totalSamplesDelivered += (int64_t)blockSize;
            m_samplesCaptured = totalSamplesDelivered;
        }

        std::this_thread::sleep_for(std::chrono::milliseconds(4));
    }

    for (auto& ep : m_tracks) {
        if (ep.active && ep.client) ep.client->Stop();
    }

    if (hTask) AvRevertMmThreadCharacteristics(hTask);
    CoUninitialize();
}

void WasapiCapture::Destroy() {
    Stop();

    for (auto& ep : m_tracks) {
        if (ep.resampler) swr_free(&ep.resampler);
        if (ep.mixFormat) CoTaskMemFree(ep.mixFormat);
        ep.capture.Reset();
        ep.client.Reset();
    }
    m_tracks.clear();
}

} // namespace gsr
