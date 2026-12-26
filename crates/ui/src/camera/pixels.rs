//! Pure-Rust webcam pixel conversion and rounded-corner scaling for the floating PiP window.
//!
//! Keeps color decoding (`RGB32`, `NV12`, `YUY2`) isolated from Media Foundation and Win32 code
//! so it is easy to inspect, test, and extend with new camera formats.

/// Native webcam frame layout produced by Media Foundation before scaling into the PiP buffer.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum PixelFormat {
    /// 32-bit BGRA/RGB32 (4 bytes per pixel; `stride` may be negative for bottom-up frames).
    Rgb32,
    /// Planar Y + interleaved UV 4:2:0 (commonly delivered by laptop webcams and capture cards).
    Nv12,
    /// Packed Y0 U0 Y1 V0 4:2:2 (universal USB webcam fallback format).
    Yuy2,
}

/// Converts a single YUV sample (BT.601 limited range) into `[b, g, r]`.
#[inline]
fn yuv_to_bgr(y: u8, u: u8, v: u8) -> [u8; 3] {
    let c = (y as i32 - 16).max(0);
    let d = u as i32 - 128;
    let e = v as i32 - 128;
    let r = (298 * c + 409 * e + 128) >> 8;
    let g = (298 * c - 100 * d - 208 * e + 128) >> 8;
    let b = (298 * c + 516 * d + 128) >> 8;
    [b.clamp(0, 255) as u8, g.clamp(0, 255) as u8, r.clamp(0, 255) as u8]
}

/// Reads a single `[b, g, r]` pixel from `src` in the given `PixelFormat`.
///
/// `stride` is the signed byte offset between consecutive rows (negative means bottom-up).
#[inline]
fn sample_bgr(src: &[u8], fmt: PixelFormat, sh: u32, stride: i32, sx: u32, sy: u32) -> [u8; 3] {
    let abs_stride = stride.unsigned_abs() as usize;
    let row = if stride < 0 { sh - 1 - sy } else { sy } as usize;
    match fmt {
        PixelFormat::Rgb32 => {
            let si = row * abs_stride + sx as usize * 4;
            if si + 2 < src.len() {
                [src[si], src[si + 1], src[si + 2]]
            } else {
                [0, 0, 0]
            }
        }
        PixelFormat::Nv12 => {
            let y_plane = abs_stride * sh as usize;
            let yi = row * abs_stride + sx as usize;
            let uvi = y_plane + (row / 2) * abs_stride + (sx as usize & !1);
            if yi < src.len() && uvi + 1 < src.len() {
                yuv_to_bgr(src[yi], src[uvi], src[uvi + 1])
            } else {
                [0, 0, 0]
            }
        }
        PixelFormat::Yuy2 => {
            let pair_x = (sx as usize) & !1;
            let base = row * abs_stride + pair_x * 2;
            if base + 3 < src.len() {
                let y = if sx & 1 == 0 { src[base] } else { src[base + 2] };
                let u = src[base + 1];
                let v = src[base + 3];
                yuv_to_bgr(y, u, v)
            } else {
                [0, 0, 0]
            }
        }
    }
}

/// Scales and horizontally mirrors a webcam frame into a premultiplied BGRA rounded-corner buffer.
pub fn blit_scaled_rounded(
    src: &[u8],
    fmt: PixelFormat,
    sw: u32,
    sh: u32,
    stride: i32,
    dst: &mut [u8],
    dw: u32,
    dh: u32,
) {
    if sw == 0 || sh == 0 || dw == 0 || dh == 0 {
        return;
    }
    let radius = (dw as f32 * 0.04).clamp(6.0, 14.0);
    let fw = dw as f32;
    let fh = dh as f32;
    for dy in 0..dh {
        let sy = (dy as u64 * sh as u64 / dh as u64) as u32;
        for dx in 0..dw {
            // Mirror horizontally so the preview feels natural like a selfie camera.
            let sx = sw - 1 - (dx as u64 * sw as u64 / dw as u64) as u32;
            let bgr = sample_bgr(src, fmt, sh, stride, sx, sy);

            // Compute anti-aliased rounded-rect coverage.
            let px = dx as f32 + 0.5;
            let py = dy as f32 + 0.5;
            let cx = if px < radius {
                radius
            } else if px > fw - radius {
                fw - radius
            } else {
                px
            };
            let cy = if py < radius {
                radius
            } else if py > fh - radius {
                fh - radius
            } else {
                py
            };
            let dist = ((px - cx).powi(2) + (py - cy).powi(2)).sqrt() - radius;
            let cov = (0.5 - dist).clamp(0.0, 1.0);
            let a = (cov * 255.0).round() as u32;

            let di = ((dy * dw + dx) * 4) as usize;
            dst[di] = ((bgr[0] as u32 * a + 127) / 255) as u8;
            dst[di + 1] = ((bgr[1] as u32 * a + 127) / 255) as u8;
            dst[di + 2] = ((bgr[2] as u32 * a + 127) / 255) as u8;
            dst[di + 3] = a as u8;
        }
    }
}
