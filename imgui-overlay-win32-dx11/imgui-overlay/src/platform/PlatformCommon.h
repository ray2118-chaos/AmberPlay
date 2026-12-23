// ============================================================================
//  platform/PlatformCommon.h — shared Win32 constants & helpers for AmberPlay
// ============================================================================
#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shellapi.h>
#include <string>

#define HOTKEY_ID_TOGGLE_OVERLAY    1001 // Alt+Z
#define HOTKEY_ID_RECORD_TOGGLE     1002 // Alt+F9
#define HOTKEY_ID_REPLAY_SAVE       1003 // Alt+F10
#define HOTKEY_ID_REPLAY_TOGGLE     1004 // Alt+Shift+F10
#define HOTKEY_ID_SCREENSHOT        1005 // Alt+F1
#define HOTKEY_ID_MIC_TOGGLE        1006 // Ctrl+Alt+M

#define IDI_AMBERPLAY_APP           101
#define IDI_AMBERPLAY_IDLE          102
#define IDI_AMBERPLAY_REC           103
#define IDI_AMBERPLAY_PAUSE         104

#define WM_TRAYICON                 (WM_USER + 101)
#define TRAY_UID                    1001

#define IDM_TRAY_TOGGLE_OVERLAY     2001
#define IDM_TRAY_START_STOP_REC     2002
#define IDM_TRAY_PAUSE_RESUME       2008
#define IDM_TRAY_SAVE_REPLAY        2003
#define IDM_TRAY_SCREENSHOT         2004
#define IDM_TRAY_GALLERY            2005
#define IDM_TRAY_SETTINGS           2006
#define IDM_TRAY_EXIT               2007

namespace ov { class OverlayApp; }

enum class TrayState {
    Idle,
    Recording,
    Paused
};

// Hotkeys.cpp
bool RegisterAppHotkeys(HWND hWnd);
void UnregisterAppHotkeys(HWND hWnd);
UINT ParseComboToVk(const char* combo, UINT* outMod, bool includeMouse);
bool IsPttComboHeldDown(const char* combo);

// TrayMenu.cpp
struct TrayContext {
    bool isRecording = false;
    bool isPaused = false;
    double durationSec = 0.0;
    bool overlayVisible = false;
    int themeIdx = 0; // 0 Red, 1 Blue, 2 Green
};
void InitTray(HWND hWnd, HINSTANCE hInstance);
void UpdateTrayState(HWND hWnd, TrayState state, const wchar_t* tipText);
void ShowTrayMenu(HWND hWnd, const TrayContext& ctx);
void RemoveTray();
void ReaddTrayOnTaskbarRestart();
UINT GetTaskbarRestartMessage();
bool HandleTrayMeasureItem(HWND hWnd, LPMEASUREITEMSTRUCT lpmis);
bool HandleTrayDrawItem(LPDRAWITEMSTRUCT lpdis, int themeIdx);

// UpdateChecker.cpp
void CheckForAmberPlayUpdatesAsync(HWND notifyHwnd, ov::OverlayApp* app, const char* currentVersion);
void OpenAmberPlayReleasesPage();
