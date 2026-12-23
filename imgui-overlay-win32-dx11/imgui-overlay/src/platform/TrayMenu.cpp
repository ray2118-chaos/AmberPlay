// ============================================================================
//  platform/TrayMenu.cpp — dark-theme owner-drawn system tray icon & menu
// ============================================================================
#include "PlatformCommon.h"
#include <deque>
#include <algorithm>
#include <cstdio>

struct DarkMenuItem {
    std::wstring text;
    bool isSeparator = false;
};

static HICON g_hIconApp = nullptr;
static HICON g_hIconTrayIdle = nullptr;
static HICON g_hIconTrayRec = nullptr;
static HICON g_hIconTrayPause = nullptr;
static NOTIFYICONDATAW g_nid = { sizeof(g_nid) };
static bool g_trayAdded = false;
static TrayState g_currentTrayState = TrayState::Idle;
static UINT g_uTaskbarRestartMsg = 0;
static std::deque<DarkMenuItem> g_darkMenuItems; // stable pointers for HMENU itemData
static HFONT g_hTrayFont = nullptr;

static constexpr COLORREF WinRgb(BYTE r, BYTE g, BYTE b)
{
    return ((COLORREF)(((BYTE)(r) | ((WORD)((BYTE)(g)) << 8)) | (((DWORD)(BYTE)(b)) << 16)));
}

static void EnableWindowsDarkMenus()
{
    static bool s_initialized = false;
    static HMODULE s_hUx = nullptr;
    using SetPreferredAppModeFn = int (WINAPI*)(int);
    using FlushMenuThemesFn = void (WINAPI*)();
    static SetPreferredAppModeFn s_setMode = nullptr;
    static FlushMenuThemesFn s_flushThemes = nullptr;

    if (!s_initialized)
    {
        s_initialized = true;
        s_hUx = LoadLibraryW(L"uxtheme.dll");
        if (s_hUx)
        {
            s_setMode = (SetPreferredAppModeFn)GetProcAddress(s_hUx, MAKEINTRESOURCEA(135));
            s_flushThemes = (FlushMenuThemesFn)GetProcAddress(s_hUx, MAKEINTRESOURCEA(136));
        }
    }
    if (s_setMode) s_setMode(2); // ForceDark
    if (s_flushThemes) s_flushThemes();
}

UINT GetTaskbarRestartMessage()
{
    return g_uTaskbarRestartMsg;
}

void ReaddTrayOnTaskbarRestart()
{
    if (g_trayAdded)
        Shell_NotifyIconW(NIM_ADD, &g_nid);
}

void InitTray(HWND hWnd, HINSTANCE hInstance)
{
    if (g_uTaskbarRestartMsg == 0)
        g_uTaskbarRestartMsg = RegisterWindowMessageW(L"TaskbarCreated");

    int cxSm = GetSystemMetrics(SM_CXSMICON);
    int cySm = GetSystemMetrics(SM_CYSMICON);
    if (!g_hIconApp)
        g_hIconApp = (HICON)LoadImageW(hInstance, MAKEINTRESOURCEW(IDI_AMBERPLAY_APP), IMAGE_ICON, 0, 0, LR_DEFAULTSIZE | LR_SHARED);
    if (!g_hIconTrayIdle)
        g_hIconTrayIdle = (HICON)LoadImageW(hInstance, MAKEINTRESOURCEW(IDI_AMBERPLAY_IDLE), IMAGE_ICON, cxSm, cySm, 0);
    if (!g_hIconTrayRec)
        g_hIconTrayRec = (HICON)LoadImageW(hInstance, MAKEINTRESOURCEW(IDI_AMBERPLAY_REC), IMAGE_ICON, cxSm, cySm, 0);
    if (!g_hIconTrayPause)
        g_hIconTrayPause = (HICON)LoadImageW(hInstance, MAKEINTRESOURCEW(IDI_AMBERPLAY_PAUSE), IMAGE_ICON, cxSm, cySm, 0);

    if (!g_hIconTrayIdle) g_hIconTrayIdle = g_hIconApp ? g_hIconApp : LoadIcon(nullptr, IDI_APPLICATION);
    if (!g_hIconTrayRec)  g_hIconTrayRec  = g_hIconTrayIdle;
    if (!g_hIconTrayPause) g_hIconTrayPause = g_hIconTrayIdle;

    ZeroMemory(&g_nid, sizeof(g_nid));
    g_nid.cbSize = sizeof(NOTIFYICONDATAW);
    g_nid.hWnd = hWnd;
    g_nid.uID = TRAY_UID;
    g_nid.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    g_nid.uCallbackMessage = WM_TRAYICON;
    g_nid.hIcon = g_hIconTrayIdle;
    wcsncpy_s(g_nid.szTip, L"AmberPlay (Alt+Z)", _TRUNCATE);

    if (Shell_NotifyIconW(NIM_ADD, &g_nid))
        g_trayAdded = true;
}

void UpdateTrayState(HWND /*hWnd*/, TrayState state, const wchar_t* tipText)
{
    if (!g_trayAdded) return;

    bool needUpdate = false;
    UINT uFlags = 0;

    if (state != g_currentTrayState)
    {
        g_currentTrayState = state;
        HICON hNewIcon = g_hIconTrayIdle;
        if (state == TrayState::Recording)   hNewIcon = g_hIconTrayRec;
        else if (state == TrayState::Paused) hNewIcon = g_hIconTrayPause;

        g_nid.hIcon = hNewIcon;
        uFlags |= NIF_ICON;
        needUpdate = true;
    }

    if (tipText && wcscmp(g_nid.szTip, tipText) != 0)
    {
        wcsncpy_s(g_nid.szTip, tipText, _TRUNCATE);
        uFlags |= NIF_TIP;
        needUpdate = true;
    }

    if (needUpdate)
    {
        g_nid.uFlags = uFlags;
        Shell_NotifyIconW(NIM_MODIFY, &g_nid);
    }
}

void ShowTrayMenu(HWND hWnd, const TrayContext& ctx)
{
    EnableWindowsDarkMenus();
    HMENU hMenu = CreatePopupMenu();
    if (!hMenu) return;

    if (!g_hTrayFont)
    {
        g_hTrayFont = CreateFontW(-15, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                                  DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                  CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
    }

    g_darkMenuItems.clear();
    auto addItem = [&](UINT id, const std::wstring& label) {
        g_darkMenuItems.push_back({ label, false });
        AppendMenuW(hMenu, MF_OWNERDRAW, id, (LPCWSTR)&g_darkMenuItems.back());
    };
    auto addSep = [&]() {
        g_darkMenuItems.push_back({ L"", true });
        AppendMenuW(hMenu, MF_OWNERDRAW | MF_SEPARATOR, 0, (LPCWSTR)&g_darkMenuItems.back());
    };

    addItem(IDM_TRAY_TOGGLE_OVERLAY, ctx.overlayVisible ? L"Hide Overlay (Alt+Z)" : L"Show Overlay (Alt+Z)");
    addSep();

    if (ctx.isRecording)
    {
        int m = (int)(ctx.durationSec / 60.0);
        int s = (int)(ctx.durationSec) % 60;
        wchar_t recBuf[64];
        swprintf_s(recBuf, ctx.isPaused ? L"Stop Recording (Paused %02d:%02d)" : L"Stop Recording (%02d:%02d)", m, s);
        addItem(IDM_TRAY_START_STOP_REC, recBuf);
        addItem(IDM_TRAY_PAUSE_RESUME, ctx.isPaused ? L"Resume Recording" : L"Pause Recording");
    }
    else
    {
        addItem(IDM_TRAY_START_STOP_REC, L"Start Recording (Alt+F9)");
    }

    addItem(IDM_TRAY_SAVE_REPLAY, L"Save Instant Replay (Alt+F10)");
    addItem(IDM_TRAY_SCREENSHOT, L"Capture Screenshot (Alt+F1)");
    addSep();

    addItem(IDM_TRAY_GALLERY, L"Gallery");
    addItem(IDM_TRAY_SETTINGS, L"Settings");
    addSep();

    addItem(IDM_TRAY_EXIT, L"Exit AmberPlay");

    MENUINFO mi{};
    mi.cbSize = sizeof(mi);
    mi.fMask = MIM_BACKGROUND;
    HBRUSH hBg = CreateSolidBrush(WinRgb(22, 26, 29));
    mi.hbrBack = hBg;
    SetMenuInfo(hMenu, &mi);

    POINT pt;
    GetCursorPos(&pt);
    SetForegroundWindow(hWnd);
    TrackPopupMenuEx(hMenu, TPM_RIGHTBUTTON | TPM_BOTTOMALIGN, pt.x, pt.y, hWnd, nullptr);
    PostMessage(hWnd, WM_NULL, 0, 0);
    DestroyMenu(hMenu);
    DeleteObject(hBg);
}

bool HandleTrayMeasureItem(HWND hWnd, LPMEASUREITEMSTRUCT lpmis)
{
    if (!lpmis || lpmis->CtlType != ODT_MENU || !lpmis->itemData)
        return false;

    const DarkMenuItem* item = (const DarkMenuItem*)lpmis->itemData;
    if (item->isSeparator)
    {
        lpmis->itemWidth = 220;
        lpmis->itemHeight = 9;
    }
    else
    {
        HDC hdc = GetDC(hWnd);
        HFONT oldFont = g_hTrayFont ? (HFONT)SelectObject(hdc, g_hTrayFont) : nullptr;
        SIZE sz{};
        GetTextExtentPoint32W(hdc, item->text.c_str(), (int)item->text.size(), &sz);
        if (oldFont) SelectObject(hdc, oldFont);
        ReleaseDC(hWnd, hdc);
        lpmis->itemWidth = (UINT)std::max<LONG>(220, sz.cx + 36);
        lpmis->itemHeight = 30;
    }
    return true;
}

bool HandleTrayDrawItem(LPDRAWITEMSTRUCT lpdis, int themeIdx)
{
    if (!lpdis || lpdis->CtlType != ODT_MENU || !lpdis->itemData)
        return false;

    const DarkMenuItem* item = (const DarkMenuItem*)lpdis->itemData;
    HDC hdc = lpdis->hDC;
    RECT rc = lpdis->rcItem;

    HBRUSH bg = CreateSolidBrush(WinRgb(22, 26, 29));
    FillRect(hdc, &rc, bg);
    DeleteObject(bg);

    if (item->isSeparator)
    {
        int midY = (rc.top + rc.bottom) / 2;
        RECT lineRc = { rc.left + 10, midY, rc.right - 10, midY + 1 };
        HBRUSH sep = CreateSolidBrush(WinRgb(48, 54, 60));
        FillRect(hdc, &lineRc, sep);
        DeleteObject(sep);
    }
    else
    {
        bool selected = (lpdis->itemState & ODS_SELECTED) != 0;
        if (selected)
        {
            COLORREF accent = WinRgb(229, 37, 33); // Red
            if (themeIdx == 1)      accent = WinRgb(37, 130, 235); // Blue
            else if (themeIdx == 2) accent = WinRgb(118, 185, 0);  // Green
            RECT hl = { rc.left + 4, rc.top + 2, rc.right - 4, rc.bottom - 2 };
            HBRUSH hb = CreateSolidBrush(accent);
            FillRect(hdc, &hl, hb);
            DeleteObject(hb);
        }

        SetBkMode(hdc, TRANSPARENT);
        SetTextColor(hdc, selected ? WinRgb(255, 255, 255) : WinRgb(225, 228, 232));
        HFONT oldFont = g_hTrayFont ? (HFONT)SelectObject(hdc, g_hTrayFont) : nullptr;
        RECT txtRc = { rc.left + 16, rc.top, rc.right - 12, rc.bottom };
        DrawTextW(hdc, item->text.c_str(), -1, &txtRc, DT_SINGLELINE | DT_VCENTER | DT_LEFT);
        if (oldFont) SelectObject(hdc, oldFont);
    }
    return true;
}

void RemoveTray()
{
    if (g_trayAdded)
    {
        Shell_NotifyIconW(NIM_DELETE, &g_nid);
        g_trayAdded = false;
    }
    if (g_hIconTrayIdle && g_hIconTrayIdle != g_hIconApp) { DestroyIcon(g_hIconTrayIdle); g_hIconTrayIdle = nullptr; }
    if (g_hIconTrayRec && g_hIconTrayRec != g_hIconApp)   { DestroyIcon(g_hIconTrayRec); g_hIconTrayRec = nullptr; }
    if (g_hIconTrayPause && g_hIconTrayPause != g_hIconApp) { DestroyIcon(g_hIconTrayPause); g_hIconTrayPause = nullptr; }
    if (g_hIconApp)  { DestroyIcon(g_hIconApp); g_hIconApp = nullptr; }
    if (g_hTrayFont) { DeleteObject(g_hTrayFont); g_hTrayFont = nullptr; }
}
