//! Video capture submenu (draggable sliders for Replay length, Bit rate / CQP).

use std::rc::Rc;

use amberplay_core::config::{CaptureMode, ColorMatrix, ColorRange, NvencPreset, RateControlMode, VideoCodec};
use gpui_kit::*;

use crate::app::{Overlay, Ui};
use crate::front::Geo;

impl Overlay {
    pub(super) fn sub_video(&self, g: Geo, ui: Ui, cx: &mut Context<Self>) -> Div {
        let v = self.cfg.read().video.clone();
        let secs = v.replay_seconds;
        let mbps = (v.bitrate_kbps / 1000).max(1);
        let q_mode = if self.video_quality_custom {
            "custom"
        } else {
            match (v.bitrate_kbps, v.fps) {
                (8000, 30) => "low",
                (16000, 60) => "med",
                (30000, 60) => "high",
                _ => "custom",
            }
        };
        let cap_id = match v.capture_mode {
            CaptureMode::Auto => "auto",
            CaptureMode::ForceWgc => "wgc",
            CaptureMode::ForceDxgi => "dxgi",
            CaptureMode::SpecificWindow => "window",
        };
        let codec_id = match v.codec {
            VideoCodec::H264 => "h264",
            VideoCodec::Hevc => "hevc",
            VideoCodec::Av1 => "av1",
            VideoCodec::Auto => "auto",
        };
        let preset_id = match v.nvenc_preset {
            NvencPreset::P1 => "p1",
            NvencPreset::P2 => "p2",
            NvencPreset::P3 => "p3",
            NvencPreset::P4 => "p4",
            NvencPreset::P5 => "p5",
            NvencPreset::P6 => "p6",
            NvencPreset::P7 => "p7",
        };

        div()
            .w_full()
            .flex()
            .flex_col()
            .gap(g.l(16.0))
            .child(
                div()
                    .w_full()
                    .flex()
                    .flex_col()
                    .child(self.field_label(g, "Instant Replay length:"))
                    .child(self.slider(
                        g,
                        ui,
                        "rp-len",
                        (secs.saturating_sub(5) as f32) / (1200.0 - 5.0),
                        format!("{}m {}s", secs / 60, secs % 60),
                        cx,
                    )),
            )
            .child(
                div()
                    .w_full()
                    .flex()
                    .flex_col()
                    .child(self.field_label(g, "Quality:"))
                    .child(
                        div()
                            .w_full()
                            .flex()
                            .gap(g.l(4.0))
                            .child(self.seg_btn(g, ui, ElementId::Name("q-low".into()), "Low", q_mode == "low", |this, cx| {
                                this.video_quality_custom = false;
                                this.edit(cx, |c| { c.video.bitrate_kbps = 8000; c.video.fps = 30; });
                            }, cx))
                            .child(self.seg_btn(g, ui, ElementId::Name("q-med".into()), "Medium", q_mode == "med", |this, cx| {
                                this.video_quality_custom = false;
                                this.edit(cx, |c| { c.video.bitrate_kbps = 16000; c.video.fps = 60; });
                            }, cx))
                            .child(self.seg_btn(g, ui, ElementId::Name("q-high".into()), "High", q_mode == "high", |this, cx| {
                                this.video_quality_custom = false;
                                this.edit(cx, |c| { c.video.bitrate_kbps = 30000; c.video.fps = 60; });
                            }, cx))
                            .child(self.seg_btn(g, ui, ElementId::Name("q-cus".into()), "Custom", q_mode == "custom", |this, cx| {
                                this.video_quality_custom = true;
                                cx.notify();
                            }, cx)),
                    ),
            )
            .child(
                div()
                    .w_full()
                    .flex()
                    .gap(g.l(16.0))
                    .child(div().flex_1().flex().flex_col().child(self.field_label(g, "Capture mode:")).child(self.combo(
                        g, ui, "cap_mode",
                        vec![("auto".into(), "Auto (DXGI ↔ WGC)".into()), ("wgc".into(), "WGC (Game / dGPU)".into()), ("dxgi".into(), "DXGI (Desktop)".into()), ("window".into(), "Specific window".into())],
                        cap_id,
                        Rc::new(|this, id, cx| this.edit(cx, |c| c.video.capture_mode = match id.as_str() { "wgc" => CaptureMode::ForceWgc, "dxgi" => CaptureMode::ForceDxgi, "window" => CaptureMode::SpecificWindow, _ => CaptureMode::Auto })),
                        cx,
                    )))
                    .child(div().flex_1().flex().flex_col().child(self.field_label(g, "Frame rate:")).child(self.combo(
                        g, ui, "fps_pick",
                        vec![("30".into(), "30 FPS".into()), ("60".into(), "60 FPS".into()), ("90".into(), "90 FPS".into()), ("120".into(), "120 FPS".into()), ("144".into(), "144 FPS".into()), ("240".into(), "240 FPS".into())],
                        &v.fps.to_string(),
                        Rc::new(|this, id, cx| {
                            if let Ok(f) = id.parse::<u32>() {
                                this.video_quality_custom = true;
                                this.edit(cx, |c| c.video.fps = f);
                            }
                        }),
                        cx,
                    ))),
            )
            .child(
                div()
                    .w_full()
                    .flex()
                    .flex_col()
                    .child(self.field_label(g, if v.rate_control == RateControlMode::Cqp { "CQP quality:" } else { "Bit rate:" }))
                    .child(if v.rate_control == RateControlMode::Cqp {
                        self.slider(g, ui, "cqp-br", (v.cqp_quality.saturating_sub(1) as f32) / 99.0, format!("{}%", v.cqp_quality), cx)
                    } else {
                        self.slider(g, ui, "vid-br", (mbps.saturating_sub(1) as f32) / (130.0 - 1.0), format!("{mbps} Mbps"), cx)
                    }),
            )
            .child(
                div()
                    .w_full()
                    .flex()
                    .gap(g.l(16.0))
                    .child(div().flex_1().flex().flex_col().child(self.field_label(g, "Codec:")).child(self.combo(
                        g, ui, "v_codec",
                        vec![("h264".into(), "H.264 (AVC)".into()), ("hevc".into(), "H.265 (HEVC)".into()), ("av1".into(), "AV1".into()), ("auto".into(), "Auto".into())],
                        codec_id,
                        Rc::new(|this, id, cx| this.edit(cx, |c| c.video.codec = match id.as_str() { "hevc" => VideoCodec::Hevc, "av1" => VideoCodec::Av1, "auto" => VideoCodec::Auto, _ => VideoCodec::H264 })),
                        cx,
                    )))
                    .child(div().flex_1().flex().flex_col().child(self.field_label(g, "NVENC preset:")).child(self.combo(
                        g, ui, "nv_preset",
                        vec![("p1".into(), "P1".into()), ("p2".into(), "P2".into()), ("p3".into(), "P3".into()), ("p4".into(), "P4".into()), ("p5".into(), "P5".into()), ("p6".into(), "P6".into()), ("p7".into(), "P7".into())],
                        preset_id,
                        Rc::new(|this, id, cx| this.edit(cx, |c| c.video.nvenc_preset = match id.as_str() { "p1" => NvencPreset::P1, "p2" => NvencPreset::P2, "p3" => NvencPreset::P3, "p5" => NvencPreset::P5, "p6" => NvencPreset::P6, "p7" => NvencPreset::P7, _ => NvencPreset::P4 })),
                        cx,
                    ))),
            )
            .child(
                div()
                    .w_full()
                    .flex()
                    .gap(g.l(4.0))
                    .child(self.seg_btn(g, ui, ElementId::Name("rc-vbr".into()), "VBR", v.rate_control == RateControlMode::Vbr, |this, cx| this.edit(cx, |c| c.video.rate_control = RateControlMode::Vbr), cx))
                    .child(self.seg_btn(g, ui, ElementId::Name("rc-cbr".into()), "CBR", v.rate_control == RateControlMode::Cbr, |this, cx| this.edit(cx, |c| c.video.rate_control = RateControlMode::Cbr), cx))
                    .child(self.seg_btn(g, ui, ElementId::Name("rc-cqp".into()), "CQP", v.rate_control == RateControlMode::Cqp, |this, cx| this.edit(cx, |c| c.video.rate_control = RateControlMode::Cqp), cx)),
            )
            .child(
                div()
                    .w_full()
                    .flex()
                    .gap(g.l(4.0))
                    .child(self.seg_btn(g, ui, ElementId::Name("cr-lim".into()), "Limited", v.color_range == ColorRange::Limited, |this, cx| this.edit(cx, |c| c.video.color_range = ColorRange::Limited), cx))
                    .child(self.seg_btn(g, ui, ElementId::Name("cr-full".into()), "Full", v.color_range == ColorRange::Full, |this, cx| this.edit(cx, |c| c.video.color_range = ColorRange::Full), cx))
                    .child(self.seg_btn(g, ui, ElementId::Name("cm-709".into()), "BT.709", v.color_matrix == ColorMatrix::Bt709, |this, cx| this.edit(cx, |c| c.video.color_matrix = ColorMatrix::Bt709), cx))
                    .child(self.seg_btn(g, ui, ElementId::Name("cm-601".into()), "BT.601", v.color_matrix == ColorMatrix::Bt601, |this, cx| this.edit(cx, |c| c.video.color_matrix = ColorMatrix::Bt601), cx)),
            )
            .child(self.toggle_row(g, ui, "cur-tog", "Capture cursor", v.capture_cursor, |this, cx| this.edit(cx, |c| c.video.capture_cursor = !c.video.capture_cursor), cx))
    }
}
