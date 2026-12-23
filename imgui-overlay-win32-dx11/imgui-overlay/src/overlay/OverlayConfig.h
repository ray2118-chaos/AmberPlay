// ============================================================================
//  overlay/OverlayConfig.h — state surface of the overlay app
//  Mirrors the JS `state` object 1:1. Every field here is something a native
//  recorder backend can read/write to drive or observe the UI.
// ============================================================================
#pragma once
#include <ovui/Theme.h>
#include <string>
#include <vector>
#include <cstdint>

#define AMBERPLAY_VERSION "1.0.4"

namespace ov {

enum class View     { Main, Settings, General, Shortcuts, Recordings, Hud, Audio, Video, Image, Gallery };
enum class MicMode  { Ptt, AlwaysOn, Off };
enum class NotifIcon{ Record, Replay, Screenshot };
enum class NotifPhase{ Idle, Entering, Visible, Exiting };
enum class Quality  { Low, Medium, High, Custom };
enum class SegmentMode { Off, Time, Size };
enum class CaptureSourceType { Display = 0, Window = 1, DisplayWgc = 2 };
enum class RateControlMode   { VBR = 0, CBR = 1, CQP = 2 };
enum class ContainerType     { MP4 = 0, MKV = 1, MOV = 2, WebM = 3, MPEGTS = 4 };
enum class ColorRangeMode    { Limited = 0, Full = 1 };
enum class AudioCodecType    { AAC = 0, Opus = 1, FLAC = 2, MP3 = 3, PCM = 4 };
enum class ImageFormat       { PNG = 0, JPG = 1, BMP = 2 };
enum class TrackSourceType   { Desktop = 0, Microphone = 1, RunningApp = 2 };

struct AudioSourceOption
{
    TrackSourceType type = TrackSourceType::Desktop;
    std::string     id;          // WASAPI deviceId for Microphone, or exeName for RunningApp
    uint32_t        pid = 0;     // Current PID for RunningApp
    std::string     displayName; // Dropdown label: e.g. "System Audio (All Speakers)", "Mic: Realtek...", "App: Discord"
    std::string     shortLabel;  // Track label saved to MP4/MKV metadata
};

struct AudioTrackSlot
{
    int             sourceIdx = 0;
    TrackSourceType type = TrackSourceType::Desktop;
    char            id[256] = "";   // deviceId (Mic) or exeName (RunningApp)
    char            name[128] = "System Audio";
    uint32_t        pid = 0;
    int             volume = 100;   // 0..100
    bool            muted = false;
};

struct ImageConfig
{
    ImageFormat format = ImageFormat::PNG;
    int         jpgQuality = 90;
    bool        copyToClipboard = true;
    bool        captureCursor = true;
    bool        flashScreen = true;
    bool        showNotification = true;
    int         captureMode = 0; // 0 = Fullscreen, 1 = Region
};

struct GeneralPrefs
{
    bool startWithWindows = false;
    bool desktopCapture   = true;
    bool notifications    = true;
    bool captureCursor    = true;
    bool excludeOverlay   = true;
    bool gameSubfolders   = false;
};

struct VideoConfig
{
    CaptureSourceType captureSource = CaptureSourceType::Display;
    int            monitorIndex = -1; // -1 = Primary display, 0..N = specific display
    char           targetWindowName[128] = "";
    uint64_t       targetWindowHwnd = 0;
    Quality        preset        = Quality::High;
    const char*    resolution    = "1080p HD";     // select index 3
    int            resolutionIdx = 3;
    const char*    codec         = "HEVC";
    int            encoderBackend = 0; // 0 = Auto (Prefer dGPU/NVENC), 1 = AMD AMF, 2 = NVIDIA NVENC, 3 = Intel QSV
    RateControlMode rateControl  = RateControlMode::VBR;
    int            cqpQp         = 23;
    ContainerType  containerType = ContainerType::MP4;
    ColorRangeMode colorRange    = ColorRangeMode::Limited;
    int            fps           = 60;
    int            bitrateMbps   = 50;
    int            replayLengthMins = 5;
    SegmentMode    autoSegment   = SegmentMode::Off;
    int            segTimeValue  = 30;              // + unit idx (hrs/min/sec)
    int            segTimeUnit   = 1;
    int            segSizeValue  = 4;               // + unit idx (MB/GB)
    int            segSizeUnit   = 1;
};

struct HudConfig
{
    int  cornerIndex = 2;          // legacy / fallback (0 Off, 1 TL, 2 TR, 3 BL, 4 BR)
    int  posX        = 100;        // 0..100 horizontal position (%)
    int  posY        = 0;          // 0..100 vertical position (%)
    bool enabled     = true;       // show HUD on screen
    int  size        = 32;         // tile size 12..56 px (step 2)
    bool vertical    = true;
    bool showRec     = true;
    bool showReplay  = true;
    bool showMic     = true;
    bool showCam     = false;
};

struct GalleryItem
{
    uint64_t  id = 0;
    bool      isVideo = false;
    char      app[40] = "Desktop";
    char      title[96] = "";
    char      resolution[24] = "1920x1080";
    char      meta[80] = "";
    char      duration[16] = "";       // "02:14" or "IMG"
    int       durationSec = 0;
    char      size[20] = "";
    char      timestamp[24] = "Just now";
    std::string filePath;
};

struct Shortcut
{
    const char* bindId;
    char        combo[64];
};

// Notification timeline state (replicates the 2-stage CSS animation)
struct NotifState
{
    NotifPhase phase = NotifPhase::Idle;
    double  t0 = 0.0;                 // entry start
    bool    snapped = false;          // re-enqueued while running (snap-open)
    double  snapT = 0.0;
    float   snapFromRed = 0.0f, snapFromBlack = 0.0f;
    double  exitBlack = 0.0, exitRed = 0.0, idleAt = 0.0;
    char    text[160] = "";
    NotifIcon icon = NotifIcon::Record;
};

// Gallery media player modal state (state.mediaModal in the HTML)
struct MediaModalState
{
    bool     open = false;
    uint64_t activeItemId = 0;
    bool     isPlaying = false;
    double   currentSec = 0.0;
    double   totalSec = 15.0;
    int      volume = 100;
    bool     isMuted = false;
};

} // namespace ov
