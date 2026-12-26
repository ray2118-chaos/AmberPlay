//! runitback / gpu-screen-recorder-ui theme (GPL-3.0-only):
//! sizes are fractions of overlay height in physical pixels, icons are PNGs tinted on demand.

use std::collections::HashMap;
use std::sync::{Arc, Mutex, OnceLock};

use gpui_kit::*;

#[derive(Clone, Copy)]
pub struct Colors {
    pub tint: Rgba,
    #[allow(dead_code)]
    pub page_bg: Rgba,
    #[allow(dead_code)]
    pub panel_bg: Rgba,
    #[allow(dead_code)]
    pub widget_bg: Rgba,
    pub text: Rgba,
}

pub fn rgba8(r: u8, g: u8, b: u8, a: u8) -> Rgba {
    Rgba { r: r as f32 / 255.0, g: g as f32 / 255.0, b: b as f32 / 255.0, a: a as f32 / 255.0 }
}

pub fn amberplay_red() -> Rgba {
    rgba8(229, 57, 53, 255)
}

pub fn parse_hex_rgb(hex: &str) -> [u8; 3] {
    let s = hex.trim().trim_start_matches('#');
    if s.len() == 6 {
        if let (Ok(r), Ok(g), Ok(b)) = (
            u8::from_str_radix(&s[0..2], 16),
            u8::from_str_radix(&s[2..4], 16),
            u8::from_str_radix(&s[4..6], 16),
        ) {
            return [r, g, b];
        }
    }
    [229, 57, 53]
}

pub fn accent_from_hex(hex: &str) -> Rgba {
    let [r, g, b] = parse_hex_rgb(hex);
    rgba8(r, g, b, 255)
}

pub fn with_alpha(c: Rgba, a: u8) -> Rgba {
    Rgba { r: c.r, g: c.g, b: c.b, a: a as f32 / 255.0 }
}

pub fn brighten(c: Rgba, amt: f32) -> Rgba {
    Rgba {
        r: (c.r + amt).min(1.0),
        g: (c.g + amt).min(1.0),
        b: (c.b + amt).min(1.0),
        a: c.a,
    }
}

pub fn colors(tint: Rgba) -> Colors {
    Colors {
        tint,
        page_bg: rgba8(38, 43, 47, 255),
        panel_bg: rgba8(25, 30, 34, 255),
        widget_bg: rgba8(0, 0, 0, 120),
        text: rgba8(255, 255, 255, 255),
    }
}

#[derive(Clone, Copy)]
pub struct Scale {
    /// Window height in physical pixels.
    pub h: f32,
    /// Physical pixels per logical pixel.
    pub sf: f32,
}

impl Scale {
    pub fn new(window: &Window) -> Self {
        let vp = window.viewport_size();
        let sf = window.scale_factor();
        Self { h: f32::from(vp.height) * sf, sf }
    }
}

pub const FONT: &str = "Segoe UI";

macro_rules! icons {
    ($($name:ident),* $(,)?) => {
        #[allow(non_camel_case_types, dead_code)]
        #[derive(Clone, Copy, PartialEq, Eq, Hash, Debug)]
        pub enum Icon { $($name),* }
        impl Icon {
            fn bytes(self) -> &'static [u8] {
                match self { $(Icon::$name => include_bytes!(concat!("../assets/gsr/", stringify!($name), ".png")),)* }
            }
        }
    };
}

icons!(pause, play, save, stop, tray_idle, tray_paused, tray_recording);

struct Decoded {
    rgba: image::RgbaImage,
}

fn decoded(icon: Icon) -> &'static Decoded {
    static CACHE: OnceLock<Mutex<HashMap<Icon, &'static Decoded>>> = OnceLock::new();
    let mut map = CACHE.get_or_init(Default::default).lock().unwrap();
    map.entry(icon).or_insert_with(|| {
        let rgba = image::load_from_memory(icon.bytes())
            .map(|i| i.to_rgba8())
            .unwrap_or_else(|_| image::RgbaImage::new(1, 1));
        Box::leak(Box::new(Decoded { rgba }))
    })
}

pub fn aspect(icon: Icon) -> f32 {
    let d = &decoded(icon).rgba;
    d.width() as f32 / d.height().max(1) as f32
}

pub fn image(icon: Icon, color: Rgba) -> Arc<Image> {
    static CACHE: OnceLock<Mutex<HashMap<(Icon, [u8; 4]), Arc<Image>>>> = OnceLock::new();
    let key = [color.r, color.g, color.b, color.a].map(|v| (v * 255.0).round() as u8);
    let mut map = CACHE.get_or_init(Default::default).lock().unwrap();
    map.entry((icon, key))
        .or_insert_with(|| {
            let mut img = decoded(icon).rgba.clone();
            if key != [255; 4] {
                for p in img.pixels_mut() {
                    for c in 0..4 {
                        p.0[c] = ((p.0[c] as u16 * key[c] as u16) / 255) as u8;
                    }
                }
            }
            let mut png = Vec::new();
            let _ = img.write_to(&mut std::io::Cursor::new(&mut png), image::ImageFormat::Png);
            Arc::new(Image::from_bytes(ImageFormat::Png, png))
        })
        .clone()
}

pub fn icon(icon: Icon, height: Pixels, color: Rgba) -> Img {
    img(image(icon, color)).h(height).w(height * aspect(icon)).flex_none()
}

pub fn white() -> Rgba {
    rgba8(255, 255, 255, 255)
}
