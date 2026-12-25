//! Native GPU/GDI screenshots (PNG / JPG / WebP) with region crop and clipboard copy.

use std::path::Path;

use amberplay_core::config::{ImageConfig, ImageFormat};
use amberplay_core::ScreenshotMode;
use image::codecs::jpeg::JpegEncoder;
use image::{ColorType, ImageEncoder, RgbaImage};
use windows::Win32::Foundation::{HANDLE, HGLOBAL, RECT};
use windows::Win32::Graphics::Direct3D11::{D3D11_MAPPED_SUBRESOURCE, D3D11_MAP_READ};
use windows::Win32::Graphics::Dxgi::Common::DXGI_FORMAT_B8G8R8A8_UNORM;
use windows::Win32::Graphics::Gdi::{
    BitBlt, CreateCompatibleBitmap, CreateCompatibleDC, DeleteDC, DeleteObject, GetDC, GetDIBits,
    ReleaseDC, SelectObject, BITMAPINFO, BITMAPINFOHEADER, BI_RGB, DIB_RGB_COLORS, SRCCOPY,
};
use windows::Win32::System::DataExchange::{CloseClipboard, EmptyClipboard, OpenClipboard, SetClipboardData};
use windows::Win32::System::Memory::{GlobalAlloc, GlobalLock, GlobalUnlock, GMEM_MOVEABLE};
use windows::Win32::UI::WindowsAndMessaging::{GetForegroundWindow, GetSystemMetrics, GetWindowRect, SM_CXSCREEN, SM_CYSCREEN};

use super::capture::Latest;
use super::d3d::{texture_size, Gpu};

/// Captures a screenshot either from the live GPU `Latest` texture or via GDI BitBlt fallback.
pub fn capture_and_save(
    mode: ScreenshotMode,
    cfg: &ImageConfig,
    live_gpu: Option<(&Gpu, &std::sync::Mutex<Latest>)>,
    out_path: &Path,
) -> Result<bool, String> {
    let img = if let (ScreenshotMode::Monitor, Some((gpu, latest))) = (mode, live_gpu) {
        read_from_gpu_texture(gpu, latest).or_else(|_| capture_gdi(mode))?
    } else {
        capture_gdi(mode)?
    };
    save_image(&img, cfg.format, cfg.quality, out_path)?;
    let copied = if cfg.copy_to_clipboard {
        copy_file_to_clipboard(out_path)
    } else {
        false
    };
    Ok(copied)
}

fn read_from_gpu_texture(gpu: &Gpu, latest: &std::sync::Mutex<Latest>) -> Result<RgbaImage, String> {
    let l = latest.lock().unwrap();
    let tex = l.texture.clone().ok_or("no live frame yet")?;
    let (cw, ch) = l.content;
    drop(l);
    let (tw, th) = texture_size(&tex);
    let w = cw.min(tw).max(1);
    let h = ch.min(th).max(1);
    let staging = gpu
        .staging_read_texture(tw, th, DXGI_FORMAT_B8G8R8A8_UNORM)
        .map_err(|e| e.message().to_string())?;
    unsafe {
        gpu.context.CopyResource(&staging, &tex);
        let mut map = D3D11_MAPPED_SUBRESOURCE::default();
        gpu.context
            .Map(&staging, 0, D3D11_MAP_READ, 0, Some(&mut map))
            .map_err(|e| e.message().to_string())?;
        let mut rgba = vec![0u8; (w * h * 4) as usize];
        for y in 0..h as usize {
            let src = (map.pData as *const u8).add(y * map.RowPitch as usize);
            let dst = &mut rgba[y * w as usize * 4..(y + 1) * w as usize * 4];
            for x in 0..w as usize {
                let b = *src.add(x * 4);
                let g = *src.add(x * 4 + 1);
                let r = *src.add(x * 4 + 2);
                dst[x * 4] = r;
                dst[x * 4 + 1] = g;
                dst[x * 4 + 2] = b;
                dst[x * 4 + 3] = 255;
            }
        }
        gpu.context.Unmap(&staging, 0);
        RgbaImage::from_raw(w, h, rgba).ok_or_else(|| "invalid image buffer".into())
    }
}

fn capture_gdi(mode: ScreenshotMode) -> Result<RgbaImage, String> {
    let (x, y, w, h) = match mode {
        ScreenshotMode::Monitor => unsafe {
            (0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN))
        },
        ScreenshotMode::FocusedWindow => unsafe {
            let hwnd = GetForegroundWindow();
            let mut r = RECT::default();
            GetWindowRect(hwnd, &mut r).map_err(|e| e.message().to_string())?;
            (r.left, r.top, r.right - r.left, r.bottom - r.top)
        },
        ScreenshotMode::Region { x, y, width, height } => (x, y, width as i32, height as i32),
    };
    if w <= 0 || h <= 0 {
        return Err("invalid screenshot bounds".into());
    }
    unsafe {
        let screen = GetDC(None);
        let mem_dc = CreateCompatibleDC(Some(screen));
        let bmp = CreateCompatibleBitmap(screen, w, h);
        let old = SelectObject(mem_dc, bmp.into());
        let ok = BitBlt(mem_dc, 0, 0, w, h, Some(screen), x, y, SRCCOPY);
        let mut bi = BITMAPINFO {
            bmiHeader: BITMAPINFOHEADER {
                biSize: std::mem::size_of::<BITMAPINFOHEADER>() as u32,
                biWidth: w,
                biHeight: -h, // top-down
                biPlanes: 1,
                biBitCount: 32,
                biCompression: BI_RGB.0,
                ..Default::default()
            },
            ..Default::default()
        };
        let mut buf = vec![0u8; (w * h * 4) as usize];
        GetDIBits(mem_dc, bmp, 0, h as u32, Some(buf.as_mut_ptr() as *mut _), &mut bi, DIB_RGB_COLORS);
        SelectObject(mem_dc, old);
        let _ = DeleteObject(bmp.into());
        let _ = DeleteDC(mem_dc);
        ReleaseDC(None, screen);
        if ok.is_err() {
            return Err("BitBlt failed".into());
        }
        // BGRA -> RGBA
        for px in buf.chunks_exact_mut(4) {
            px.swap(0, 2);
            px[3] = 255;
        }
        RgbaImage::from_raw(w as u32, h as u32, buf).ok_or_else(|| "invalid screenshot buffer".into())
    }
}

fn save_image(img: &RgbaImage, format: ImageFormat, quality: u8, path: &Path) -> Result<(), String> {
    if let Some(parent) = path.parent() {
        std::fs::create_dir_all(parent).map_err(|e| e.to_string())?;
    }
    match format {
        ImageFormat::Png => img.save_with_format(path, image::ImageFormat::Png).map_err(|e| e.to_string()),
        ImageFormat::Webp => img.save_with_format(path, image::ImageFormat::WebP).map_err(|e| e.to_string()),
        ImageFormat::Jpg => {
            let rgb: Vec<u8> = img.pixels().flat_map(|p| [p[0], p[1], p[2]]).collect();
            let file = std::fs::File::create(path).map_err(|e| e.to_string())?;
            let enc = JpegEncoder::new_with_quality(file, quality.clamp(1, 100));
            enc.write_image(&rgb, img.width(), img.height(), ColorType::Rgb8.into())
                .map_err(|e| e.to_string())
        }
    }
}

/// Places a saved image file path on the clipboard (`CF_HDROP`).
pub fn copy_file_to_clipboard(path: &Path) -> bool {
    const CF_HDROP: u32 = 15;
    let wide: Vec<u16> = path.as_os_str().to_string_lossy().encode_utf16().chain([0, 0]).collect();
    let header: [u32; 5] = [20, 0, 0, 0, 1];
    let size = 20 + wide.len() * 2;
    unsafe {
        let Ok(mem): Result<HGLOBAL, _> = GlobalAlloc(GMEM_MOVEABLE, size) else {
            return false;
        };
        let p = GlobalLock(mem) as *mut u8;
        if p.is_null() {
            return false;
        }
        std::ptr::copy_nonoverlapping(header.as_ptr() as *const u8, p, 20);
        std::ptr::copy_nonoverlapping(wide.as_ptr() as *const u8, p.add(20), wide.len() * 2);
        let _ = GlobalUnlock(mem);
        if OpenClipboard(None).is_err() {
            return false;
        }
        let _ = EmptyClipboard();
        let ok = SetClipboardData(CF_HDROP, Some(HANDLE(mem.0))).is_ok();
        let _ = CloseClipboard();
        ok
    }
}
