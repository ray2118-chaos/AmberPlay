// ============================================================================
//  overlay/OverlayApp.h — "Red Edition" in-game overlay (Dear ImGui port)
//
//  MODULE LAYOUT
//    src/ovui/     reusable UI toolkit (theme / fonts / widgets / icons)
//    src/overlay/  this app: state machine + views, composed from ovui
//    src/main_win32_dx11.cpp  platform bootstrap (swap for your own host)
//
//  EMBEDDING IT IN A RECORDER
//    1. Implement ov::IOverlayHost to receive every command the UI issues
//       (1:1 with window.NativeBridge.send(...) in the reference HTML).
//    2. Drive the UI from your capture thread through the public mutators
//       (Notify / SetRecording / SetInstantReplay / AddGalleryClip ...),
//       1:1 with window.OverlayAPI.* in the reference HTML.
//    3. Call Init() once, then Render(nowSeconds) once per frame.
// ============================================================================
#pragma once
#include <ovui/ovui.h>
#include "OverlayConfig.h"
#include <string>
#include <vector>
#include <mutex>
#include <atomic>

namespace ov {

enum SelectId
{
    SEL_NONE = 0,
    SEL_THEME = 1, SEL_HUDALIGN, SEL_PRESET,
    SEL_RES, SEL_CODEC, SEL_FPS, SEL_SEGTIME_UNIT, SEL_SEGSIZE_UNIT,
    SEL_CAPSOURCE, SEL_MONITOR, SEL_WINDOWTARGET, SEL_ENCODER, SEL_RATECONTROL,
    SEL_CONTAINER, SEL_COLORRANGE, SEL_AUDIOCODEC,
    SEL_IMGFORMAT, SEL_IMGCAPMODE, SEL_AUTOSEGMENT,
    SEL_TRACKSRC1, SEL_TRACKSRC2, SEL_TRACKSRC3, SEL_TRACKSRC4, SEL_TRACKSRC5, SEL_TRACKSRC6
};

// ---------------------------------------------------------------------------
// IOverlayHost — UI -> backend command interface.
// Every method maps 1:1 to a window.NativeBridge.send(action, payload) call
// in the reference HTML. All methods are no-ops so the UI also runs standalone.
// ---------------------------------------------------------------------------
struct IOverlayHost
{
    virtual ~IOverlayHost() = default;

    // -- general -------------------------------------------------------------
    virtual void SetTheme(const char* themeKey, const char* hex) { (void)themeKey; (void)hex; }
    virtual void SetGeneralPref(const char* key, bool value)     { (void)key; (void)value; }

    // -- audio ---------------------------------------------------------------
    virtual void SetAudioConfig(const char* key, const char* value) { (void)key; (void)value; } // micMode / audioCodec
    virtual void SetTrackState(int trackIdx, int vol, bool muted)   { (void)trackIdx; (void)vol; (void)muted; }
    virtual void RefreshAudioSources()                              {}

    // -- video / hud / shortcuts ----------------------------------------------
    virtual void SetVideoConfig(const VideoConfig& cfg)          { (void)cfg; }
    virtual void SetImageConfig(const ImageConfig& cfg)          { (void)cfg; }
    virtual void SetHudConfig(const HudConfig& cfg)              { (void)cfg; }
    virtual void SetShortcut(const char* id, const char* combo)  { (void)id; (void)combo; }
    virtual void ResetShortcuts()                                {}

    // -- capture flow ----------------------------------------------------------
    virtual void ToggleRecording(bool active)                    { (void)active; }
    virtual void TogglePauseRecording(bool paused)               { (void)paused; }
    virtual void ToggleInstantReplay(bool active, int lengthMinutes) { (void)active; (void)lengthMinutes; }
    virtual void SaveInstantReplay(int durationMinutes)          { (void)durationMinutes; }
    virtual void CaptureScreenshot()                             {}
    virtual void CaptureRegionScreenshot(int x, int y, int w, int h) { (void)x; (void)y; (void)w; (void)h; }
    virtual void SetCameraState(bool on)                         { (void)on; }
    virtual void BrowseFolder(const char* folderType)            { (void)folderType; }

    // -- gallery / media player -------------------------------------------------
    virtual void OpenMediaModal(uint64_t itemId)                 { (void)itemId; }
    virtual void SetPlayerVolume(int volume)                     { (void)volume; }
    virtual void OpenFileLocation(uint64_t itemId)               { (void)itemId; }
    virtual void DeleteGalleryItem(uint64_t itemId)              { (void)itemId; }
    virtual void RefreshWindowList()                             {}
    virtual void RefreshMonitorList()                            {}
    virtual void CheckForUpdates()                               {}
    virtual void OpenReleasesPage()                              {}
};

struct WindowEntry
{
    uint64_t hwnd = 0;
    std::string title;
};

struct MonitorEntry
{
    int index = -1; // -1 = Primary, 0..N = specific display
    std::string label;
};

// ---------------------------------------------------------------------------
// OverlayApp
// ---------------------------------------------------------------------------
class OverlayApp
{
public:
    // ---- lifecycle -----------------------------------------------------------
    // uiScale: DPI scale (1.0 = exact CSS px). host: optional command sink.
    // fontDir: directory with the Inter/RobotoMono ttf files (may be null if
    //          LoadOverlayFonts was already called).
    void Init(float uiScale, IOverlayHost* host = nullptr, const char* fontDir = nullptr);
    void UpdateScale(float uiScale);
    void Render(float timeSeconds);              // once per frame, fullscreen viewport

    // ---- backend -> UI API (window.OverlayAPI.* in the HTML) -------------------
    void Notify(const char* message, NotifIcon icon = NotifIcon::Record);   // OverlayAPI.notify
    void SetRecording(bool on, double seconds = 0.0);                       // OverlayAPI.updateState
    void SetPaused(bool paused);
    void SetRecordingTime(double seconds);                                  // OverlayAPI.setRecordingTime
    void SetInstantReplay(bool on);
    void RequestInstantReplay(bool on);
    void SetMicMode(MicMode mode);
    void SetSystemSoundOnly(bool only);
    void SetCamera(bool on, bool notifyHost = true);
    void SetCameraPreviewTexture(void* srv, int w, int h);
    void ApplyTheme(ThemeId t);                                             // OverlayAPI.updateState
    void AddGalleryClip(const GalleryItem& clip);                           // OverlayAPI.addGalleryClip
    void TriggerScreenshot();                                               // card / Alt+F1
    void ResetShortcutsToDefaults();
    void ScanGalleryDirectory(const char* dirPath = nullptr);
    void InitDefaultPaths();
    void SetAudioSourceList(const std::vector<AudioSourceOption>& sources);
    void RefreshAudioSources();
    void SetWindowList(const std::vector<WindowEntry>& windows);
    void RefreshWindowList();
    void SetMonitorList(const std::vector<MonitorEntry>& monitors);
    void RefreshMonitorList();
    void SetUpdateCheckResult(bool available, const std::string& latestTag, const std::string& statusMsg);
    void PostNotifyFromWorker(const char* message, NotifIcon icon = NotifIcon::Record);
    void PostGalleryScanFromWorker();
    bool HasPendingWorkerItems() { std::lock_guard<std::mutex> lock(pendingMutex); return !pendingNotifs.empty() || pendingGalleryScan || pendingUpdateResult; }
    void SaveConfig();
    void LoadConfig();

    bool ConsumeRestoreWindowedRequest()   { bool v = restoreWindowedReq; restoreWindowedReq = false; return v; }

    // ---- state exposed for tooling/tests (mirrors the JS `state` object) ----
    View  view = View::Main;
    bool  overlayVisible = true;
    bool  simulateGameBackdrop = false;

    ThemeId      theme = ThemeId::Red;
    GeneralPrefs generalPrefs;
    bool   isRecording = false;
    bool   isPaused = false;
    double recordingSeconds = 0.0;
    bool   isInstantReplay = false;
    MicMode micMode = MicMode::Ptt;
    MicMode lastActiveMicMode = MicMode::Ptt;
    bool   pttActive = false;
    bool   cameraOn = false;
    void*  cameraSrv = nullptr;
    int    cameraW = 0, cameraH = 0;
    bool   systemSoundOnly = false;
    AudioCodecType audioCodec = AudioCodecType::AAC;
    std::vector<AudioSourceOption> audioSourceList;
    std::vector<SelectOption>      audioSourceSelectOpts;
    std::vector<AudioTrackSlot>    audioTracks;
    static constexpr int kMaxAudioTracks = 6;

    std::vector<WindowEntry> windowList;
    std::vector<std::string> windowNames;
    std::vector<SelectOption> windowOptions;
    int    windowSelectIdx = 0;

    std::vector<MonitorEntry> monitorList;
    std::vector<SelectOption> monitorOptions;
    int    monitorSelectIdx = 0;

    // Update checker state (General -> About & Updates)
    std::string updateStatusText;
    std::string latestReleaseTag;
    bool   updateCheckInProgress = false;
    bool   updateAvailable = false;

    VideoConfig videoConfig;
    ImageConfig imageConfig;
    HudConfig   hudConfig;
    bool regionSniperActive = false;
    ImVec2 regionStart = ImVec2(0, 0);
    ImVec2 regionCurrent = ImVec2(0, 0);
    bool regionDragging = false;
    void StartRegionSniper();
    void RenderRegionSniper(ImVec2 ws);
    void SubImage(float contentW);
    int    galleryFilter = 0;             // 0 all / 1 video / 2 screenshot
    std::vector<GalleryItem> galleryItems;
    MediaModalState mediaModal;
    NotifState notif;

    // shortcuts (order matches the Shortcuts sub-view)
    int activeKeybind = -1;
    bool keybindTouched = false;
    char keybindPrevious[48] = "";
    Shortcut shortcuts[7] = {
        {"overlay",      "Alt+Z"},
        {"ptt",          "`"},
        {"mic",          "Ctrl+Alt+M"},
        {"screenshot",   "Alt+F1"},
        {"recordToggle", "Alt+F9"},
        {"replayToggle", "Alt+Shift+F10"},
        {"replaySave",   "Alt+F10"},
    };

    // recordings view text fields
    char tempPath[256]  = "";
    char videoPath[256] = "";

    double time = 0.0;

private:
    double time_internal = 0.0;
    double lastGalleryCheckTime = 0.0;
    IOverlayHost* host = nullptr;
    struct PendingNotif { std::string msg; NotifIcon icon; };
    std::mutex pendingMutex;
    std::vector<PendingNotif> pendingNotifs;
    bool pendingGalleryScan = false;
    bool pendingUpdateResult = false;
    bool pendingUpdateAvailable = false;
    std::string pendingUpdateTag;
    std::string pendingUpdateMsg;

public:
    // ---- UI transient state (public for tooling/tests) ----
    float  scale = 1.0f;
    Palette pal;
    bool   micDropdownOpen = false, camDropdownOpen = false;
    bool   replaySubmenuOpen = false, recordSubmenuOpen = false;
    double screenshotFlashT = 0.0;        // 0.85s accent flash
    bool   restoreWindowedReq = false;
    int    focusRequest = 0;              // 1 temp path, 2 video path
    int    openSelect = 0;                // SelectId::X currently open, 0 none
    int    selectGuard = 0;               // suppress reopen after outside-close
    char   segTimeBuf[16] = "30";
    char   segSizeBuf[16] = "4";
    char   diskLabel[32] = "1.88 GB";
    char   replayLenLabel[32] = "5.0 minutes";

    // select popup (single shared popup plane, like the old port)
    SelectPopupState selPopup;

    // recorded screen-space rects for popup placement
    ImVec2 micBtnMin, micBtnMax, camBtnMin, camBtnMax;
    ImVec2 micDropMin, micDropMax, camDropMin, camDropMax;
    ImVec2 cardMin[3], cardMax[3];
    ImVec2 subMin[2], subMax[2];       // card submenus (0 = replay, 1 = record)

    // ---- helpers ----
    float   S(float px) const { return px * scale; }
    bool    Locked() const { return isRecording || isInstantReplay; }
    void    SwitchView(View v);
    void    HandleBack();
    void    CloseDropdowns()  { micDropdownOpen = camDropdownOpen = false; }
    void    CloseCardSubmenus(){ replaySubmenuOpen = recordSubmenuOpen = false; }
    void    EnqueueNotification(const char* msg, NotifIcon icon);
    void    ComputeNotifOffsets(float* redOut, float* blackOut);
    void    RecalcDiskSpace();
    void    FormatHHMMSS(int totalSec, char* out, int outSize) const;
    void    FormatClipTitle(char* out, int outSize, const char* ext);   // "Desktop YYYY.MM.DD - HH.MM.SS.ext"
    void    HandleHotkeys();
    void    SyncCardSubmenuLabels();
    static void LocalTimeHMS(int* h, int* m, int* s);
    uint64_t NewItemId() const;

    // ---- rendering ----
    void RenderBackground(ImVec2 ws);
    void RenderNotification(ImVec2 ws);
    void RenderHudWidget(ImVec2 ws);
    void RenderCameraPreview(ImVec2 ws);
    void RenderMainView(ImVec2 ws);
    void RenderModalView(ImVec2 ws);
    void RenderSelectPopups(ImVec2 ws);

    // main view pieces
    void CardSubmenuInstantReplay(ImVec2 pos, float w);
    void CardSubmenuRecord(ImVec2 pos, float w);
    void MicDropdown(ImVec2 btnMin, ImVec2 btnMax);
    void CamDropdown(ImVec2 btnMin, ImVec2 btnMax);

    // modal sub-views (rendered inside the center panel child)
    void SubSettingsHome(float contentW);
    void SubGeneral(float contentW);
    void SubShortcuts(float contentW);
    void SubRecordings(float contentW);
    void SubHud(float contentW);
    void SubAudio(float contentW);
    void SubVideo(float contentW);
    void SubGallery(float contentW);
    void RenderMediaModal(ImVec2 ws);

    // shared pieces
    void HudTiles(ImDrawList* dl, ImVec2 stackMin, int tileSizePx, bool vertical,
                  float gapPx, bool forPreview);
    ImVec2 HudStackSize(int tileSizePx, bool vertical, float gapPx) const;
    void   WarningRow(ImDrawList* dl, ImVec2 pos, float iconSize, const char* text, float textPx, float maxW);
    void   WordWrap(ImDrawList* dl, ImVec2 pos, float maxW, const char* text, float px, ImU32 col, int maxLines);
};

// HUD corner table (hudCornerMap in the HTML)
struct HudCorner { const char* name; bool off; int x, y; };
const HudCorner& HudCornerInfo(int idx);

} // namespace ov
