//! Direct Win32 `HKCU\...\Run` startup helper (no `reg.exe` subprocess).

use amberplay_core::APP_NAME;
use windows::Win32::System::Registry::{
    HKEY, HKEY_CURRENT_USER, KEY_READ, KEY_WRITE, REG_SZ, RegCloseKey, RegDeleteValueW,
    RegOpenKeyExW, RegQueryValueExW, RegSetValueExW,
};
use windows::core::PCWSTR;

const RUN_KEY: &str = "Software\\Microsoft\\Windows\\CurrentVersion\\Run";

fn wide(s: &str) -> Vec<u16> {
    s.encode_utf16().chain(std::iter::once(0)).collect()
}

pub fn enabled() -> bool {
    let key_w = wide(RUN_KEY);
    let val_w = wide(APP_NAME);
    let mut hk = HKEY::default();
    unsafe {
        if RegOpenKeyExW(HKEY_CURRENT_USER, PCWSTR(key_w.as_ptr()), None, KEY_READ, &mut hk).is_err() {
            return false;
        }
        let ok = RegQueryValueExW(hk, PCWSTR(val_w.as_ptr()), None, None, None, None).is_ok();
        let _ = RegCloseKey(hk);
        ok
    }
}

pub fn set_enabled(on: bool) -> Result<(), String> {
    let key_w = wide(RUN_KEY);
    let val_w = wide(APP_NAME);
    let mut hk = HKEY::default();
    unsafe {
        RegOpenKeyExW(HKEY_CURRENT_USER, PCWSTR(key_w.as_ptr()), None, KEY_WRITE, &mut hk)
            .ok()
            .map_err(|e| format!("Failed to open Run key: {}", e.message()))?;
        let res = if on {
            let exe = std::env::current_exe()
                .map_err(|e| format!("Failed to resolve executable path: {e}"))?;
            let cmd = format!("\"{}\" --minimized", exe.display());
            let cmd_w = wide(&cmd);
            let bytes = std::slice::from_raw_parts(cmd_w.as_ptr() as *const u8, cmd_w.len() * 2);
            RegSetValueExW(hk, PCWSTR(val_w.as_ptr()), None, REG_SZ, Some(bytes))
                .ok()
                .map_err(|e| format!("Failed to set startup entry: {}", e.message()))
        } else {
            let _ = RegDeleteValueW(hk, PCWSTR(val_w.as_ptr()));
            Ok(())
        };
        let _ = RegCloseKey(hk);
        res
    }
}

