//! Lightweight webcam capture and floating PiP preview window using Windows Media Foundation.
//!
//! Uses 0% CPU and 0 RAM while off: the capture thread and layered preview window exist only
//! while the user enables the Camera toggle from the overlay.

use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::Arc;
use std::thread::JoinHandle;

use parking_lot::Mutex;
use windows::Win32::Foundation::{COLORREF, HINSTANCE, HWND, POINT, SIZE};
use windows::Win32::Graphics::Gdi::{
    AC_SRC_ALPHA, AC_SRC_OVER, BI_RGB, BITMAPINFO, BITMAPINFOHEADER, BLENDFUNCTION,
    CreateCompatibleDC, CreateDIBSection, DIB_RGB_COLORS, DeleteDC, DeleteObject,
    GetMonitorInfoW, MONITOR_DEFAULTTOPRIMARY, MONITORINFO, MonitorFromPoint, SelectObject,
};
use windows::Win32::Media::MediaFoundation::{
    IMFActivate, IMFMediaSource, IMFSourceReader, MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE,
    MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_GUID, MF_MT_FRAME_SIZE, MF_MT_MAJOR_TYPE,
    MF_MT_SUBTYPE, MF_READWRITE_ENABLE_HARDWARE_TRANSFORMS, MF_SOURCE_READER_FIRST_VIDEO_STREAM,
    MFSTARTUP_FULL, MF_VERSION, MFCreateAttributes, MFCreateMediaType,
    MFCreateSourceReaderFromMediaSource, MFEnumDeviceSources, MFMediaType_Video, MFShutdown,
    MFStartup, MFVideoFormat_RGB32,
};
use windows::Win32::System::Com::{COINIT_MULTITHREADED, CoInitializeEx, CoTaskMemFree, CoUninitialize};
use windows::Win32::System::LibraryLoader::GetModuleHandleW;
use windows::Win32::UI::WindowsAndMessaging::{
    CreateWindowExW, DefWindowProcW, DestroyWindow, DispatchMessageW, MSG, PM_REMOVE,
    PeekMessageW, RegisterClassW, SW_SHOWNOACTIVATE, SetWindowDisplayAffinity, ShowWindow,
    TranslateMessage, ULW_ALPHA, UpdateLayeredWindow, WDA_EXCLUDEFROMCAPTURE, WDA_NONE,
    WNDCLASSW, WS_EX_LAYERED, WS_EX_NOACTIVATE, WS_EX_TOOLWINDOW, WS_EX_TOPMOST,
    WS_EX_TRANSPARENT, WS_POPUP,
};
use windows::core::w;

use crate::notifications::{Notice, Notifier};

const PIP_W: i32 = 256;
const PIP_H: i32 = 144;
const PIP_MARGIN: i32 = 18;

struct Inner {
    stop: AtomicBool,
    active: AtomicBool,
    hide_from_capture: AtomicBool,
    thread: Mutex<Option<JoinHandle<()>>>,
}

#[derive(Clone)]
pub struct Camera {
    inner: Arc<Inner>,
}

impl Camera {
    pub fn new() -> Self {
        Self {
            inner: Arc::new(Inner {
                stop: AtomicBool::new(true),
                active: AtomicBool::new(false),
                hide_from_capture: AtomicBool::new(false),
                thread: Mutex::new(None),
            }),
        }
    }

    pub fn is_on(&self) -> bool {
        self.inner.active.load(Ordering::Relaxed)
    }

    pub fn set_capture_hidden(&self, hidden: bool) {
        self.inner.hide_from_capture.store(hidden, Ordering::Relaxed);
    }

    pub fn set_on(&self, on: bool, notifier: Notifier) {
        if on {
            if self.is_on() {
                return;
            }
            self.stop();
            self.inner.stop.store(false, Ordering::Release);
            let inner = self.inner.clone();
            let handle = std::thread::Builder::new()
                .name("amberplay-cam".into())
                .spawn(move || {
                    run_camera(inner, notifier);
                })
                .ok();
            *self.inner.thread.lock() = handle;
        } else {
            self.stop();
            notifier.show(Notice::CameraOff, 0);
        }
    }

    pub fn stop(&self) {
        self.inner.stop.store(true, Ordering::Release);
        if let Some(t) = self.inner.thread.lock().take() {
            let _ = t.join();
        }
        self.inner.active.store(false, Ordering::Release);
    }
}

impl Drop for Camera {
    fn drop(&mut self) {
        if Arc::strong_count(&self.inner) == 1 {
            self.stop();
        }
    }
}

unsafe extern "system" fn cam_wndproc(
    hwnd: HWND,
    msg: u32,
    wp: windows::Win32::Foundation::WPARAM,
    lp: windows::Win32::Foundation::LPARAM,
) -> windows::Win32::Foundation::LRESULT {
    unsafe { DefWindowProcW(hwnd, msg, wp, lp) }
}

fn open_first_camera() -> windows::core::Result<(IMFSourceReader, u32, u32)> {
    unsafe {
        let mut attrs = None;
        MFCreateAttributes(&mut attrs, 1)?;
        let attrs = attrs.unwrap();
        attrs.SetGUID(&MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE, &MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_GUID)?;

        let mut list: *mut Option<IMFActivate> = std::ptr::null_mut();
        let mut count = 0u32;
        MFEnumDeviceSources(&attrs, &mut list, &mut count)?;
        if count == 0 || list.is_null() {
            return Err(windows::core::Error::new(
                windows::core::HRESULT(-1),
                "No camera detected",
            ));
        }
        let first = std::ptr::read(list);
        for i in 1..count as usize {
            let _ = std::ptr::read(list.add(i));
        }
        CoTaskMemFree(Some(list as *const _));

        let act = first.ok_or_else(|| {
            windows::core::Error::new(windows::core::HRESULT(-1), "Camera unavailable")
        })?;
        let source: IMFMediaSource = act.ActivateObject()?;

        let mut r_attrs = None;
        MFCreateAttributes(&mut r_attrs, 1)?;
        let r_attrs = r_attrs.unwrap();
        let _ = r_attrs.SetUINT32(&MF_READWRITE_ENABLE_HARDWARE_TRANSFORMS, 1);
        let reader = MFCreateSourceReaderFromMediaSource(&source, Some(&r_attrs))?;

        let mt = MFCreateMediaType()?;
        mt.SetGUID(&MF_MT_MAJOR_TYPE, &MFMediaType_Video)?;
        mt.SetGUID(&MF_MT_SUBTYPE, &MFVideoFormat_RGB32)?;
        reader.SetCurrentMediaType(MF_SOURCE_READER_FIRST_VIDEO_STREAM.0 as u32, None, &mt)?;

        let cur = reader.GetCurrentMediaType(MF_SOURCE_READER_FIRST_VIDEO_STREAM.0 as u32)?;
        let packed = cur.GetUINT64(&MF_MT_FRAME_SIZE)?;
        let w = (packed >> 32) as u32;
        let h = (packed & 0xFFFF_FFFF) as u32;
        Ok((reader, w.max(1), h.max(1)))
    }
}

fn pip_origin() -> (i32, i32) {
    unsafe {
        let mon = MonitorFromPoint(POINT { x: 0, y: 0 }, MONITOR_DEFAULTTOPRIMARY);
        let mut info = MONITORINFO {
            cbSize: size_of::<MONITORINFO>() as u32,
            ..Default::default()
        };
        if GetMonitorInfoW(mon, &mut info).as_bool() {
            let r = info.rcWork;
            return (r.left + PIP_MARGIN, r.bottom - PIP_H - PIP_MARGIN);
        }
    }
    (PIP_MARGIN, 1080 - PIP_H - PIP_MARGIN - 48)
}

fn run_camera(inner: Arc<Inner>, notifier: Notifier) {
    unsafe {
        let hr = CoInitializeEx(None, COINIT_MULTITHREADED);
        let need_com = hr.is_ok();
        let mf_ok = MFStartup(MF_VERSION, MFSTARTUP_FULL).is_ok();

        let (reader, src_w, src_h) = match open_first_camera() {
            Ok(v) => v,
            Err(e) => {
                inner.active.store(false, Ordering::Release);
                notifier.show(Notice::Error(format!("Camera: {}", e.message())), 0);
                if mf_ok {
                    let _ = MFShutdown();
                }
                if need_com {
                    CoUninitialize();
                }
                return;
            }
        };

        let hinst: HINSTANCE = GetModuleHandleW(None).unwrap_or_default().into();
        let cls = w!("AmberPlayCameraPip");
        let wc = WNDCLASSW {
            lpfnWndProc: Some(cam_wndproc),
            hInstance: hinst,
            lpszClassName: cls,
            ..Default::default()
        };
        let _ = RegisterClassW(&wc);
        let (px, py) = pip_origin();
        let hwnd = CreateWindowExW(
            WS_EX_TOPMOST | WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
            cls,
            w!("AmberPlay Camera"),
            WS_POPUP,
            px,
            py,
            PIP_W,
            PIP_H,
            None,
            None,
            Some(hinst),
            None,
        )
        .unwrap_or_default();

        if hwnd.0.is_null() {
            inner.active.store(false, Ordering::Release);
            notifier.show(Notice::Error("Camera window failed".into()), 0);
            if mf_ok {
                let _ = MFShutdown();
            }
            if need_com {
                CoUninitialize();
            }
            return;
        }

        let hdc = CreateCompatibleDC(None);
        let bmi = BITMAPINFO {
            bmiHeader: BITMAPINFOHEADER {
                biSize: size_of::<BITMAPINFOHEADER>() as u32,
                biWidth: PIP_W,
                biHeight: -PIP_H,
                biPlanes: 1,
                biBitCount: 32,
                biCompression: BI_RGB.0,
                ..Default::default()
            },
            ..Default::default()
        };
        let mut bits: *mut std::ffi::c_void = std::ptr::null_mut();
        let Ok(hbm) = CreateDIBSection(Some(hdc), &bmi, DIB_RGB_COLORS, &mut bits, None, 0) else {
            let _ = DeleteDC(hdc);
            let _ = DestroyWindow(hwnd);
            if mf_ok {
                let _ = MFShutdown();
            }
            if need_com {
                CoUninitialize();
            }
            return;
        };
        let old_bm = SelectObject(hdc, hbm.into());
        let _ = ShowWindow(hwnd, SW_SHOWNOACTIVATE);
        inner.active.store(true, Ordering::Release);
        notifier.show(Notice::CameraOn, 0);

        let mut last_hide = None;
        let mut msg = MSG::default();
        while !inner.stop.load(Ordering::Acquire) {
            while PeekMessageW(&mut msg, None, 0, 0, PM_REMOVE).as_bool() {
                let _ = TranslateMessage(&msg);
                DispatchMessageW(&msg);
            }
            let hide = inner.hide_from_capture.load(Ordering::Relaxed);
            if last_hide != Some(hide) {
                let _ = SetWindowDisplayAffinity(
                    hwnd,
                    if hide { WDA_EXCLUDEFROMCAPTURE } else { WDA_NONE },
                );
                last_hide = Some(hide);
            }

            let mut idx = 0u32;
            let mut flags = 0u32;
            let mut ts = 0i64;
            let mut sample = None;
            if reader
                .ReadSample(
                    MF_SOURCE_READER_FIRST_VIDEO_STREAM.0 as u32,
                    0,
                    Some(&mut idx),
                    Some(&mut flags),
                    Some(&mut ts),
                    Some(&mut sample),
                )
                .is_err()
            {
                std::thread::sleep(std::time::Duration::from_millis(33));
                continue;
            }
            let Some(sample) = sample else {
                std::thread::sleep(std::time::Duration::from_millis(16));
                continue;
            };
            if let Ok(buf) = sample.ConvertToContiguousBuffer() {
                let mut src_ptr = std::ptr::null_mut();
                let mut cur_len = 0u32;
                if buf.Lock(&mut src_ptr, None, Some(&mut cur_len)).is_ok() {
                    if !src_ptr.is_null() && cur_len >= src_w * src_h * 4 && !bits.is_null() {
                        let dst = std::slice::from_raw_parts_mut(
                            bits as *mut u8,
                            (PIP_W * PIP_H * 4) as usize,
                        );
                        let src = std::slice::from_raw_parts(src_ptr, (src_w * src_h * 4) as usize);
                        blit_scaled_rounded(src, src_w, src_h, dst, PIP_W as u32, PIP_H as u32);
                        let pt_dst = POINT { x: px, y: py };
                        let pt_src = POINT { x: 0, y: 0 };
                        let size = SIZE { cx: PIP_W, cy: PIP_H };
                        let blend = BLENDFUNCTION {
                            BlendOp: AC_SRC_OVER as u8,
                            BlendFlags: 0,
                            SourceConstantAlpha: 255,
                            AlphaFormat: AC_SRC_ALPHA as u8,
                        };
                        let _ = UpdateLayeredWindow(
                            hwnd,
                            None,
                            Some(&pt_dst),
                            Some(&size),
                            Some(hdc),
                            Some(&pt_src),
                            COLORREF(0),
                            Some(&blend),
                            ULW_ALPHA,
                        );
                    }
                    let _ = buf.Unlock();
                }
            }
        }

        inner.active.store(false, Ordering::Release);
        SelectObject(hdc, old_bm);
        let _ = DeleteObject(hbm.into());
        let _ = DeleteDC(hdc);
        let _ = DestroyWindow(hwnd);
        if mf_ok {
            let _ = MFShutdown();
        }
        if need_com {
            CoUninitialize();
        }
    }
}

/// Scales RGB32 webcam frame horizontally mirrored into a rounded-corner premultiplied BGRA PiP.
fn blit_scaled_rounded(src: &[u8], sw: u32, sh: u32, dst: &mut [u8], dw: u32, dh: u32) {
    let radius = 10.0f32;
    let fw = dw as f32;
    let fh = dh as f32;
    for dy in 0..dh {
        let sy = (dy as u64 * sh as u64 / dh as u64) as u32;
        for dx in 0..dw {
            // Mirror horizontally for natural selfie preview.
            let sx = sw - 1 - (dx as u64 * sw as u64 / dw as u64) as u32;
            let si = ((sy * sw + sx) * 4) as usize;
            let di = ((dy * dw + dx) * 4) as usize;

            let px = dx as f32 + 0.5;
            let py = dy as f32 + 0.5;
            let cx = if px < radius { radius } else if px > fw - radius { fw - radius } else { px };
            let cy = if py < radius { radius } else if py > fh - radius { fh - radius } else { py };
            let dist = ((px - cx).powi(2) + (py - cy).powi(2)).sqrt() - radius;
            let cov = (0.5 - dist).clamp(0.0, 1.0);
            let a = (cov * 255.0).round() as u32;

            dst[di] = ((src[si] as u32 * a + 127) / 255) as u8;
            dst[di + 1] = ((src[si + 1] as u32 * a + 127) / 255) as u8;
            dst[di + 2] = ((src[si + 2] as u32 * a + 127) / 255) as u8;
            dst[di + 3] = a as u8;
        }
    }
}
