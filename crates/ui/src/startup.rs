//! Direct Win32 registry autostart management (`HKCU\Software\Microsoft\Windows\CurrentVersion\Run`).
//! Zero subprocesses (`reg.exe` is never spawned).

use amberplay_core::APP_NAME;
use windows::core::{w, HSTRING};
use windows::Win32::System::Registry::{
    RegCloseKey, RegDeleteValueW, RegOpenKeyExW, RegQueryValueExW, RegSetValueExW, HKEY,
    HKEY_CURRENT_USER, KEY_READ, KEY_WRITE, REG_SZ,
};

const RUN_KEY: windows::core::PCWSTR = w!(r"Software\Microsoft\Windows\CurrentVersion\Run");

pub fn is_enabled() -> bool {
    unsafe {
        let mut hkey = HKEY::default();
        if RegOpenKeyExW(HKEY_CURRENT_USER, RUN_KEY, None, KEY_READ, &mut hkey).is_err() {
            return false;
        }
        let name = HSTRING::from(APP_NAME);
        let mut len = 0u32;
        let ok = RegQueryValueExW(hkey, &name, None, None, None, Some(&mut len)).is_ok() && len > 0;
        let _ = RegCloseKey(hkey);
        ok
    }
}

pub fn set_enabled(on: bool) -> Result<(), String> {
    unsafe {
        let mut hkey = HKEY::default();
        RegOpenKeyExW(HKEY_CURRENT_USER, RUN_KEY, None, KEY_WRITE, &mut hkey)
            .ok()
            .map_err(|e| format!("RegOpenKeyExW failed: {}", e.message()))?;
        let name = HSTRING::from(APP_NAME);
        let res = if on {
            let exe = std::env::current_exe().map_err(|e| e.to_string())?;
            let val = format!("\"{}\" --minimized", exe.display());
            let wide: Vec<u16> = val.encode_utf16().chain([0]).collect();
            let bytes = std::slice::from_raw_parts(wide.as_ptr() as *const u8, wide.len() * 2);
            RegSetValueExW(hkey, &name, None, REG_SZ, Some(bytes))
                .ok()
                .map_err(|e| format!("RegSetValueExW failed: {}", e.message()))
        } else {
            let _ = RegDeleteValueW(hkey, &name);
            Ok(())
        };
        let _ = RegCloseKey(hkey);
        res
    }
}
