//! Audio submenu (up to 6 tracks: desktop, mic, running apps).

use std::rc::Rc;

use amberplay_core::config::{AudioSourceKind, AudioTrackConfig};
use gpui_kit::prelude::FluentBuilder as _;
use gpui_kit::*;

use crate::app::{Overlay, Ui};
use crate::front::Geo;
use crate::settings::widgets;
use crate::theme::{self, rgba8};

impl Overlay {
    pub(super) fn sub_audio(&self, g: Geo, ui: Ui, cx: &mut Context<Self>) -> Div {
        let a = self.cfg.read().audio.clone();
        let mut col = div().w_full().flex().flex_col().gap(g.l(10.0));
        col = col.child(self.toggle_row(g, ui, "aud-mute", "Mute microphone", a.mic_muted, |this, cx| {
            let m = {
                let mut c = this.cfg.write();
                c.audio.mic_muted = !c.audio.mic_muted;
                let _ = c.save();
                c.audio.mic_muted
            };
            this.send(amberplay_core::EngineCommand::SetMicMuted(m));
            cx.notify();
        }, cx));
        col = col.child(self.toggle_row(g, ui, "aud-mix", "Single mixed track", a.mix_single_track, |this, cx| {
            this.edit(cx, |c| c.audio.mix_single_track = !c.audio.mix_single_track);
        }, cx));

        let mut opts = vec![
            ("desktop".into(), "Desktop audio".into()),
            ("mic".into(), "Microphone".into()),
        ];
        for app in &self.audio_apps {
            opts.push((format!("app:{app}"), app.clone()));
        }
        col = col.child(
            div()
                .w_full()
                .flex()
                .gap(g.l(8.0))
                .mt(g.l(6.0))
                .when(a.tracks.len() < 6, |d| {
                    d.child(div().flex_1().child(self.combo(
                        g,
                        ui,
                        "add_track",
                        opts,
                        "+ Add track",
                        Rc::new(|this, id, cx| {
                            let tr = if id == "desktop" {
                                AudioTrackConfig::default()
                            } else if id == "mic" {
                                AudioTrackConfig::default_mic()
                            } else if let Some(app) = id.strip_prefix("app:") {
                                AudioTrackConfig {
                                    name: app.to_string(),
                                    source: AudioSourceKind::App,
                                    app_target: app.to_string(),
                                    volume: 1.0,
                                    muted: false,
                                    is_ptt_controlled: false,
                                }
                            } else {
                                return;
                            };
                            this.edit(cx, |c| {
                                if c.audio.tracks.len() < 6 {
                                    c.audio.tracks.push(tr);
                                }
                            });
                        }),
                        cx,
                    )))
                })
                .child(div().w(g.l(100.0)).child(self.seg_btn(g, ui, ElementId::Name("aud-ref".into()), "Refresh", false, |this, cx| this.refresh_audio(cx), cx))),
        );

        for (idx, t) in a.tracks.iter().enumerate() {
            let pct = (t.volume * 100.0).round() as i32;
            col = col.child(
                div()
                    .w_full()
                    .p(g.l(10.0))
                    .bg(widgets::ctrl_bg())
                    .border(px(1.0))
                    .border_color(rgba8(50, 56, 64, 255))
                    .flex()
                    .items_center()
                    .justify_between()
                    .gap(g.l(8.0))
                    .child(div().flex_1().min_w_0().text_size(g.font(13.5)).text_color(theme::white()).truncate().child(format!("T{} · {}", idx + 1, t.name)))
                    .child(div().w(g.l(58.0)).child(self.seg_btn(g, ui, ("am", idx).into(), "Mute", t.muted, move |this, cx| this.edit(cx, |c| if let Some(tr) = c.audio.tracks.get_mut(idx) { tr.muted = !tr.muted; }), cx)))
                    .child(div().w(g.l(52.0)).child(self.seg_btn(g, ui, ("ap", idx).into(), "PTT", t.is_ptt_controlled, move |this, cx| this.edit(cx, |c| if let Some(tr) = c.audio.tracks.get_mut(idx) { tr.is_ptt_controlled = !tr.is_ptt_controlled; }), cx)))
                    .child(div().w(g.l(46.0)).text_size(g.font(12.5)).text_color(widgets::muted()).child(format!("{pct}%")))
                    .child(div().w(g.l(36.0)).child(self.seg_btn(g, ui, ("ar", idx).into(), "×", false, move |this, cx| this.edit(cx, |c| if idx < c.audio.tracks.len() { c.audio.tracks.remove(idx); }), cx))),
            );
        }
        col
    }
}
