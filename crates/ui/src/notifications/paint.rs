//! Software rendering helpers for sliding notification cards.
//!
//! Pre-rasterizes each card's glyph and Segoe UI text once into a float premultiplied buffer so
//! every animation frame only runs a cheap linear alpha blend into the persistent layered DIB.

use windows::Win32::Foundation::{COLORREF, RECT};
use windows::Win32::Graphics::Gdi::{
    ANTIALIASED_QUALITY, BI_RGB, BITMAPINFO, BITMAPINFOHEADER, CLIP_DEFAULT_PRECIS,
    CreateCompatibleDC, CreateDIBSection, CreateFontW, DEFAULT_CHARSET, DIB_RGB_COLORS,
    DT_CALCRECT, DT_END_ELLIPSIS, DT_NOPREFIX, DT_SINGLELINE, DT_VCENTER, DT_WORDBREAK,
    DeleteDC, DeleteObject, DrawTextW, FF_DONTCARE, FW_NORMAL, HDC, OUT_TT_PRECIS, SelectObject,
    SetBkMode, SetTextColor, TRANSPARENT,
};
use windows::core::w;

/// Notification card layout constants in DIPs.
pub const CARD_W: f32 = 300.0;
pub const CARD_H: f32 = 64.0;
pub const ACCENT_W: f32 = 4.0;
pub const MAX_W: f32 = 460.0;
const ICON: f32 = 36.0;
const ICON_CX: f32 = 40.0;
const TEXT_X: f32 = 74.0;
const FONT_PX: f32 = 14.0;
const PANEL_ALPHA: f32 = 0.85;
const DIM_COL: [u8; 3] = [0x8C, 0x8C, 0x8C];
const TEXT_COL: [u8; 3] = [0xEC, 0xEC, 0xEC];

/// Animation phase timings (in seconds).
pub const SLIDE_IN: f32 = 0.20;
pub const COLLAPSE: f32 = 0.16;
pub const FADE: f32 = 0.14;
pub const EXPAND: f32 = 0.16;
pub const SLIDE_OUT: f32 = 0.18;

/// Icon variant rendered on the left side of a notification card.
#[derive(Clone, Copy, Debug)]
pub enum Glyph {
    Record,
    Replay,
    Screenshot,
    Mic { muted: bool },
    Camera { on: bool },
    Error,
}

/// Visual state of the card during a single animation frame.
#[derive(Clone, Copy, PartialEq)]
pub struct Look {
    pub bar_off: f32,
    pub bar_w: f32,
    pub panel: bool,
    pub content: f32,
}

pub const SHOWN: Look = Look { bar_off: 0.0, bar_w: ACCENT_W, panel: true, content: 1.0 };

fn ease_out(t: f32) -> f32 {
    1.0 - (1.0 - t).powi(3)
}

fn ease_in_out(t: f32) -> f32 {
    if t < 0.5 {
        4.0 * t * t * t
    } else {
        1.0 - (-2.0 * t + 2.0).powi(3) / 2.0
    }
}

/// Computes the entry animation state at elapsed time `t` (returns `None` when settled).
pub fn look_in(t: f32, w: f32) -> Option<Look> {
    if t < SLIDE_IN {
        Some(Look { bar_off: 1.0 - ease_out(t / SLIDE_IN), bar_w: w, panel: false, content: 0.0 })
    } else if t < SLIDE_IN + COLLAPSE {
        let k = ease_in_out((t - SLIDE_IN) / COLLAPSE);
        Some(Look { bar_off: 0.0, bar_w: w + (ACCENT_W - w) * k, panel: true, content: 0.0 })
    } else if t < SLIDE_IN + COLLAPSE + FADE {
        Some(Look {
            bar_off: 0.0,
            bar_w: ACCENT_W,
            panel: true,
            content: (t - SLIDE_IN - COLLAPSE) / FADE,
        })
    } else {
        None
    }
}

/// Computes the exit animation state at elapsed time `t` (returns `None` when fully hidden).
pub fn look_out(t: f32, w: f32) -> Option<Look> {
    if t < EXPAND {
        Some(Look {
            bar_off: 0.0,
            bar_w: ACCENT_W + (w - ACCENT_W) * ease_in_out(t / EXPAND),
            panel: true,
            content: 0.0,
        })
    } else if t < EXPAND + SLIDE_OUT {
        let k = (t - EXPAND) / SLIDE_OUT;
        Some(Look { bar_off: k * k * k, bar_w: w, panel: false, content: 0.0 })
    } else {
        None
    }
}

/// Pre-rendered notification card holding its static icon + text layer and theme accent color.
pub struct Card {
    pub w: usize,
    pub h: usize,
    pub scale: f32,
    pub w_dip: f32,
    pub accent: [u8; 3],
    content: Vec<[f32; 4]>,
}

impl Card {
    /// Rasterizes `text` and `glyph` using the active theme `accent` color (including errors).
    pub fn new(text: &str, glyph: Glyph, is_error: bool, is_dim: bool, accent: [u8; 3], scale: f32) -> Self {
        let (w_dip, h_dip) = if is_error {
            let (tw, th) = measure(text, scale, (MAX_W - TEXT_X - 18.0) * scale);
            ((TEXT_X + tw / scale + 18.0).clamp(CARD_W, MAX_W), (th / scale + 28.0).max(CARD_H))
        } else {
            (CARD_W, CARD_H)
        };
        let (w, h) = ((w_dip * scale).round() as usize, (h_dip * scale).round() as usize);
        let mut content = vec![[0.0f32; 4]; w * h];
        let cy = h_dip / 2.0;
        let glyph_col = if is_dim { DIM_COL } else { accent };
        draw_glyph(&mut content, w, h, scale, cy, glyph_col, glyph);
        draw_text(&mut content, w, h, scale, text, is_error);
        Self { w, h, scale, w_dip, accent, content }
    }

    /// Composites the panel backdrop, faded content buffer, and animated accent bar into `out`.
    pub fn compose_into(&self, look: Look, out: &mut [u8]) {
        let bar_x0 = look.bar_off * self.w as f32;
        let bar_x1 = bar_x0 + look.bar_w * self.scale;
        let a_col = self.accent.map(|v| v as f32 / 255.0);
        for y in 0..self.h {
            let row_off = y * self.w;
            for x in 0..self.w {
                let i = row_off + x;
                let mut px = if look.panel { [0.0, 0.0, 0.0, PANEL_ALPHA] } else { [0.0; 4] };
                if look.content > 0.0 {
                    let s = self.content[i];
                    let sa = s[3] * look.content;
                    if sa > 0.0 {
                        let inv = 1.0 - sa;
                        px = [
                            s[0] * look.content + px[0] * inv,
                            s[1] * look.content + px[1] * inv,
                            s[2] * look.content + px[2] * inv,
                            sa + px[3] * inv,
                        ];
                    }
                }
                let fx = x as f32;
                let cov = ((fx + 1.0).min(bar_x1) - fx.max(bar_x0)).clamp(0.0, 1.0);
                if cov > 0.0 {
                    let inv = 1.0 - cov;
                    px = [
                        a_col[2] * cov + px[0] * inv,
                        a_col[1] * cov + px[1] * inv,
                        a_col[0] * cov + px[2] * inv,
                        cov + px[3] * inv,
                    ];
                }
                let o = i * 4;
                out[o] = (px[0] * 255.0 + 0.5).clamp(0.0, 255.0) as u8;
                out[o + 1] = (px[1] * 255.0 + 0.5).clamp(0.0, 255.0) as u8;
                out[o + 2] = (px[2] * 255.0 + 0.5).clamp(0.0, 255.0) as u8;
                out[o + 3] = (px[3] * 255.0 + 0.5).clamp(0.0, 255.0) as u8;
            }
        }
    }
}

fn over(dst: &mut [f32; 4], rgb: [u8; 3], a: f32) {
    let s = [rgb[2], rgb[1], rgb[0]].map(|v| v as f32 / 255.0 * a);
    for k in 0..3 {
        dst[k] = s[k] + dst[k] * (1.0 - a);
    }
    dst[3] = a + dst[3] * (1.0 - a);
}

fn point_in_tri(px: f32, py: f32, a: (f32, f32), b: (f32, f32), c: (f32, f32)) -> bool {
    let s = |p1: (f32, f32), p2: (f32, f32), p3: (f32, f32)| {
        (p1.0 - p3.0) * (p2.1 - p3.1) - (p2.0 - p3.0) * (p1.1 - p3.1)
    };
    let d1 = s((px, py), a, b);
    let d2 = s((px, py), b, c);
    let d3 = s((px, py), c, a);
    !((d1 < 0.0 || d2 < 0.0 || d3 < 0.0) && (d1 > 0.0 || d2 > 0.0 || d3 > 0.0))
}

fn sd_cap(px: f32, py: f32, ax: f32, ay: f32, bx: f32, by: f32, r: f32) -> f32 {
    let (pax, pay, bax, bay) = (px - ax, py - ay, bx - ax, by - ay);
    let h = ((pax * bax + pay * bay) / (bax * bax + bay * bay)).clamp(0.0, 1.0);
    ((pax - bax * h).powi(2) + (pay - bay * h).powi(2)).sqrt() - r
}

fn draw_glyph(buf: &mut [[f32; 4]], w: usize, h: usize, scale: f32, cy: f32, rgb: [u8; 3], glyph: Glyph) {
    let inside = |x: f32, y: f32| -> bool {
        let u = (x + 16.0) / 32.0;
        let v = (y + 16.0) / 32.0;
        let r = (x * x + y * y).sqrt();
        match glyph {
            Glyph::Error => {
                let ring = (r - 11.5).abs() < 1.3;
                let bar = x.abs() < 1.4 && (-6.2..=2.0).contains(&y);
                let dot = x * x + (y - 5.0).powi(2) < 1.6f32.powi(2);
                ring || bar || dot
            }
            Glyph::Record => {
                let rx = u * 100.0 - 1.0;
                let ry = v * 100.0 - 3.5;
                let dx = rx - 46.5;
                let dy = ry - 46.5;
                let dist = (dx * dx + dy * dy).sqrt();
                let mut ang = dy.atan2(dx).to_degrees();
                if ang < 0.0 {
                    ang += 360.0;
                }
                let arc = (dist - 41.5).abs() <= 5.0 && ang >= 112.0;
                let arrow = point_in_tri(rx, ry, (76.0, 45.5), (98.0, 45.5), (76.0, 64.5));
                let tail = ((rx - 30.95).powi(2) + (ry - 84.98).powi(2)).sqrt() <= 7.5;
                let dot = dist <= 16.5;
                arc || arrow || tail || dot
            }
            Glyph::Replay => {
                let rx = u * 110.0 - 10.5;
                let ry = v * 110.0 - 0.5;
                let dx = rx - 44.5;
                let dy = ry - 54.5;
                let dist = (dx * dx + dy * dy).sqrt();
                let mut ang = dy.atan2(dx).to_degrees();
                if ang < 0.0 {
                    ang += 360.0;
                }
                let on_ring = (dist - 39.5).abs() <= 5.0;
                let left_arc = on_ring && (100.0..=262.0).contains(&ang);
                let right_arc = on_ring && (ang >= 280.0 || ang <= 82.0);
                let top_arr = point_in_tri(rx, ry, (36.85, 0.04), (55.84, 13.02), (41.16, 30.73));
                let bot_arr = point_in_tri(rx, ry, (52.15, 108.96), (33.16, 95.98), (47.84, 78.27));
                let dot = dist <= 16.5;
                left_arc || right_arc || top_arr || bot_arr || dot
            }
            Glyph::Screenshot => {
                let dx = u - 0.5;
                let dy = v - 0.5;
                let dist = (dx * dx + dy * dy).sqrt();
                let mut ang = dy.atan2(dx).to_degrees();
                if ang < 0.0 {
                    ang += 360.0;
                }
                let q = ang % 90.0;
                let on_arc = (dist - 0.39).abs() <= 0.055 && (17.0..=73.0).contains(&q);
                let dot = dist <= 0.16;
                on_arc || dot
            }
            Glyph::Mic { muted } => {
                let capsule = sd_cap(u, v, 0.5, 0.22, 0.5, 0.48, 0.14) <= 0.0;
                let cd = ((u - 0.5).powi(2) + (v - 0.48).powi(2)).sqrt();
                let cradle = v >= 0.46 && (cd - 0.24).abs() <= 0.036;
                let stem = (u - 0.5).abs() <= 0.04 && (0.72..=0.87).contains(&v);
                let base = (v - 0.87).abs() <= 0.04 && (u - 0.5).abs() <= 0.18;
                let mut on = capsule || cradle || stem || base;
                if muted {
                    let ds = sd_cap(u, v, 0.16, 0.84, 0.84, 0.16, 0.038);
                    if ds <= 0.04 {
                        on = ds <= 0.0;
                    }
                }
                on
            }
            Glyph::Camera { on: cam_on } => {
                let body = (0.12..=0.68).contains(&u) && (0.28..=0.72).contains(&v);
                let lens = (0.70..=0.90).contains(&u) && (v - 0.5).abs() <= (u - 0.66) * 0.90;
                let mut on = body || lens;
                if !cam_on {
                    let ds = sd_cap(u, v, 0.15, 0.83, 0.85, 0.17, 0.038);
                    if ds <= 0.04 {
                        on = ds <= 0.0;
                    }
                }
                on
            }
        }
    };
    let (cx_px, cy_px) = (ICON_CX * scale, cy * scale);
    let half = ICON / 2.0 * scale;
    let (x0, x1) = ((cx_px - half).floor().max(0.0) as usize, ((cx_px + half).ceil() as usize).min(w));
    let (y0, y1) = ((cy_px - half).floor().max(0.0) as usize, ((cy_px + half).ceil() as usize).min(h));
    for y in y0..y1 {
        for x in x0..x1 {
            let mut hits = 0;
            for sy in 0..4 {
                for sx in 0..4 {
                    let gx = (x as f32 + (sx as f32 + 0.5) / 4.0 - cx_px) / scale;
                    let gy = (y as f32 + (sy as f32 + 0.5) / 4.0 - cy_px) / scale;
                    hits += inside(gx, gy) as u32;
                }
            }
            if hits > 0 {
                over(&mut buf[y * w + x], rgb, hits as f32 / 16.0);
            }
        }
    }
}

fn with_dib<R>(w: usize, h: usize, scale: f32, f: impl FnOnce(HDC, &mut [u8]) -> R) -> R {
    unsafe {
        let dc = CreateCompatibleDC(None);
        let bmi = BITMAPINFO {
            bmiHeader: BITMAPINFOHEADER {
                biSize: size_of::<BITMAPINFOHEADER>() as u32,
                biWidth: w.max(1) as i32,
                biHeight: -(h.max(1) as i32),
                biPlanes: 1,
                biBitCount: 32,
                biCompression: BI_RGB.0,
                ..Default::default()
            },
            ..Default::default()
        };
        let mut bits = std::ptr::null_mut();
        let bmp = CreateDIBSection(Some(dc), &bmi, DIB_RGB_COLORS, &mut bits, None, 0)
            .expect("CreateDIBSection");
        let old = SelectObject(dc, bmp.into());
        let f_ = CreateFontW(
            -(FONT_PX * scale).round() as i32,
            0,
            0,
            0,
            FW_NORMAL.0 as i32,
            0,
            0,
            0,
            DEFAULT_CHARSET,
            OUT_TT_PRECIS,
            CLIP_DEFAULT_PRECIS,
            ANTIALIASED_QUALITY,
            FF_DONTCARE.0 as u32,
            w!("Segoe UI"),
        );
        let old_font = SelectObject(dc, f_.into());
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, COLORREF(0x00FF_FFFF));
        let px = std::slice::from_raw_parts_mut(bits as *mut u8, w.max(1) * h.max(1) * 4);
        let r = f(dc, px);
        SelectObject(dc, old_font);
        SelectObject(dc, old);
        let _ = DeleteObject(f_.into());
        let _ = DeleteObject(bmp.into());
        let _ = DeleteDC(dc);
        r
    }
}

fn measure(text: &str, scale: f32, max_w: f32) -> (f32, f32) {
    let mut wide: Vec<u16> = text.encode_utf16().collect();
    with_dib(1, 1, scale, |dc, _| {
        let mut r = RECT { left: 0, top: 0, right: max_w as i32, bottom: 0 };
        unsafe { DrawTextW(dc, &mut wide, &mut r, DT_CALCRECT | DT_WORDBREAK | DT_NOPREFIX) };
        ((r.right - r.left) as f32, (r.bottom - r.top) as f32)
    })
}

fn draw_text(buf: &mut [[f32; 4]], w: usize, h: usize, scale: f32, text: &str, wrap: bool) {
    let mut wide: Vec<u16> = text.encode_utf16().collect();
    with_dib(w, h, scale, |dc, px| {
        let left = (TEXT_X * scale) as i32;
        let right = w as i32 - (14.0 * scale) as i32;
        unsafe {
            if wrap {
                let (_, th) = measure(text, scale, (right - left) as f32);
                let top = ((h as f32 - th) / 2.0).round() as i32;
                let mut r = RECT { left, top, right, bottom: top + th as i32 };
                DrawTextW(dc, &mut wide, &mut r, DT_WORDBREAK | DT_NOPREFIX);
            } else {
                let mut r = RECT { left, top: 0, right, bottom: h as i32 };
                DrawTextW(
                    dc,
                    &mut wide,
                    &mut r,
                    DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX,
                );
            }
        }
        for (i, d) in buf.iter_mut().enumerate() {
            let cov = px[i * 4..i * 4 + 3].iter().copied().max().unwrap_or(0) as f32 / 255.0;
            if cov > 0.0 {
                over(d, TEXT_COL, cov);
            }
        }
    });
}
