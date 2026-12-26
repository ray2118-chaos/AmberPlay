//! Native Windows folder selection dialog (`IFileOpenDialog` with `FOS_PICKFOLDERS`).
//!
//! Runs on a dedicated STA thread so Shell COM never pumps messages inside GPUI's update pass,
//! and passes the overlay `HWND` as owner so the picker opens directly in front of the
//! topmost overlay window.

use std::path::{Path, PathBuf};

use windows::Win32::Foundation::HWND;
use windows::Win32::System::Com::{
    CLSCTX_INPROC_SERVER, COINIT_APARTMENTTHREADED, CoCreateInstance, CoInitializeEx,
    CoTaskMemFree, CoUninitialize,
};
use windows::Win32::UI::Shell::{
    FOS_FORCEFILESYSTEM, FOS_NOCHANGEDIR, FOS_PICKFOLDERS, FileOpenDialog, IFileOpenDialog,
    IShellItem, SHCreateItemFromParsingName, SIGDN_FILESYSPATH,
};
use windows::core::{PCWSTR, PWSTR};

fn wide(s: &str) -> Vec<u16> {
    s.encode_utf16().chain(std::iter::once(0)).collect()
}

pub fn pick_folder_blocking(owner_hwnd: isize, initial_dir: Option<&Path>, title: &str) -> Option<PathBuf> {
    unsafe {
        let hr = CoInitializeEx(None, COINIT_APARTMENTTHREADED);
        let need_uninit = hr.is_ok();

        let result = (|| -> Option<PathBuf> {
            let dialog: IFileOpenDialog =
                CoCreateInstance(&FileOpenDialog, None, CLSCTX_INPROC_SERVER).ok()?;
            let mut opts = dialog.GetOptions().ok()?;
            opts |= FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_NOCHANGEDIR;
            let _ = dialog.SetOptions(opts);

            let title_w = wide(title);
            let _ = dialog.SetTitle(PCWSTR(title_w.as_ptr()));

            if let Some(dir) = initial_dir {
                if dir.exists() {
                    let dir_w = wide(&dir.to_string_lossy());
                    if let Ok(item) = SHCreateItemFromParsingName::<_, _, IShellItem>(
                        PCWSTR(dir_w.as_ptr()),
                        None,
                    ) {
                        let _ = dialog.SetFolder(&item);
                    }
                }
            }

            let owner = (owner_hwnd != 0).then_some(HWND(owner_hwnd as _));
            if dialog.Show(owner).is_err() {
                return None;
            }
            let item = dialog.GetResult().ok()?;
            let path_ptr: PWSTR = item.GetDisplayName(SIGDN_FILESYSPATH).ok()?;
            let path_str = path_ptr.to_string().ok();
            CoTaskMemFree(Some(path_ptr.0 as *const _));
            path_str.map(PathBuf::from)
        })();

        if need_uninit {
            CoUninitialize();
        }
        result
    }
}
