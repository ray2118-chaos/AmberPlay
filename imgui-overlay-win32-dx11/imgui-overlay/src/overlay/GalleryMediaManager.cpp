// ============================================================================
//  overlay/GalleryMediaManager.cpp — Direct3D 11 Thumbnail & In-Overlay Player
// ============================================================================
#include "GalleryMediaManager.h"
#include <wincodec.h>
#include <wrl/client.h>
#include <mmeapi.h>
#include <algorithm>
#include <cstdio>
#include <cmath>
#include <thread>
#include <mutex>
#include <unordered_set>
#include <deque>
#include <atomic>
#include <condition_variable>

extern "C" {
#include <libavformat/avformat.h>
#include <libavcodec/avcodec.h>
#include <libswscale/swscale.h>
#include <libswresample/swresample.h>
#include <libavutil/imgutils.h>
#include <libavutil/time.h>
#include <libavutil/opt.h>
#include <libavutil/channel_layout.h>
#include <libavutil/hwcontext.h>
}

static enum AVPixelFormat GetD3D11HwFormat(AVCodecContext* /*ctx*/, const enum AVPixelFormat* pix_fmts)
{
    for (const enum AVPixelFormat* p = pix_fmts; *p != AV_PIX_FMT_NONE; ++p)
    {
        if (*p == AV_PIX_FMT_D3D11)
            return *p;
    }
    return pix_fmts[0];
}

#pragma comment(lib, "windowscodecs.lib")
#pragma comment(lib, "winmm.lib")

namespace ov {

struct CachedImage {
    ID3D11ShaderResourceView* srv = nullptr;
    int width = 0;
    int height = 0;
};

struct DecodedThumb {
    std::string filePath;
    std::vector<uint8_t> rgba;
    int width = 0;
    int height = 0;
    bool ok = false;
};

static ID3D11Device*        s_device = nullptr;
static ID3D11DeviceContext* s_context = nullptr;
static std::unordered_map<std::string, ID3D11ShaderResourceView*> s_thumbnailCache;
static std::unordered_map<std::string, CachedImage> s_fullImageCache;
static InOverlayVideoPlayer s_globalVideoPlayer;

// Background thumbnail worker state
static std::mutex s_thumbMutex;
static std::condition_variable s_thumbCv;
static std::deque<std::pair<std::string, bool>> s_thumbQueue;
static std::unordered_set<std::string> s_thumbInFlight;
static std::unordered_set<std::string> s_thumbFailed;
static std::vector<DecodedThumb> s_thumbReady;
static std::thread s_thumbWorker;
static std::atomic<bool> s_thumbWorkerStop{ false };

static void ConfigureSwsColorSpace(SwsContext* sws, const AVCodecContext* codecCtx)
{
    if (!sws || !codecCtx) return;
    int srcSpace = SWS_CS_ITU709;
    if (codecCtx->colorspace == AVCOL_SPC_BT470BG || codecCtx->colorspace == AVCOL_SPC_SMPTE170M)
        srcSpace = SWS_CS_ITU601;
    else if (codecCtx->colorspace == AVCOL_SPC_BT2020_NCL || codecCtx->colorspace == AVCOL_SPC_BT2020_CL)
        srcSpace = SWS_CS_BT2020;

    int srcRange = (codecCtx->color_range == AVCOL_RANGE_JPEG) ? 1 : 0;
    int dstRange = 1;
    const int* srcCoeffs = sws_getCoefficients(srcSpace);
    const int* dstCoeffs = sws_getCoefficients(SWS_CS_DEFAULT);
    sws_setColorspaceDetails(sws, srcCoeffs, srcRange, dstCoeffs, dstRange, 0, 1 << 16, 1 << 16);
}

struct AudioChunk {
    WAVEHDR hdr{};
    std::vector<uint8_t> data;
    bool prepared = false;
};
static const int AUDIO_CHUNK_COUNT = 24;
static AudioChunk s_audioChunks[AUDIO_CHUNK_COUNT];
static int s_audioChunkIdx = 0;

static ID3D11ShaderResourceView* CreateD3D11TextureSRV(ID3D11Device* device, const uint8_t* rgba, int width, int height)
{
    if (!device || !rgba || width <= 0 || height <= 0)
        return nullptr;

    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = width;
    desc.Height = height;
    desc.MipLevels = 1;
    desc.ArraySize = 1;
    desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.Usage = D3D11_USAGE_IMMUTABLE;
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;

    D3D11_SUBRESOURCE_DATA initData{};
    initData.pSysMem = rgba;
    initData.SysMemPitch = width * 4;

    ID3D11Texture2D* tex = nullptr;
    HRESULT hr = device->CreateTexture2D(&desc, &initData, &tex);
    if (FAILED(hr) || !tex)
        return nullptr;

    D3D11_SHADER_RESOURCE_VIEW_DESC srvDesc{};
    srvDesc.Format = desc.Format;
    srvDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
    srvDesc.Texture2D.MipLevels = 1;

    ID3D11ShaderResourceView* srv = nullptr;
    hr = device->CreateShaderResourceView(tex, &srvDesc, &srv);
    tex->Release();

    return SUCCEEDED(hr) ? srv : nullptr;
}

static bool DecodeWicPixels(const std::string& filePath, std::vector<uint8_t>& outRgba, int& outW, int& outH, int maxThumbWidth = 0)
{
    if (filePath.empty()) return false;
    int wlen = MultiByteToWideChar(CP_UTF8, 0, filePath.c_str(), -1, nullptr, 0);
    if (wlen <= 0) return false;
    std::wstring wpath(wlen, 0);
    MultiByteToWideChar(CP_UTF8, 0, filePath.c_str(), -1, &wpath[0], wlen);

    Microsoft::WRL::ComPtr<IWICImagingFactory> factory;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory))))
        return false;

    Microsoft::WRL::ComPtr<IWICBitmapDecoder> decoder;
    if (FAILED(factory->CreateDecoderFromFilename(wpath.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &decoder)))
        return false;

    Microsoft::WRL::ComPtr<IWICBitmapFrameDecode> frame;
    if (FAILED(decoder->GetFrame(0, &frame)))
        return false;

    Microsoft::WRL::ComPtr<IWICBitmapSource> src = frame;
    UINT w = 0, h = 0;
    frame->GetSize(&w, &h);
    if (w == 0 || h == 0) return false;

    if (maxThumbWidth > 0 && (int)w > maxThumbWidth)
    {
        UINT tw = (UINT)maxThumbWidth;
        UINT th = std::max(1u, (UINT)((double)h * (double)tw / (double)w));
        Microsoft::WRL::ComPtr<IWICBitmapScaler> scaler;
        if (SUCCEEDED(factory->CreateBitmapScaler(&scaler)) &&
            SUCCEEDED(scaler->Initialize(frame.Get(), tw, th, WICBitmapInterpolationModeFant)))
        {
            src = scaler;
            w = tw;
            h = th;
        }
    }

    Microsoft::WRL::ComPtr<IWICFormatConverter> converter;
    if (FAILED(factory->CreateFormatConverter(&converter)))
        return false;

    if (FAILED(converter->Initialize(src.Get(), GUID_WICPixelFormat32bppRGBA,
                                     WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom)))
        return false;

    outRgba.resize((size_t)w * h * 4);
    if (FAILED(converter->CopyPixels(nullptr, w * 4, (UINT)outRgba.size(), outRgba.data())))
        return false;

    outW = (int)w;
    outH = (int)h;
    return true;
}

static bool DecodeVideoThumbPixels(const std::string& filePath, std::vector<uint8_t>& outRgba, int& outW, int& outH)
{
    if (filePath.empty()) return false;

    AVFormatContext* fmtCtx = nullptr;
    if (avformat_open_input(&fmtCtx, filePath.c_str(), nullptr, nullptr) < 0)
        return false;

    if (avformat_find_stream_info(fmtCtx, nullptr) < 0)
    {
        avformat_close_input(&fmtCtx);
        return false;
    }

    int vStream = av_find_best_stream(fmtCtx, AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0);
    if (vStream < 0)
    {
        avformat_close_input(&fmtCtx);
        return false;
    }

    AVCodecParameters* codecPar = fmtCtx->streams[vStream]->codecpar;
    const AVCodec* codec = avcodec_find_decoder(codecPar->codec_id);
    if (!codec)
    {
        avformat_close_input(&fmtCtx);
        return false;
    }

    AVCodecContext* codecCtx = avcodec_alloc_context3(codec);
    if (!codecCtx || avcodec_parameters_to_context(codecCtx, codecPar) < 0 || avcodec_open2(codecCtx, codec, nullptr) < 0)
    {
        if (codecCtx) avcodec_free_context(&codecCtx);
        avformat_close_input(&fmtCtx);
        return false;
    }

    int origW = codecCtx->width;
    int origH = codecCtx->height;
    int durationSec = 0;
    if (fmtCtx->duration > 0)
        durationSec = (int)(fmtCtx->duration / AV_TIME_BASE);
    else if (fmtCtx->streams[vStream]->duration > 0)
        durationSec = (int)(fmtCtx->streams[vStream]->duration * av_q2d(fmtCtx->streams[vStream]->time_base));

    if (durationSec > 2)
    {
        av_seek_frame(fmtCtx, -1, (int64_t)(1.0 * AV_TIME_BASE), AVSEEK_FLAG_BACKWARD);
        avcodec_flush_buffers(codecCtx);
    }

    AVPacket* pkt = av_packet_alloc();
    AVFrame* frame = av_frame_alloc();
    AVFrame* rgbFrame = av_frame_alloc();

    int thumbW = 384;
    int thumbH = (origW > 0 && origH > 0) ? (int)((float)thumbW * (float)origH / (float)origW) : 216;
    if (thumbH <= 0) thumbH = 216;

    outRgba.resize((size_t)thumbW * thumbH * 4);
    av_image_fill_arrays(rgbFrame->data, rgbFrame->linesize, outRgba.data(),
                         AV_PIX_FMT_RGBA, thumbW, thumbH, 1);

    SwsContext* sws = sws_getContext(origW, origH, codecCtx->pix_fmt,
                                     thumbW, thumbH, AV_PIX_FMT_RGBA,
                                     SWS_BILINEAR, nullptr, nullptr, nullptr);
    ConfigureSwsColorSpace(sws, codecCtx);

    bool ok = false;
    for (int p = 0; p < 80; ++p)
    {
        if (av_read_frame(fmtCtx, pkt) < 0) break;
        if (pkt->stream_index == vStream)
        {
            if (avcodec_send_packet(codecCtx, pkt) == 0 && avcodec_receive_frame(codecCtx, frame) == 0)
            {
                if (sws)
                {
                    sws_scale(sws, frame->data, frame->linesize, 0, origH,
                              rgbFrame->data, rgbFrame->linesize);
                    outW = thumbW;
                    outH = thumbH;
                    ok = true;
                }
                av_packet_unref(pkt);
                break;
            }
        }
        av_packet_unref(pkt);
    }

    if (sws) sws_freeContext(sws);
    av_frame_free(&rgbFrame);
    av_frame_free(&frame);
    av_packet_free(&pkt);
    avcodec_free_context(&codecCtx);
    avformat_close_input(&fmtCtx);
    return ok;
}

static void EnsureThumbWorker()
{
    if (s_thumbWorker.joinable()) return;
    s_thumbWorkerStop.store(false);
    s_thumbWorker = std::thread([]() {
        HRESULT hrCo = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        while (!s_thumbWorkerStop.load())
        {
            std::pair<std::string, bool> job;
            {
                std::unique_lock<std::mutex> lock(s_thumbMutex);
                s_thumbCv.wait(lock, []() {
                    return s_thumbWorkerStop.load() || !s_thumbQueue.empty();
                });
                if (s_thumbWorkerStop.load()) break;
                job = std::move(s_thumbQueue.front());
                s_thumbQueue.pop_front();
            }

            DecodedThumb res{};
            res.filePath = job.first;
            if (job.second)
                res.ok = DecodeVideoThumbPixels(job.first, res.rgba, res.width, res.height);
            else
                res.ok = DecodeWicPixels(job.first, res.rgba, res.width, res.height, 384);

            {
                std::lock_guard<std::mutex> lock(s_thumbMutex);
                s_thumbInFlight.erase(job.first);
                if (res.ok)
                    s_thumbReady.push_back(std::move(res));
                else
                    s_thumbFailed.insert(job.first);
            }
        }
        if (SUCCEEDED(hrCo)) CoUninitialize();
    });
}

static void StopThumbWorker()
{
    if (s_thumbWorker.joinable())
    {
        s_thumbWorkerStop.store(true);
        s_thumbCv.notify_all();
        s_thumbWorker.join();
    }
    std::lock_guard<std::mutex> lock(s_thumbMutex);
    s_thumbQueue.clear();
    s_thumbInFlight.clear();
    s_thumbFailed.clear();
    s_thumbReady.clear();
}

void GalleryMediaManager::SetDevice(ID3D11Device* device, ID3D11DeviceContext* context)
{
    s_device = device;
    s_context = context;
}

ID3D11Device* GalleryMediaManager::GetDevice()
{
    return s_device;
}

ID3D11DeviceContext* GalleryMediaManager::GetContext()
{
    return s_context;
}

InOverlayVideoPlayer& GalleryMediaManager::GetVideoPlayer()
{
    return s_globalVideoPlayer;
}

ID3D11ShaderResourceView* GalleryMediaManager::GetThumbnail(const std::string& filePath, bool isVideo)
{
    if (filePath.empty() || !s_device) return nullptr;

    // Upload any completed background thumbnails on the render thread
    {
        std::vector<DecodedThumb> finished;
        {
            std::lock_guard<std::mutex> lock(s_thumbMutex);
            if (!s_thumbReady.empty()) finished.swap(s_thumbReady);
        }
        for (auto& dt : finished)
        {
            if (s_thumbnailCache.find(dt.filePath) != s_thumbnailCache.end()) continue;
            ID3D11ShaderResourceView* srv = CreateD3D11TextureSRV(s_device, dt.rgba.data(), dt.width, dt.height);
            if (srv) s_thumbnailCache[dt.filePath] = srv;
        }
    }

    auto it = s_thumbnailCache.find(filePath);
    if (it != s_thumbnailCache.end())
        return it->second;

    // Queue asynchronous decode if not already running/failed
    {
        std::lock_guard<std::mutex> lock(s_thumbMutex);
        if (s_thumbInFlight.count(filePath) || s_thumbFailed.count(filePath))
            return nullptr;
        s_thumbInFlight.insert(filePath);
        s_thumbQueue.emplace_back(filePath, isVideo);
    }
    EnsureThumbWorker();
    s_thumbCv.notify_one();
    return nullptr;
}

ID3D11ShaderResourceView* GalleryMediaManager::GetFullImage(const std::string& filePath, int* outW, int* outH)
{
    if (filePath.empty() || !s_device) return nullptr;

    auto it = s_fullImageCache.find(filePath);
    if (it != s_fullImageCache.end())
    {
        if (outW) *outW = it->second.width;
        if (outH) *outH = it->second.height;
        return it->second.srv;
    }

    std::vector<uint8_t> rgba;
    int w = 0, h = 0;
    if (!DecodeWicPixels(filePath, rgba, w, h, 0))
        return nullptr;

    ID3D11ShaderResourceView* srv = CreateD3D11TextureSRV(s_device, rgba.data(), w, h);
    if (srv)
    {
        if (outW) *outW = w;
        if (outH) *outH = h;
        s_fullImageCache[filePath] = { srv, w, h };
    }
    return srv;
}

void GalleryMediaManager::InvalidateThumbnail(const std::string& filePath)
{
    auto it = s_thumbnailCache.find(filePath);
    if (it != s_thumbnailCache.end())
    {
        if (it->second) it->second->Release();
        s_thumbnailCache.erase(it);
    }

    auto it2 = s_fullImageCache.find(filePath);
    if (it2 != s_fullImageCache.end())
    {
        if (it2->second.srv) it2->second.srv->Release();
        s_fullImageCache.erase(it2);
    }

    std::lock_guard<std::mutex> lock(s_thumbMutex);
    s_thumbFailed.erase(filePath);
}

void GalleryMediaManager::ClearCache()
{
    StopThumbWorker();

    for (auto& pair : s_thumbnailCache)
    {
        if (pair.second) pair.second->Release();
    }
    s_thumbnailCache.clear();

    for (auto& pair : s_fullImageCache)
    {
        if (pair.second.srv) pair.second.srv->Release();
    }
    s_fullImageCache.clear();

    s_globalVideoPlayer.Close();
}

bool GalleryMediaManager::GetMediaInfo(const std::string& filePath, bool isVideo, int& outW, int& outH, int& outDurationSec)
{
    outW = 1920;
    outH = 1080;
    outDurationSec = 0;
    if (filePath.empty()) return false;

    if (isVideo)
    {
        AVFormatContext* fmtCtx = nullptr;
        if (avformat_open_input(&fmtCtx, filePath.c_str(), nullptr, nullptr) < 0)
            return false;
        if (avformat_find_stream_info(fmtCtx, nullptr) < 0)
        {
            avformat_close_input(&fmtCtx);
            return false;
        }

        int vStream = av_find_best_stream(fmtCtx, AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0);
        if (vStream >= 0)
        {
            AVCodecParameters* p = fmtCtx->streams[vStream]->codecpar;
            if (p->width > 0 && p->height > 0)
            {
                outW = p->width;
                outH = p->height;
            }
            if (fmtCtx->duration > 0)
                outDurationSec = (int)(fmtCtx->duration / AV_TIME_BASE);
            else if (fmtCtx->streams[vStream]->duration > 0)
                outDurationSec = (int)(fmtCtx->streams[vStream]->duration * av_q2d(fmtCtx->streams[vStream]->time_base));
        }
        avformat_close_input(&fmtCtx);
        return true;
    }
    else
    {
        int wlen = MultiByteToWideChar(CP_UTF8, 0, filePath.c_str(), -1, nullptr, 0);
        if (wlen <= 0) return false;
        std::wstring wpath(wlen, 0);
        MultiByteToWideChar(CP_UTF8, 0, filePath.c_str(), -1, &wpath[0], wlen);

        Microsoft::WRL::ComPtr<IWICImagingFactory> factory;
        if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory))))
            return false;

        Microsoft::WRL::ComPtr<IWICBitmapDecoder> decoder;
        if (FAILED(factory->CreateDecoderFromFilename(wpath.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &decoder)))
            return false;

        Microsoft::WRL::ComPtr<IWICBitmapFrameDecode> frame;
        if (FAILED(decoder->GetFrame(0, &frame)))
            return false;

        UINT w = 0, h = 0;
        if (SUCCEEDED(frame->GetSize(&w, &h)) && w > 0 && h > 0)
        {
            outW = (int)w;
            outH = (int)h;
            return true;
        }
        return false;
    }
}

// ---------------------------------------------------------------------------
// InOverlayVideoPlayer — Multi-track audio mixing + audio-clock A/V sync
// ---------------------------------------------------------------------------
InOverlayVideoPlayer::InOverlayVideoPlayer() = default;

InOverlayVideoPlayer::~InOverlayVideoPlayer()
{
    Close();
}

void InOverlayVideoPlayer::InitAudioDevice()
{
    CloseAudioDevice();
    WAVEFORMATEX wfx{};
    wfx.wFormatTag = WAVE_FORMAT_PCM;
    wfx.nChannels = 2;
    wfx.nSamplesPerSec = 48000;
    wfx.wBitsPerSample = 16;
    wfx.nBlockAlign = wfx.nChannels * (wfx.wBitsPerSample / 8);
    wfx.nAvgBytesPerSec = wfx.nSamplesPerSec * wfx.nBlockAlign;

    HWAVEOUT hWave = nullptr;
    if (waveOutOpen(&hWave, WAVE_MAPPER, &wfx, 0, 0, CALLBACK_NULL) == MMSYSERR_NOERROR)
    {
        m_hWaveOut = hWave;
        waveOutPause(hWave);
        SetVolume(m_volume, m_isMuted);
    }
}

void InOverlayVideoPlayer::CloseAudioDevice()
{
    if (m_hWaveOut)
    {
        HWAVEOUT hWave = (HWAVEOUT)m_hWaveOut;
        waveOutReset(hWave);
        for (int i = 0; i < AUDIO_CHUNK_COUNT; ++i)
        {
            if (s_audioChunks[i].prepared)
            {
                waveOutUnprepareHeader(hWave, &s_audioChunks[i].hdr, sizeof(WAVEHDR));
                s_audioChunks[i].prepared = false;
            }
            s_audioChunks[i].data.clear();
        }
        waveOutClose(hWave);
        m_hWaveOut = nullptr;
    }
    m_audioSamplesQueued = 0;
    m_lastWaveSample = 0;
    m_staleWaveTicks = 0;
    m_usingAudioClock = false;
}

void InOverlayVideoPlayer::SetVolume(int volume, bool isMuted)
{
    m_volume = volume;
    m_isMuted = isMuted;
    if (!m_hWaveOut) return;
    HWAVEOUT hWave = (HWAVEOUT)m_hWaveOut;
    if (isMuted || volume <= 0)
    {
        waveOutSetVolume(hWave, 0);
    }
    else
    {
        float v = std::clamp((float)volume / 100.0f, 0.0f, 1.0f);
        WORD w = (WORD)(v * 0xFFFF);
        DWORD dw = ((DWORD)w) | (((DWORD)w) << 16);
        waveOutSetVolume(hWave, dw);
    }
}

void InOverlayVideoPlayer::ProcessAudioPacket(void* pPkt)
{
    if (!m_isPlaying || m_audioTracks.empty() || !m_hWaveOut) return;
    AVPacket* pkt = (AVPacket*)pPkt;

    for (auto& tr : m_audioTracks)
    {
        if (tr.streamIdx != pkt->stream_index) continue;
        AVCodecContext* aCtx = (AVCodecContext*)tr.codecCtx;
        AVFrame* aFrame = (AVFrame*)tr.frame;
        SwrContext* swr = (SwrContext*)tr.swrCtx;
        if (!aCtx || !aFrame || !swr) return;

        if (avcodec_send_packet(aCtx, pkt) < 0) return;

        while (avcodec_receive_frame(aCtx, aFrame) == 0)
        {
            int maxOutSamples = swr_get_out_samples(swr, aFrame->nb_samples);
            if (maxOutSamples <= 0) maxOutSamples = 4096;

            size_t outBytes = (size_t)maxOutSamples * 2 * sizeof(int16_t);
            if (m_audioPcmBuffer.size() < outBytes)
                m_audioPcmBuffer.resize(outBytes);

            uint8_t* outData[1] = { m_audioPcmBuffer.data() };
            int converted = swr_convert(swr, outData, maxOutSamples,
                                        (const uint8_t**)aFrame->data, aFrame->nb_samples);
            if (converted > 0)
            {
                const int16_t* s = (const int16_t*)m_audioPcmBuffer.data();
                tr.pendingPcm.insert(tr.pendingPcm.end(), s, s + converted * 2);
                if (tr.pendingPcm.size() > 48000 * 4) // cap runaway queue at 2s stereo
                {
                    tr.pendingPcm.erase(tr.pendingPcm.begin(), tr.pendingPcm.begin() + (tr.pendingPcm.size() - 48000 * 2));
                }
            }
        }
        break;
    }

    FlushMixedAudio(false);
}

void InOverlayVideoPlayer::FlushMixedAudio(bool forceAll)
{
    if (!m_isPlaying || !m_hWaveOut || m_audioTracks.empty()) return;

    size_t minAvail = SIZE_MAX;
    size_t maxAvail = 0;
    for (const auto& tr : m_audioTracks)
    {
        minAvail = std::min(minAvail, tr.pendingPcm.size());
        maxAvail = std::max(maxAvail, tr.pendingPcm.size());
    }
    if (m_audioTracks.size() == 1) minAvail = maxAvail;

    // If all tracks have data OR one track is lagging far behind (>12000 samples) near EOF, mix what is ready
    bool allowPartial = forceAll || (maxAvail > 12000 && minAvail == 0);
    size_t mixSamples = allowPartial ? maxAvail : minAvail;
    if (mixSamples == SIZE_MAX || mixSamples == 0) return;

    // Require at least 960 stereo samples (~10 ms) unless forcing flush
    if (!allowPartial && mixSamples < 960) return;
    if (mixSamples > 16384) mixSamples = 16384;
    mixSamples &= ~size_t(1); // keep L/R pair aligned

    std::vector<int16_t> mixed(mixSamples, 0);
    for (auto& tr : m_audioTracks)
    {
        size_t take = std::min(mixSamples, tr.pendingPcm.size());
        for (size_t i = 0; i < take; ++i)
        {
            int sum = (int)mixed[i] + (int)tr.pendingPcm[i];
            mixed[i] = (int16_t)std::clamp(sum, -32768, 32767);
        }
        if (take > 0)
            tr.pendingPcm.erase(tr.pendingPcm.begin(), tr.pendingPcm.begin() + take);
    }

    HWAVEOUT hWave = (HWAVEOUT)m_hWaveOut;
    AudioChunk& chunk = s_audioChunks[s_audioChunkIdx];
    s_audioChunkIdx = (s_audioChunkIdx + 1) % AUDIO_CHUNK_COUNT;

    if (chunk.prepared)
    {
        if (!(chunk.hdr.dwFlags & WHDR_DONE))
            return;
        waveOutUnprepareHeader(hWave, &chunk.hdr, sizeof(WAVEHDR));
        chunk.prepared = false;
    }

    size_t pcmBytes = mixSamples * sizeof(int16_t);
    chunk.data.resize(pcmBytes);
    memcpy(chunk.data.data(), mixed.data(), pcmBytes);
    memset(&chunk.hdr, 0, sizeof(WAVEHDR));
    chunk.hdr.lpData = (LPSTR)chunk.data.data();
    chunk.hdr.dwBufferLength = (DWORD)pcmBytes;

    if (waveOutPrepareHeader(hWave, &chunk.hdr, sizeof(WAVEHDR)) == MMSYSERR_NOERROR)
    {
        chunk.prepared = true;
        if (waveOutWrite(hWave, &chunk.hdr, sizeof(WAVEHDR)) == MMSYSERR_NOERROR)
        {
            m_audioSamplesQueued += mixSamples / 2;
            m_usingAudioClock = true;
        }
    }
}

double InOverlayVideoPlayer::QueryPlaybackClock()
{
    auto now = std::chrono::steady_clock::now();
    double dt = std::chrono::duration<double>(now - m_lastClock).count();
    m_lastClock = now;
    if (dt < 0.0) dt = 0.0;
    if (dt > 0.08) dt = 0.08;

    if (m_hWaveOut && m_usingAudioClock && m_audioSamplesQueued > 0)
    {
        MMTIME mmt{};
        mmt.wType = TIME_SAMPLES;
        if (waveOutGetPosition((HWAVEOUT)m_hWaveOut, &mmt, sizeof(mmt)) == MMSYSERR_NOERROR && mmt.wType == TIME_SAMPLES)
        {
            if (mmt.u.sample != m_lastWaveSample)
            {
                m_lastWaveSample = mmt.u.sample;
                m_staleWaveTicks = 0;
                double waveTime = m_audioClockBaseSec + (double)mmt.u.sample / 48000.0;
                return std::max(0.0, waveTime);
            }
            // If waveOut hasn't started ticking yet (or stalled right after Play/Seek), keep advancing smoothly with steady_clock
            m_staleWaveTicks++;
            if (m_staleWaveTicks < 4)
                return m_currentTime;
        }
    }
    return m_currentTime + dt;
}

void InOverlayVideoPlayer::Close()
{
    m_isOpen = false;
    m_isPlaying = false;
    m_currentTime = 0.0;
    m_duration = 0.0;
    m_width = 0;
    m_height = 0;
    m_currentFile.clear();
    m_hasBufferedVideoFrame = false;
    m_nextVideoPts = 0.0;
    m_audioClockBaseSec = 0.0;

    CloseAudioDevice();

    if (m_srv) { m_srv->Release(); m_srv = nullptr; }
    if (m_texture) { m_texture->Release(); m_texture = nullptr; }

    if (m_swsCtx) { sws_freeContext((SwsContext*)m_swsCtx); m_swsCtx = nullptr; }
    m_swsSrcPixFmt = -1;
    for (auto& tr : m_audioTracks)
    {
        if (tr.swrCtx) swr_free((SwrContext**)&tr.swrCtx);
        if (tr.frame) { AVFrame* f = (AVFrame*)tr.frame; av_frame_free(&f); }
        if (tr.codecCtx) { AVCodecContext* c = (AVCodecContext*)tr.codecCtx; avcodec_free_context(&c); }
    }
    m_audioTracks.clear();

    if (m_frame) { AVFrame* f = (AVFrame*)m_frame; av_frame_free(&f); m_frame = nullptr; }
    if (m_swFrame) { AVFrame* f = (AVFrame*)m_swFrame; av_frame_free(&f); m_swFrame = nullptr; }
    if (m_bufferedFrame) { AVFrame* f = (AVFrame*)m_bufferedFrame; av_frame_free(&f); m_bufferedFrame = nullptr; }
    if (m_rgbFrame) { AVFrame* f = (AVFrame*)m_rgbFrame; av_frame_free(&f); m_rgbFrame = nullptr; }
    if (m_pkt) { AVPacket* p = (AVPacket*)m_pkt; av_packet_free(&p); m_pkt = nullptr; }

    if (m_codecCtx) { AVCodecContext* c = (AVCodecContext*)m_codecCtx; avcodec_free_context(&c); m_codecCtx = nullptr; }
    if (m_hwDeviceCtx) { AVBufferRef* hr = (AVBufferRef*)m_hwDeviceCtx; av_buffer_unref(&hr); m_hwDeviceCtx = nullptr; }
    if (m_fmtCtx) { AVFormatContext* fc = (AVFormatContext*)m_fmtCtx; avformat_close_input(&fc); m_fmtCtx = nullptr; }
    m_usingHwDecode = false;

    m_videoStreamIdx = -1;
    m_rgbBuffer.clear();
    m_audioPcmBuffer.clear();
}

bool InOverlayVideoPlayer::Open(const std::string& filePath, ID3D11Device* device, ID3D11DeviceContext* context)
{
    if (filePath.empty()) return false;
    if (m_isOpen && m_currentFile == filePath) return true;

    Close();

    m_device = device ? device : s_device;
    m_context = context ? context : s_context;
    if (!m_device || !m_context) return false;

    AVFormatContext* fmtCtx = nullptr;
    if (avformat_open_input(&fmtCtx, filePath.c_str(), nullptr, nullptr) < 0)
        return false;
    m_fmtCtx = fmtCtx;

    if (avformat_find_stream_info(fmtCtx, nullptr) < 0)
    {
        Close();
        return false;
    }

    m_videoStreamIdx = av_find_best_stream(fmtCtx, AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0);
    if (m_videoStreamIdx < 0)
    {
        Close();
        return false;
    }

    AVCodecParameters* codecPar = fmtCtx->streams[m_videoStreamIdx]->codecpar;
    const AVCodec* codec = avcodec_find_decoder(codecPar->codec_id);
    if (!codec) { Close(); return false; }

    AVCodecContext* codecCtx = avcodec_alloc_context3(codec);
    if (!codecCtx || avcodec_parameters_to_context(codecCtx, codecPar) < 0)
    {
        if (codecCtx) avcodec_free_context(&codecCtx);
        Close();
        return false;
    }
    // Try hardware-accelerated D3D11VA decoding first (falls back seamlessly to multi-threaded CPU decoding)
    bool supportsD3D11 = false;
    for (int i = 0; ; ++i)
    {
        const AVCodecHWConfig* cfg = avcodec_get_hw_config(codec, i);
        if (!cfg) break;
        if ((cfg->methods & AV_CODEC_HW_CONFIG_METHOD_HW_DEVICE_CTX) && cfg->device_type == AV_HWDEVICE_TYPE_D3D11VA)
        {
            supportsD3D11 = true;
            break;
        }
    }
    if (supportsD3D11)
    {
        AVBufferRef* hwDev = nullptr;
        if (av_hwdevice_ctx_create(&hwDev, AV_HWDEVICE_TYPE_D3D11VA, nullptr, nullptr, 0) >= 0 && hwDev)
        {
            codecCtx->hw_device_ctx = av_buffer_ref(hwDev);
            codecCtx->get_format = GetD3D11HwFormat;
            m_hwDeviceCtx = hwDev;
            m_usingHwDecode = true;
        }
    }
    if (!m_usingHwDecode)
    {
        codecCtx->thread_count = 0; // auto multi-threaded decode for smooth CPU fallback
        codecCtx->thread_type = FF_THREAD_FRAME | FF_THREAD_SLICE;
    }
    if (avcodec_open2(codecCtx, codec, nullptr) < 0)
    {
        // Retry without D3D11VA if driver rejects the codec/profile
        if (m_usingHwDecode)
        {
            if (codecCtx->hw_device_ctx) av_buffer_unref(&codecCtx->hw_device_ctx);
            if (m_hwDeviceCtx) { AVBufferRef* hr = (AVBufferRef*)m_hwDeviceCtx; av_buffer_unref(&hr); m_hwDeviceCtx = nullptr; }
            codecCtx->get_format = nullptr;
            m_usingHwDecode = false;
            codecCtx->thread_count = 0;
            codecCtx->thread_type = FF_THREAD_FRAME | FF_THREAD_SLICE;
        }
        if (avcodec_open2(codecCtx, codec, nullptr) < 0)
        {
            avcodec_free_context(&codecCtx);
            Close();
            return false;
        }
    }
    m_codecCtx = codecCtx;

    m_width = codecCtx->width;
    m_height = codecCtx->height;
    if (m_width <= 0 || m_height <= 0) { Close(); return false; }

    m_videoTimeBase = av_q2d(fmtCtx->streams[m_videoStreamIdx]->time_base);
    m_videoStartPtsSec = (fmtCtx->streams[m_videoStreamIdx]->start_time != AV_NOPTS_VALUE)
                             ? (double)fmtCtx->streams[m_videoStreamIdx]->start_time * m_videoTimeBase
                             : 0.0;
    if (fmtCtx->duration > 0)
        m_duration = (double)fmtCtx->duration / (double)AV_TIME_BASE;
    else if (fmtCtx->streams[m_videoStreamIdx]->duration > 0)
        m_duration = fmtCtx->streams[m_videoStreamIdx]->duration * m_videoTimeBase;
    else
        m_duration = 15.0;

    // Open ALL audio streams (up to 6 tracks) for mixed playback!
    for (unsigned int i = 0; i < fmtCtx->nb_streams && m_audioTracks.size() < 6; ++i)
    {
        AVCodecParameters* aPar = fmtCtx->streams[i]->codecpar;
        if (aPar->codec_type != AVMEDIA_TYPE_AUDIO) continue;

        const AVCodec* aCodec = avcodec_find_decoder(aPar->codec_id);
        if (!aCodec) continue;
        AVCodecContext* aCtx = avcodec_alloc_context3(aCodec);
        if (!aCtx || avcodec_parameters_to_context(aCtx, aPar) < 0 || avcodec_open2(aCtx, aCodec, nullptr) < 0)
        {
            if (aCtx) avcodec_free_context(&aCtx);
            continue;
        }

        AVChannelLayout outLayout = AV_CHANNEL_LAYOUT_STEREO;
        SwrContext* swr = nullptr;
        if (swr_alloc_set_opts2(&swr, &outLayout, AV_SAMPLE_FMT_S16, 48000,
                                &aCtx->ch_layout, aCtx->sample_fmt, aCtx->sample_rate,
                                0, nullptr) >= 0 && swr && swr_init(swr) >= 0)
        {
            AudioTrackDecoder tr{};
            tr.streamIdx = (int)i;
            tr.timeBase = av_q2d(fmtCtx->streams[i]->time_base);
            tr.codecCtx = aCtx;
            tr.swrCtx = swr;
            tr.frame = av_frame_alloc();
            m_audioTracks.push_back(std::move(tr));
        }
        else
        {
            if (swr) swr_free(&swr);
            avcodec_free_context(&aCtx);
        }
    }
    if (!m_audioTracks.empty())
    {
        InitAudioDevice();
    }

    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = m_width;
    desc.Height = m_height;
    desc.MipLevels = 1;
    desc.ArraySize = 1;
    desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.Usage = D3D11_USAGE_DYNAMIC;
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;

    if (FAILED(m_device->CreateTexture2D(&desc, nullptr, &m_texture)) || !m_texture)
    {
        Close();
        return false;
    }

    D3D11_SHADER_RESOURCE_VIEW_DESC srvDesc{};
    srvDesc.Format = desc.Format;
    srvDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
    srvDesc.Texture2D.MipLevels = 1;
    if (FAILED(m_device->CreateShaderResourceView(m_texture, &srvDesc, &m_srv)) || !m_srv)
    {
        Close();
        return false;
    }

    // Lazy-init sws context on first uploaded frame so D3D11VA (NV12/P010) and SW formats both match automatically
    m_swsCtx = nullptr;
    m_swsSrcPixFmt = -1;

    m_frame = av_frame_alloc();
    m_swFrame = av_frame_alloc();
    m_bufferedFrame = av_frame_alloc();
    m_rgbFrame = av_frame_alloc();
    m_pkt = av_packet_alloc();

    m_rgbBuffer.resize((size_t)m_width * m_height * 4, 0);
    av_image_fill_arrays(((AVFrame*)m_rgbFrame)->data, ((AVFrame*)m_rgbFrame)->linesize,
                         m_rgbBuffer.data(), AV_PIX_FMT_RGBA, m_width, m_height, 1);

    m_currentFile = filePath;
    m_isOpen = true;
    m_isPlaying = false;
    m_currentTime = 0.0;
    m_audioClockBaseSec = 0.0;
    m_audioSamplesQueued = 0;
    m_lastWaveSample = 0;
    m_staleWaveTicks = 0;
    m_usingAudioClock = false;
    m_hasBufferedVideoFrame = false;
    m_nextVideoPts = 0.0;
    m_lastClock = std::chrono::steady_clock::now();

    DecodeNextFrame();
    return true;
}

void InOverlayVideoPlayer::Play()
{
    if (!m_isOpen) return;
    if (m_currentTime >= m_duration - 0.05)
    {
        Seek(0.0);
    }
    m_isPlaying = true;
    m_staleWaveTicks = 0;
    m_lastClock = std::chrono::steady_clock::now();
    if (m_hWaveOut) waveOutRestart((HWAVEOUT)m_hWaveOut);
}

void InOverlayVideoPlayer::Pause()
{
    m_isPlaying = false;
    if (m_hWaveOut) waveOutPause((HWAVEOUT)m_hWaveOut);
}

void InOverlayVideoPlayer::TogglePlay()
{
    if (m_isPlaying) Pause();
    else Play();
}

void InOverlayVideoPlayer::Seek(double targetSec)
{
    if (!m_isOpen || !m_fmtCtx || m_videoStreamIdx < 0) return;

    m_currentTime = std::clamp(targetSec, 0.0, m_duration);
    m_audioClockBaseSec = m_currentTime;
    m_audioSamplesQueued = 0;
    m_lastWaveSample = 0;
    m_staleWaveTicks = 0;
    m_usingAudioClock = false;

    AVFormatContext* fmtCtx = (AVFormatContext*)m_fmtCtx;
    AVCodecContext* codecCtx = (AVCodecContext*)m_codecCtx;
    AVFrame* frame = (AVFrame*)m_frame;
    AVPacket* pkt = (AVPacket*)m_pkt;

    // Seek cleanly to the preceding keyframe (no AVSEEK_FLAG_ANY — avoids 1-2s stalls & corrupt frames)
    int64_t targetTs = (int64_t)((m_currentTime + m_videoStartPtsSec) / m_videoTimeBase);
    av_seek_frame(fmtCtx, m_videoStreamIdx, targetTs, AVSEEK_FLAG_BACKWARD);
    avcodec_flush_buffers(codecCtx);

    for (auto& tr : m_audioTracks)
    {
        if (tr.codecCtx) avcodec_flush_buffers((AVCodecContext*)tr.codecCtx);
        tr.pendingPcm.clear();
    }
    if (m_hWaveOut)
    {
        HWAVEOUT hWave = (HWAVEOUT)m_hWaveOut;
        waveOutReset(hWave);
        for (int i = 0; i < AUDIO_CHUNK_COUNT; ++i)
        {
            if (s_audioChunks[i].prepared)
            {
                waveOutUnprepareHeader(hWave, &s_audioChunks[i].hdr, sizeof(WAVEHDR));
                s_audioChunks[i].prepared = false;
            }
        }
    }

    m_hasBufferedVideoFrame = false;
    m_nextVideoPts = m_currentTime;

    // Fast-forward decode silently (no sws_scale / GPU upload) until reaching targetSec
    bool gotFrame = false;
    double targetTol = m_currentTime - 0.04;
    for (int step = 0; step < 300; ++step)
    {
        int ret = avcodec_receive_frame(codecCtx, frame);
        if (ret == 0)
        {
            gotFrame = true;
            double fPts = (frame->best_effort_timestamp != AV_NOPTS_VALUE)
                              ? (double)frame->best_effort_timestamp * m_videoTimeBase - m_videoStartPtsSec
                              : m_currentTime;
            if (fPts >= targetTol)
                break;
            continue;
        }
        else if (ret == AVERROR(EAGAIN))
        {
            if (av_read_frame(fmtCtx, pkt) >= 0)
            {
                if (pkt->stream_index == m_videoStreamIdx)
                    avcodec_send_packet(codecCtx, pkt);
                av_packet_unref(pkt);
            }
            else break;
        }
        else break;
    }

    if (gotFrame)
        UploadFrameToTexture(frame);

    m_lastClock = std::chrono::steady_clock::now();
    if (m_hWaveOut)
    {
        HWAVEOUT hWave = (HWAVEOUT)m_hWaveOut;
        if (m_isPlaying) waveOutRestart(hWave);
        else             waveOutPause(hWave);
    }
}

void InOverlayVideoPlayer::UploadFrameToTexture(void* avFramePtr)
{
    if (!avFramePtr || !m_texture || !m_context || !m_rgbFrame) return;
    AVFrame* srcFrame = (AVFrame*)avFramePtr;
    AVFrame* useFrame = srcFrame;

    if (srcFrame->format == AV_PIX_FMT_D3D11 && m_swFrame)
    {
        AVFrame* swFrame = (AVFrame*)m_swFrame;
        av_frame_unref(swFrame);
        if (av_hwframe_transfer_data(swFrame, srcFrame, 0) < 0)
            return;
        av_frame_copy_props(swFrame, srcFrame);
        useFrame = swFrame;
    }

    int pixFmt = useFrame->format;
    if (pixFmt < 0) return;

    if (!m_swsCtx || m_swsSrcPixFmt != pixFmt)
    {
        if (m_swsCtx) { sws_freeContext((SwsContext*)m_swsCtx); m_swsCtx = nullptr; }
        m_swsCtx = sws_getContext(m_width, m_height, (AVPixelFormat)pixFmt,
                                  m_width, m_height, AV_PIX_FMT_RGBA,
                                  SWS_BILINEAR, nullptr, nullptr, nullptr);
        if (!m_swsCtx) return;
        m_swsSrcPixFmt = pixFmt;
        ConfigureSwsColorSpace((SwsContext*)m_swsCtx, (AVCodecContext*)m_codecCtx);
    }

    AVFrame* rgbFrame = (AVFrame*)m_rgbFrame;
    sws_scale((SwsContext*)m_swsCtx, useFrame->data, useFrame->linesize, 0, m_height,
              rgbFrame->data, rgbFrame->linesize);

    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (SUCCEEDED(m_context->Map(m_texture, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped)))
    {
        uint8_t* dst = (uint8_t*)mapped.pData;
        uint8_t* src = rgbFrame->data[0];
        int rowBytes = m_width * 4;
        for (int y = 0; y < m_height; ++y)
            memcpy(dst + (size_t)y * mapped.RowPitch, src + (size_t)y * rgbFrame->linesize[0], rowBytes);
        m_context->Unmap(m_texture, 0);
    }
}

void InOverlayVideoPlayer::DecodeNextFrame()
{
    if (!m_isOpen || !m_fmtCtx || !m_codecCtx) return;

    AVFormatContext* fmtCtx = (AVFormatContext*)m_fmtCtx;
    AVCodecContext* codecCtx = (AVCodecContext*)m_codecCtx;
    AVFrame* frame = (AVFrame*)m_frame;
    AVPacket* pkt = (AVPacket*)m_pkt;

    bool gotFrame = false;
    for (int attempts = 0; attempts < 60; ++attempts)
    {
        int ret = avcodec_receive_frame(codecCtx, frame);
        if (ret == 0) { gotFrame = true; break; }
        else if (ret == AVERROR(EAGAIN))
        {
            if (av_read_frame(fmtCtx, pkt) >= 0)
            {
                if (pkt->stream_index == m_videoStreamIdx)
                    avcodec_send_packet(codecCtx, pkt);
                else
                    ProcessAudioPacket(pkt);
                av_packet_unref(pkt);
            }
            else break;
        }
        else break;
    }

    if (gotFrame)
        UploadFrameToTexture(frame);
}

void InOverlayVideoPlayer::Update()
{
    if (!m_isOpen || !m_isPlaying) return;

    m_currentTime = QueryPlaybackClock();
    if (m_currentTime >= m_duration)
    {
        m_currentTime = m_duration;
        Pause();
        return;
    }

    AVFormatContext* fmtCtx = (AVFormatContext*)m_fmtCtx;
    AVCodecContext* vCtx = (AVCodecContext*)m_codecCtx;
    AVPacket* pkt = (AVPacket*)m_pkt;
    AVFrame* bufferedFrame = (AVFrame*)m_bufferedFrame;

    int packetReads = 0;
    while (packetReads < 96)
    {
        if (m_hasBufferedVideoFrame && m_currentTime >= m_nextVideoPts)
        {
            UploadFrameToTexture(bufferedFrame);
            m_hasBufferedVideoFrame = false;
        }

        if (!m_hasBufferedVideoFrame)
        {
            int ret = avcodec_receive_frame(vCtx, bufferedFrame);
            if (ret == 0)
            {
                m_hasBufferedVideoFrame = true;
                if (bufferedFrame->best_effort_timestamp != AV_NOPTS_VALUE)
                    m_nextVideoPts = std::max(0.0, (double)bufferedFrame->best_effort_timestamp * m_videoTimeBase - m_videoStartPtsSec);
                else
                    m_nextVideoPts = m_currentTime + (1.0 / 60.0);

                if (m_nextVideoPts > m_currentTime)
                    break;
                continue;
            }
        }
        else
        {
            break;
        }

        if (av_read_frame(fmtCtx, pkt) < 0)
        {
            FlushMixedAudio(true);
            break;
        }
        packetReads++;

        if (pkt->stream_index == m_videoStreamIdx)
            avcodec_send_packet(vCtx, pkt);
        else
            ProcessAudioPacket(pkt);
        av_packet_unref(pkt);
    }
}

} // namespace ov
