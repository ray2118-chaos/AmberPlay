//! Lightweight webcam capture and floating rounded PiP preview powered by Windows Media Foundation.
//!
//! Uses 0% CPU and ~0 RAM while disabled: the capture thread, COM/MF session, and layered window
//! exist only while the Camera toggle is active. Supports automatic format negotiation across
//! `RGB32`, `NV12`, and `YUY2` so laptop webcams work without `MF_E_INVALIDMEDIATYPE` failures.

mod pixels;

use std::sync::atomic::{AtomicBool, AtomicU8, AtomicU32, Ordering};
use std::sync::Arc;
use std::thread::JoinHandle;

use amberplay_core::config::CameraCorner;
use parking_lot::Mutex;
use windows::Win32::Foundation::{COLORREF, HINSTANCE, HWND, LPARAM, LRESULT, POINT, SIZE, WPARAM};
use windows::Win32::Graphics::Gdi::{
    AC_SRC_ALPHA, AC_SRC_OVER, BI_RGB, BITMAPINFO, BITMAPINFOHEADER, BLENDFUNCTION,
    CreateCompatibleDC, CreateDIBSection, DIB_RGB_COLORS, DeleteDC, DeleteObject,
    GetMonitorInfoW, MONITOR_DEFAULTTOPRIMARY, MONITORINFO, MonitorFromPoint, SelectObject,
};
use windows::Win32::Media::MediaFoundation::{
    IMFActivate, IMFMediaSource, IMFMediaType, IMFSourceReader,
    MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE, MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_GUID,
    MF_MT_DEFAULT_STRIDE, MF_MT_FRAME_SIZE, MF_MT_MAJOR_TYPE, MF_MT_SUBTYPE,
    MF_READWRITE_ENABLE_HARDWARE_TRANSFORMS, MF_SOURCE_READER_ENABLE_VIDEO_PROCESSING,
    MF_SOURCE_READER_FIRST_VIDEO_STREAM, MF_VERSION, MFCreateAttributes, MFCreateMediaType,
    MFCreateSourceReaderFromMediaSource, MFEnumDeviceSources, MFMediaType_Video, MFSTARTUP_FULL,
    MFShutdown, MFStartup, MFVideoFormat_NV12, MFVideoFormat_RGB32, MFVideoFormat_YUY2,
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
use windows::core::{GUID, w};

use crate::notifications::{Notice, Notifier};
use pixels::{PixelFormat, blit_scaled_bordered};

const PIP_MARGIN: i32 = 18;
const PIP_BORDER_PX: u32 = 2;
const MIN_PIP_W: u32 = 120;
const MAX_PIP_W: u32 = 520;

struct Inner {
    stop: AtomicBool,
    active: AtomicBool,
    hide_from_capture: AtomicBool,
    target_width: AtomicU32,
    corner: AtomicU8,
    accent_rgb: Mutex<[u8; 3]>,
    thread: Mutex<Option<JoinHandle<()>>>,
}

fn corner_to_u8(c: CameraCorner) -> u8 {
    match c {
        CameraCorner::TopLeft => 0,
        CameraCorner::TopRight => 1,
        CameraCorner::BottomLeft => 2,
        CameraCorner::BottomRight => 3,
    }
}

fn corner_from_u8(v: u8) -> CameraCorner {
    match v {
        0 => CameraCorner::TopLeft,
        1 => CameraCorner::TopRight,
        3 => CameraCorner::BottomRight,
        _ => CameraCorner::BottomLeft,
    }
}

/// Thread-safe handle controlling the optional floating webcam PiP preview window.
#[derive(Clone)]
pub struct Camera {
    inner: Arc<Inner>,
}

impl Camera {
    /// Creates an inactive camera controller initialized with saved PiP size, corner, and border color.
    pub fn new(initial_width_px: u32, corner: CameraCorner, accent_rgb: [u8; 3]) -> Self {
        Self {
            inner: Arc::new(Inner {
                stop: AtomicBool::new(true),
                active: AtomicBool::new(false),
                hide_from_capture: AtomicBool::new(false),
                target_width: AtomicU32::new(initial_width_px.clamp(MIN_PIP_W, MAX_PIP_W)),
                corner: AtomicU8::new(corner_to_u8(corner)),
                accent_rgb: Mutex::new(accent_rgb),
                thread: Mutex::new(None),
            }),
        }
    }

    /// Returns `true` while the webcam capture loop and PiP window are actively running.
    pub fn is_on(&self) -> bool {
        self.inner.active.load(Ordering::Relaxed)
    }

    /// Controls whether the PiP window is excluded from screen recordings via `WDA_EXCLUDEFROMCAPTURE`.
    pub fn set_capture_hidden(&self, hidden: bool) {
        self.inner.hide_from_capture.store(hidden, Ordering::Relaxed);
    }

    /// Resizes the PiP preview window live (16:9 height derived automatically from width).
    pub fn set_size(&self, width_px: u32) {
        self.inner
            .target_width
            .store(width_px.clamp(MIN_PIP_W, MAX_PIP_W), Ordering::Relaxed);
    }

    /// Moves the live PiP preview window to one of the four screen corners.
    pub fn set_corner(&self, corner: CameraCorner) {
        self.inner.corner.store(corner_to_u8(corner), Ordering::Relaxed);
    }

    /// Updates the sharp border color around the PiP preview to match the active theme accent.
    pub fn set_accent(&self, rgb: [u8; 3]) {
        *self.inner.accent_rgb.lock() = rgb;
    }

    /// Starts or stops the webcam thread; reports failures and state transitions via `notifier`.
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
                .spawn(move || run_camera(inner, notifier))
                .ok();
            *self.inner.thread.lock() = handle;
        } else {
            self.stop();
            notifier.show(Notice::CameraOff, 0);
        }
    }

    /// Signals the webcam thread to exit and waits for clean resource teardown.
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

struct OpenedCamera {
    reader: IMFSourceReader,
    format: PixelFormat,
    width: u32,
    height: u32,
    stride: i32,
}

unsafe extern "system" fn cam_wndproc(hwnd: HWND, msg: u32, wp: WPARAM, lp: LPARAM) -> LRESULT {
    unsafe { DefWindowProcW(hwnd, msg, wp, lp) }
}

/// Computes the 16:9 PiP height matching a given pixel width.
fn pip_height_for(width: i32) -> i32 {
    ((width * 9) / 16).max(68)
}

/// Returns the PiP top-left anchor position on the primary monitor's work area for `corner`.
fn pip_origin(w: i32, h: i32, corner: CameraCorner) -> (i32, i32) {
    let (left, top, right, bottom) = unsafe {
        let mon = MonitorFromPoint(POINT { x: 0, y: 0 }, MONITOR_DEFAULTTOPRIMARY);
        let mut info = MONITORINFO {
            cbSize: size_of::<MONITORINFO>() as u32,
            ..Default::default()
        };
        if GetMonitorInfoW(mon, &mut info).as_bool() {
            let r = info.rcWork;
            (r.left, r.top, r.right, r.bottom)
        } else {
            (0, 0, 1920, 1032)
        }
    };
    match corner {
        CameraCorner::TopLeft => (left + PIP_MARGIN, top + PIP_MARGIN),
        CameraCorner::TopRight => (right - w - PIP_MARGIN, top + PIP_MARGIN),
        CameraCorner::BottomLeft => (left + PIP_MARGIN, bottom - h - PIP_MARGIN),
        CameraCorner::BottomRight => (right - w - PIP_MARGIN, bottom - h - PIP_MARGIN),
    }
}

/// Computes a safe fallback byte stride when a camera driver omits `MF_MT_DEFAULT_STRIDE`.
fn default_stride(fmt: PixelFormat, w: u32) -> i32 {
    match fmt {
        PixelFormat::Rgb32 => (w * 4) as i32,
        PixelFormat::Nv12 => w as i32,
        PixelFormat::Yuy2 => (w * 2) as i32,
    }
}

/// Queries the active media type's dimensions and signed row stride.
fn read_stream_layout(reader: &IMFSourceReader, fmt: PixelFormat) -> windows::core::Result<(u32, u32, i32)> {
    let stream = MF_SOURCE_READER_FIRST_VIDEO_STREAM.0 as u32;
    let cur = unsafe { reader.GetCurrentMediaType(stream)? };
    let packed = unsafe { cur.GetUINT64(&MF_MT_FRAME_SIZE)? };
    let w = ((packed >> 32) as u32).max(1);
    let h = ((packed & 0xFFFF_FFFF) as u32).max(1);
    let stride = unsafe { cur.GetUINT32(&MF_MT_DEFAULT_STRIDE) }
        .map(|v| v as i32)
        .unwrap_or_else(|_| default_stride(fmt, w));
    let stride = if stride == 0 { default_stride(fmt, w) } else { stride };
    Ok((w, h, stride))
}

/// Requests a specific subtype (with optional resolution copied from a native type) on `reader`.
fn try_subtype(reader: &IMFSourceReader, subtype: &GUID, fmt: PixelFormat) -> Option<OpenedCamera> {
    let stream = MF_SOURCE_READER_FIRST_VIDEO_STREAM.0 as u32;
    let mt = unsafe { MFCreateMediaType().ok()? };
    unsafe {
        mt.SetGUID(&MF_MT_MAJOR_TYPE, &MFMediaType_Video).ok()?;
        mt.SetGUID(&MF_MT_SUBTYPE, subtype).ok()?;
        reader.SetCurrentMediaType(stream, None, &mt).ok()?;
    }
    let (width, height, stride) = read_stream_layout(reader, fmt).ok()?;
    Some(OpenedCamera { reader: reader.clone(), format: fmt, width, height, stride })
}

/// Selects a reasonable native webcam resolution (prefers <=1280px wide) before conversion.
fn select_best_native_type(reader: &IMFSourceReader) -> Option<PixelFormat> {
    let stream = MF_SOURCE_READER_FIRST_VIDEO_STREAM.0 as u32;
    let mut best: Option<(i32, IMFMediaType, Option<PixelFormat>)> = None;

    for idx in 0..64u32 {
        let Ok(mt) = (unsafe { reader.GetNativeMediaType(stream, idx) }) else {
            break;
        };
        let Ok(subtype) = (unsafe { mt.GetGUID(&MF_MT_SUBTYPE) }) else {
            continue;
        };
        let Ok(packed) = (unsafe { mt.GetUINT64(&MF_MT_FRAME_SIZE) }) else {
            continue;
        };
        let w = (packed >> 32) as i32;
        let h = (packed & 0xFFFF_FFFF) as i32;
        if w <= 0 || h <= 0 {
            continue;
        }
        let native_fmt = if subtype == MFVideoFormat_RGB32 {
            Some(PixelFormat::Rgb32)
        } else if subtype == MFVideoFormat_NV12 {
            Some(PixelFormat::Nv12)
        } else if subtype == MFVideoFormat_YUY2 {
            Some(PixelFormat::Yuy2)
        } else {
            None
        };

        // Prefer standard landscape modes close to 640-1280px wide and direct formats over MJPG.
        let size_score = if (640..=1280).contains(&w) {
            1000 - (w - 640).abs() / 2
        } else if w < 640 {
            w
        } else {
            400 - (w - 1280).min(400)
        };
        let fmt_bonus = match native_fmt {
            Some(PixelFormat::Rgb32) => 300,
            Some(PixelFormat::Nv12) => 200,
            Some(PixelFormat::Yuy2) => 150,
            None => 0,
        };
        let score = size_score + fmt_bonus;
        if best.as_ref().is_none_or(|(s, _, _)| score > *s) {
            best = Some((score, mt, native_fmt));
        }
    }

    if let Some((_, mt, native_fmt)) = best {
        if unsafe { reader.SetCurrentMediaType(stream, None, &mt) }.is_ok() {
            return native_fmt;
        }
    }
    None
}

/// Opens the first available webcam and negotiates `RGB32`, `NV12`, or `YUY2`.
///
/// Enables `MF_SOURCE_READER_ENABLE_VIDEO_PROCESSING` so Media Foundation can convert
/// native webcam formats (`YUY2`/`NV12`/`MJPG`) automatically; if conversion still fails on
/// a driver, falls back to reading `NV12` or `YUY2` directly with software YUV-to-BGR decoding.
fn open_first_camera() -> windows::core::Result<OpenedCamera> {
    unsafe {
        let mut attrs = None;
        MFCreateAttributes(&mut attrs, 1)?;
        let attrs = attrs.unwrap();
        attrs.SetGUID(
            &MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE,
            &MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_GUID,
        )?;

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

        // Try hardware+video-processing first, then software video-processing if a driver rejects HW MFTs.
        let mut last_err = windows::core::Error::new(
            windows::core::HRESULT(-1),
            "No supported webcam pixel format found",
        );
        for use_hw in [true, false] {
            let mut r_attrs = None;
            MFCreateAttributes(&mut r_attrs, 2)?;
            let r_attrs = r_attrs.unwrap();
            let _ = r_attrs.SetUINT32(&MF_SOURCE_READER_ENABLE_VIDEO_PROCESSING, 1);
            if use_hw {
                let _ = r_attrs.SetUINT32(&MF_READWRITE_ENABLE_HARDWARE_TRANSFORMS, 1);
            }
            let reader = match MFCreateSourceReaderFromMediaSource(&source, Some(&r_attrs)) {
                Ok(r) => r,
                Err(e) => {
                    last_err = e;
                    continue;
                }
            };

            // 1) Let MF pick a clean native mode first, then ask MF video processor for RGB32.
            let native_hint = select_best_native_type(&reader);
            if let Some(cam) = try_subtype(&reader, &MFVideoFormat_RGB32, PixelFormat::Rgb32) {
                return Ok(cam);
            }
            // 2) Direct YUV formats decoded cleanly in `camera::pixels`.
            if let Some(cam) = try_subtype(&reader, &MFVideoFormat_NV12, PixelFormat::Nv12) {
                return Ok(cam);
            }
            if let Some(cam) = try_subtype(&reader, &MFVideoFormat_YUY2, PixelFormat::Yuy2) {
                return Ok(cam);
            }
            // 3) Keep whatever compatible native type `select_best_native_type` already activated.
            if let Some(fmt) = native_hint {
                if let Ok((width, height, stride)) = read_stream_layout(&reader, fmt) {
                    return Ok(OpenedCamera { reader, format: fmt, width, height, stride });
                }
            }
        }
        Err(last_err)
    }
}

/// Reusable 32-bit premultiplied BGRA DIB backing the layered camera PiP window.
struct PipSurface {
    hdc: windows::Win32::Graphics::Gdi::HDC,
    hbm: windows::Win32::Graphics::Gdi::HBITMAP,
    old_bm: windows::Win32::Graphics::Gdi::HGDIOBJ,
    bits: *mut u8,
    w: i32,
    h: i32,
}

impl PipSurface {
    fn new(w: i32, h: i32) -> Option<Self> {
        unsafe {
            let hdc = CreateCompatibleDC(None);
            let bmi = BITMAPINFO {
                bmiHeader: BITMAPINFOHEADER {
                    biSize: size_of::<BITMAPINFOHEADER>() as u32,
                    biWidth: w,
                    biHeight: -h,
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
                return None;
            };
            if bits.is_null() {
                let _ = DeleteObject(hbm.into());
                let _ = DeleteDC(hdc);
                return None;
            }
            let old_bm = SelectObject(hdc, hbm.into());
            Some(Self { hdc, hbm, old_bm, bits: bits as *mut u8, w, h })
        }
    }

    fn present(&self, hwnd: HWND, x: i32, y: i32) {
        let pt_dst = POINT { x, y };
        let pt_src = POINT { x: 0, y: 0 };
        let size = SIZE { cx: self.w, cy: self.h };
        let blend = BLENDFUNCTION {
            BlendOp: AC_SRC_OVER as u8,
            BlendFlags: 0,
            SourceConstantAlpha: 255,
            AlphaFormat: AC_SRC_ALPHA as u8,
        };
        unsafe {
            let _ = UpdateLayeredWindow(
                hwnd,
                None,
                Some(&pt_dst),
                Some(&size),
                Some(self.hdc),
                Some(&pt_src),
                COLORREF(0),
                Some(&blend),
                ULW_ALPHA,
            );
        }
    }
}

impl Drop for PipSurface {
    fn drop(&mut self) {
        unsafe {
            SelectObject(self.hdc, self.old_bm);
            let _ = DeleteObject(self.hbm.into());
            let _ = DeleteDC(self.hdc);
        }
    }
}

fn run_camera(inner: Arc<Inner>, notifier: Notifier) {
    unsafe {
        let hr = CoInitializeEx(None, COINIT_MULTITHREADED);
        let need_com = hr.is_ok();
        let mf_ok = MFStartup(MF_VERSION, MFSTARTUP_FULL).is_ok();

        let cam = match open_first_camera() {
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

        let init_w = inner.target_width.load(Ordering::Relaxed) as i32;
        let init_h = pip_height_for(init_w);
        let mut cur_corner = corner_from_u8(inner.corner.load(Ordering::Relaxed));
        let (mut px, mut py) = pip_origin(init_w, init_h, cur_corner);

        let hinst: HINSTANCE = GetModuleHandleW(None).unwrap_or_default().into();
        let cls = w!("AmberPlayCameraPip");
        let wc = WNDCLASSW {
            lpfnWndProc: Some(cam_wndproc),
            hInstance: hinst,
            lpszClassName: cls,
            ..Default::default()
        };
        let _ = RegisterClassW(&wc);
        let hwnd = CreateWindowExW(
            WS_EX_TOPMOST | WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
            cls,
            w!("AmberPlay Camera"),
            WS_POPUP,
            px,
            py,
            init_w,
            init_h,
            None,
            None,
            Some(hinst),
            None,
        )
        .unwrap_or_default();

        let Some(mut surface) = (!hwnd.0.is_null()).then(|| PipSurface::new(init_w, init_h)).flatten() else {
            inner.active.store(false, Ordering::Release);
            if !hwnd.0.is_null() {
                let _ = DestroyWindow(hwnd);
            }
            notifier.show(Notice::Error("Camera window failed".into()), 0);
            if mf_ok {
                let _ = MFShutdown();
            }
            if need_com {
                CoUninitialize();
            }
            return;
        };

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

            // Recreate the DIB when the Camera size slider changes and re-anchor on corner change.
            let want_w = inner.target_width.load(Ordering::Relaxed) as i32;
            let want_corner = corner_from_u8(inner.corner.load(Ordering::Relaxed));
            if want_w != surface.w {
                let want_h = pip_height_for(want_w);
                if let Some(next_surface) = PipSurface::new(want_w, want_h) {
                    surface = next_surface;
                    let (nx, ny) = pip_origin(want_w, want_h, want_corner);
                    px = nx;
                    py = ny;
                    cur_corner = want_corner;
                }
            } else if want_corner != cur_corner {
                let (nx, ny) = pip_origin(surface.w, surface.h, want_corner);
                px = nx;
                py = ny;
                cur_corner = want_corner;
            }

            let mut idx = 0u32;
            let mut flags = 0u32;
            let mut ts = 0i64;
            let mut sample = None;
            if cam
                .reader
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
                    if !src_ptr.is_null() && cur_len > 0 {
                        let src = std::slice::from_raw_parts(src_ptr, cur_len as usize);
                        let dst = std::slice::from_raw_parts_mut(
                            surface.bits,
                            (surface.w * surface.h * 4) as usize,
                        );
                        let border_rgb = *inner.accent_rgb.lock();
                        blit_scaled_bordered(
                            src,
                            cam.format,
                            cam.width,
                            cam.height,
                            cam.stride,
                            dst,
                            surface.w as u32,
                            surface.h as u32,
                            border_rgb,
                            PIP_BORDER_PX,
                        );
                        surface.present(hwnd, px, py);
                    }
                    let _ = buf.Unlock();
                }
            }
        }

        inner.active.store(false, Ordering::Release);
        drop(surface);
        let _ = DestroyWindow(hwnd);
        if mf_ok {
            let _ = MFShutdown();
        }
        if need_com {
            CoUninitialize();
        }
    }
}
