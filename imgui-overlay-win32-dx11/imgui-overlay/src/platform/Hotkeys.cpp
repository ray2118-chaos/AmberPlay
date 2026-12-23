// ============================================================================
//  platform/Hotkeys.cpp — global hotkey registration & combo parsing
// ============================================================================
#include "PlatformCommon.h"
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <cctype>

bool RegisterAppHotkeys(HWND hWnd)
{
    struct HotkeyDef {
        int id;
        UINT mod;
        UINT vk;
        const char* name;
    };
    HotkeyDef defs[] = {
        { HOTKEY_ID_TOGGLE_OVERLAY, MOD_ALT | MOD_NOREPEAT, 'Z', "Alt+Z (Toggle Overlay)" },
        { HOTKEY_ID_RECORD_TOGGLE,  MOD_ALT | MOD_NOREPEAT, VK_F9, "Alt+F9 (Toggle Recording)" },
        { HOTKEY_ID_REPLAY_SAVE,    MOD_ALT | MOD_NOREPEAT, VK_F10, "Alt+F10 (Save Instant Replay)" },
        { HOTKEY_ID_REPLAY_TOGGLE,  MOD_ALT | MOD_SHIFT | MOD_NOREPEAT, VK_F10, "Alt+Shift+F10 (Toggle Instant Replay)" },
        { HOTKEY_ID_SCREENSHOT,     MOD_ALT | MOD_NOREPEAT, VK_F1, "Alt+F1 (Capture Screenshot)" },
        { HOTKEY_ID_MIC_TOGGLE,     MOD_CONTROL | MOD_ALT | MOD_NOREPEAT, 'M', "Ctrl+Alt+M (Toggle Microphone)" },
    };

    bool allOk = true;
    for (const auto& h : defs)
    {
        if (RegisterHotKey(hWnd, h.id, h.mod, h.vk))
        {
            printf("[Hotkeys] Registered global hotkey: %s\n", h.name);
        }
        else
        {
            DWORD err = GetLastError();
            printf("[Hotkeys] Note: Could not register %s (Error code: %lu)\n", h.name, err);
            allOk = false;
        }
    }
    return allOk;
}

void UnregisterAppHotkeys(HWND hWnd)
{
    UnregisterHotKey(hWnd, HOTKEY_ID_TOGGLE_OVERLAY);
    UnregisterHotKey(hWnd, HOTKEY_ID_RECORD_TOGGLE);
    UnregisterHotKey(hWnd, HOTKEY_ID_REPLAY_SAVE);
    UnregisterHotKey(hWnd, HOTKEY_ID_REPLAY_TOGGLE);
    UnregisterHotKey(hWnd, HOTKEY_ID_SCREENSHOT);
    UnregisterHotKey(hWnd, HOTKEY_ID_MIC_TOGGLE);
}

UINT ParseComboToVk(const char* combo, UINT* outMod, bool includeMouse)
{
    if (outMod) *outMod = 0;
    if (!combo || !combo[0]) return 0;

    UINT mod = 0;
    if (strstr(combo, "Ctrl"))  mod |= MOD_CONTROL;
    if (strstr(combo, "Alt"))   mod |= MOD_ALT;
    if (strstr(combo, "Shift")) mod |= MOD_SHIFT;
    if (outMod) *outMod = mod;

    const char* pKey = combo;
    const char* lastPlus = strrchr(combo, '+');
    if (lastPlus) pKey = lastPlus + 1;

    if (pKey[0] == 'F' && pKey[1] >= '1' && pKey[1] <= '9')
    {
        int fNum = atoi(pKey + 1);
        if (fNum >= 1 && fNum <= 12) return (UINT)(VK_F1 + (fNum - 1));
    }
    if (strlen(pKey) == 1)
    {
        char c = (char)toupper((unsigned char)pKey[0]);
        if (c >= 'A' && c <= 'Z') return (UINT)c;
        if (c >= '0' && c <= '9') return (UINT)c;
        switch (c)
        {
        case '`':
        case '~':  return VK_OEM_3;
        case '-':  return VK_OEM_MINUS;
        case '=':  return VK_OEM_PLUS;
        case ',':  return VK_OEM_COMMA;
        case '.':  return VK_OEM_PERIOD;
        case '/':  return VK_OEM_2;
        case ';':  return VK_OEM_1;
        case '\'': return VK_OEM_7;
        case '[':  return VK_OEM_4;
        case ']':  return VK_OEM_6;
        case '\\': return VK_OEM_5;
        default:   break;
        }
    }
    if (_stricmp(pKey, "Space") == 0)                                     return VK_SPACE;
    if (_stricmp(pKey, "Tab") == 0)                                       return VK_TAB;
    if (_stricmp(pKey, "Enter") == 0)                                     return VK_RETURN;
    if (_stricmp(pKey, "Backspace") == 0)                                 return VK_BACK;
    if (_stricmp(pKey, "Caps") == 0 || _stricmp(pKey, "CapsLock") == 0)   return VK_CAPITAL;
    if (_stricmp(pKey, "Insert") == 0 || _stricmp(pKey, "Ins") == 0)      return VK_INSERT;
    if (_stricmp(pKey, "Delete") == 0 || _stricmp(pKey, "Del") == 0)      return VK_DELETE;
    if (_stricmp(pKey, "Home") == 0)                                      return VK_HOME;
    if (_stricmp(pKey, "End") == 0)                                       return VK_END;
    if (_stricmp(pKey, "PageUp") == 0 || _stricmp(pKey, "PgUp") == 0)     return VK_PRIOR;
    if (_stricmp(pKey, "PageDown") == 0 || _stricmp(pKey, "PgDn") == 0)   return VK_NEXT;
    if (_stricmp(pKey, "Up") == 0)                                        return VK_UP;
    if (_stricmp(pKey, "Down") == 0)                                      return VK_DOWN;
    if (_stricmp(pKey, "Left") == 0)                                      return VK_LEFT;
    if (_stricmp(pKey, "Right") == 0)                                     return VK_RIGHT;
    if (includeMouse)
    {
        if (_stricmp(pKey, "Mouse3") == 0) return VK_MBUTTON;
        if (_stricmp(pKey, "Mouse4") == 0) return VK_XBUTTON1;
        if (_stricmp(pKey, "Mouse5") == 0) return VK_XBUTTON2;
    }
    return 0;
}

bool IsPttComboHeldDown(const char* combo)
{
    UINT mod = 0;
    UINT vk = ParseComboToVk(combo, &mod, true);
    if (vk == 0) return false;
    if ((mod & MOD_CONTROL) && !(GetAsyncKeyState(VK_CONTROL) & 0x8000)) return false;
    if ((mod & MOD_ALT) && !(GetAsyncKeyState(VK_MENU) & 0x8000)) return false;
    if ((mod & MOD_SHIFT) && !(GetAsyncKeyState(VK_SHIFT) & 0x8000)) return false;
    return (GetAsyncKeyState((int)vk) & 0x8000) != 0;
}
