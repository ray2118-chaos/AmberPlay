//! MP4 (ISO BMFF) muxer for H.264, HEVC, and AV1 video streams plus AAC audio tracks.
//!
//! Supports two output modes:
//! - `Mp4Writer`: standard non-fragmented MP4 (used for Instant Replay saves).
//! - `FragmentedMp4Writer`: crash-safe fMP4 flushing `moof`+`mdat` fragments on every keyframe (~1 s),
//!   plus configurable `colr` nclx matrix & range metadata (BT.709/BT.601, limited/full).

use std::io::{self, Seek, SeekFrom, Write};

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum VideoCodec {
    H264,
    Hevc,
    Av1,
}

impl VideoCodec {
    fn sample_entry(self) -> &'static [u8; 4] {
        match self {
            VideoCodec::H264 => b"avc1",
            VideoCodec::Hevc => b"hvc1",
            VideoCodec::Av1 => b"av01",
        }
    }

    fn config_box(self) -> &'static [u8; 4] {
        match self {
            VideoCodec::H264 => b"avcC",
            VideoCodec::Hevc => b"hvcC",
            VideoCodec::Av1 => b"av1C",
        }
    }
}

/// Colour signaling written to the MP4 `colr nclx` box.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct ColorInfo {
    /// 1 = BT.709, 6 = BT.601 (SMPTE 170M).
    pub primaries: u16,
    pub transfer: u16,
    pub matrix: u16,
    pub full_range: bool,
}

impl Default for ColorInfo {
    fn default() -> Self {
        Self::bt709(false)
    }
}

impl ColorInfo {
    pub const fn bt709(full_range: bool) -> Self {
        Self { primaries: 1, transfer: 1, matrix: 1, full_range }
    }

    pub const fn bt601(full_range: bool) -> Self {
        Self { primaries: 1, transfer: 1, matrix: 6, full_range }
    }
}

#[derive(Clone, Debug, PartialEq)]
pub enum TrackKind {
    Video { codec: VideoCodec, width: u16, height: u16, config: Vec<u8>, color: ColorInfo },
    Audio { rate: u32, channels: u16, asc: Vec<u8>, bitrate: u32 },
}

#[derive(Clone, Debug, PartialEq)]
pub struct TrackSpec {
    pub kind: TrackKind,
    pub name: String,
}

impl TrackSpec {
    fn timescale(&self) -> u32 {
        match &self.kind {
            TrackKind::Video { .. } => 90_000,
            TrackKind::Audio { rate, .. } => *rate,
        }
    }

    fn is_video(&self) -> bool {
        matches!(self.kind, TrackKind::Video { .. })
    }
}

pub const TICKS_PER_SECOND: i64 = 10_000_000;
const MOVIE_TIMESCALE: u64 = 1000;

#[derive(Clone, Copy, Debug)]
struct SampleRec {
    offset: u64,
    size: u32,
    pts: i64,
    key: bool,
}

struct TrackState {
    spec: TrackSpec,
    samples: Vec<SampleRec>,
    last_duration: u32,
}

pub struct Mp4Writer<W: Write + Seek> {
    out: W,
    tracks: Vec<TrackState>,
    mdat_start: u64,
    pos: u64,
}

fn bx(kind: &[u8; 4], body: &[u8]) -> Vec<u8> {
    let mut v = Vec::with_capacity(8 + body.len());
    v.extend_from_slice(&(8 + body.len() as u32).to_be_bytes());
    v.extend_from_slice(kind);
    v.extend_from_slice(body);
    v
}

fn full(kind: &[u8; 4], version: u8, flags: u32, body: &[u8]) -> Vec<u8> {
    let mut b = vec![version, (flags >> 16) as u8, (flags >> 8) as u8, flags as u8];
    b.extend_from_slice(body);
    bx(kind, &b)
}

fn cat(parts: &[Vec<u8>]) -> Vec<u8> {
    parts.concat()
}

const MATRIX: [u32; 9] = [0x0001_0000, 0, 0, 0, 0x0001_0000, 0, 0, 0, 0x4000_0000];

fn matrix() -> Vec<u8> {
    MATRIX.iter().flat_map(|m| m.to_be_bytes()).collect()
}

pub fn ticks_to(ticks: i64, timescale: u32) -> i64 {
    let t = ticks as i128 * timescale as i128;
    let d = TICKS_PER_SECOND as i128;
    (if t >= 0 { (t + d / 2) / d } else { (t - d / 2) / d }) as i64
}

fn sample_entry_for(spec: &TrackSpec) -> Vec<u8> {
    match &spec.kind {
        TrackKind::Video { codec, width, height, config, color } => {
            let mut v = vec![0; 6];
            v.extend_from_slice(&1u16.to_be_bytes());
            v.extend_from_slice(&[0; 16]);
            v.extend_from_slice(&width.to_be_bytes());
            v.extend_from_slice(&height.to_be_bytes());
            v.extend_from_slice(&0x0048_0000u32.to_be_bytes());
            v.extend_from_slice(&0x0048_0000u32.to_be_bytes());
            v.extend_from_slice(&0u32.to_be_bytes());
            v.extend_from_slice(&1u16.to_be_bytes());
            let mut name = [0u8; 32];
            let label = b"AmberPlay";
            name[0] = label.len() as u8;
            name[1..1 + label.len()].copy_from_slice(label);
            v.extend_from_slice(&name);
            v.extend_from_slice(&0x0018u16.to_be_bytes());
            v.extend_from_slice(&(-1i16).to_be_bytes());
            v.extend(bx(codec.config_box(), config));
            let mut colr = b"nclx".to_vec();
            colr.extend_from_slice(&color.primaries.to_be_bytes());
            colr.extend_from_slice(&color.transfer.to_be_bytes());
            colr.extend_from_slice(&color.matrix.to_be_bytes());
            colr.push(if color.full_range { 0x80 } else { 0x00 });
            v.extend(bx(b"colr", &colr));
            bx(codec.sample_entry(), &v)
        }
        TrackKind::Audio { rate, channels, asc, bitrate } => {
            let mut v = vec![0; 6];
            v.extend_from_slice(&1u16.to_be_bytes());
            v.extend_from_slice(&[0; 8]);
            v.extend_from_slice(&channels.to_be_bytes());
            v.extend_from_slice(&16u16.to_be_bytes());
            v.extend_from_slice(&[0; 4]);
            v.extend_from_slice(&(rate << 16).to_be_bytes());
            v.extend(esds(asc, *bitrate));
            bx(b"mp4a", &v)
        }
    }
}

fn descriptor(tag: u8, body: &[u8]) -> Vec<u8> {
    let n = body.len() as u32;
    let mut v = vec![
        tag,
        0x80 | (n >> 21) as u8 & 0x7f,
        0x80 | (n >> 14) as u8 & 0x7f,
        0x80 | (n >> 7) as u8 & 0x7f,
        n as u8 & 0x7f,
    ];
    v.extend_from_slice(body);
    v
}

fn esds(asc: &[u8], bitrate: u32) -> Vec<u8> {
    let mut dcd = vec![0x40, 0x15, 0, 0x18, 0];
    dcd.extend_from_slice(&bitrate.to_be_bytes());
    dcd.extend_from_slice(&bitrate.to_be_bytes());
    dcd.extend(descriptor(5, asc));
    let mut es = vec![0, 0, 0];
    es.extend(descriptor(4, &dcd));
    es.extend(descriptor(6, &[2]));
    full(b"esds", 0, 0, &descriptor(3, &es))
}

impl<W: Write + Seek> Mp4Writer<W> {
    pub fn new(mut out: W, tracks: Vec<TrackSpec>) -> io::Result<Mp4Writer<W>> {
        let mut brands: Vec<&[u8; 4]> = vec![b"isom", b"iso2", b"mp41"];
        for t in &tracks {
            if let TrackKind::Video { codec, .. } = t.kind {
                brands.push(match codec {
                    VideoCodec::H264 => b"avc1",
                    VideoCodec::Hevc => b"hvc1",
                    VideoCodec::Av1 => b"av01",
                });
            }
        }
        let mut f = b"isom".to_vec();
        f.extend_from_slice(&0x200u32.to_be_bytes());
        for b in brands {
            f.extend_from_slice(b);
        }
        let ftyp = bx(b"ftyp", &f);
        out.write_all(&ftyp)?;
        out.write_all(&1u32.to_be_bytes())?;
        out.write_all(b"mdat")?;
        out.write_all(&0u64.to_be_bytes())?;
        let mdat_start = ftyp.len() as u64;
        Ok(Mp4Writer {
            out,
            tracks: tracks
                .into_iter()
                .map(|spec| TrackState { spec, samples: Vec::new(), last_duration: 0 })
                .collect(),
            mdat_start,
            pos: mdat_start + 16,
        })
    }

    pub fn write_sample(&mut self, track: usize, pts: i64, data: &[u8], key: bool) -> io::Result<()> {
        let t = self
            .tracks
            .get_mut(track)
            .ok_or_else(|| io::Error::new(io::ErrorKind::InvalidInput, "no such track"))?;
        let ts_pts = ticks_to(pts, t.spec.timescale());
        if let Some(last) = t.samples.last() {
            if ts_pts <= last.pts {
                return Err(io::Error::new(
                    io::ErrorKind::InvalidInput,
                    "samples must have increasing timestamps",
                ));
            }
        }
        self.out.write_all(data)?;
        t.samples.push(SampleRec { offset: self.pos, size: data.len() as u32, pts: ts_pts, key });
        self.pos += data.len() as u64;
        Ok(())
    }

    pub fn set_last_duration(&mut self, track: usize, ticks: i64) {
        if let Some(t) = self.tracks.get_mut(track) {
            t.last_duration = ticks_to(ticks, t.spec.timescale()).max(1) as u32;
        }
    }

    pub fn set_video_config(&mut self, track: usize, cfg: Vec<u8>) {
        if let Some(TrackState { spec: TrackSpec { kind: TrackKind::Video { config, .. }, .. }, .. }) =
            self.tracks.get_mut(track)
        {
            *config = cfg;
        }
    }

    pub fn sample_count(&self, track: usize) -> usize {
        self.tracks.get(track).map(|t| t.samples.len()).unwrap_or(0)
    }

    pub fn finish(mut self) -> io::Result<W> {
        let moov = self.moov();
        self.out.write_all(&moov)?;
        let end = self.out.stream_position()?;
        self.out.seek(SeekFrom::Start(self.mdat_start + 8))?;
        self.out.write_all(&(self.pos - self.mdat_start).to_be_bytes())?;
        self.out.seek(SeekFrom::Start(end))?;
        self.out.flush()?;
        Ok(self.out)
    }

    fn durations(t: &TrackState) -> Vec<u32> {
        let s = &t.samples;
        let mut d: Vec<u32> = s.windows(2).map(|w| (w[1].pts - w[0].pts) as u32).collect();
        if !s.is_empty() {
            let last = if t.last_duration > 0 {
                t.last_duration
            } else if let Some(prev) = d.last() {
                *prev
            } else if let TrackKind::Audio { .. } = t.spec.kind {
                1024
            } else {
                t.spec.timescale() / 60
            };
            d.push(last);
        }
        d
    }

    fn moov(&self) -> Vec<u8> {
        let start_ticks: Vec<Option<f64>> = self
            .tracks
            .iter()
            .map(|t| t.samples.first().map(|s| s.pts as f64 / t.spec.timescale() as f64))
            .collect();
        let zero = start_ticks.iter().flatten().cloned().fold(f64::INFINITY, f64::min);
        let zero = if zero.is_finite() { zero } else { 0.0 };
        let mut traks = Vec::new();
        let mut movie_duration = 0u64;
        for (i, t) in self.tracks.iter().enumerate() {
            let durs = Self::durations(t);
            let media_duration: u64 = durs.iter().map(|d| *d as u64).sum();
            let delay_s = start_ticks[i].map(|s| s - zero).unwrap_or(0.0);
            let delay = (delay_s * MOVIE_TIMESCALE as f64).round() as u64;
            let track_movie = media_duration * MOVIE_TIMESCALE / t.spec.timescale() as u64;
            movie_duration = movie_duration.max(delay + track_movie);
            traks.push(self.trak(i as u32 + 1, t, &durs, media_duration, delay, track_movie));
        }
        let mut mvhd = Vec::new();
        mvhd.extend_from_slice(&0u64.to_be_bytes());
        mvhd.extend_from_slice(&0u64.to_be_bytes());
        mvhd.extend_from_slice(&(MOVIE_TIMESCALE as u32).to_be_bytes());
        mvhd.extend_from_slice(&movie_duration.to_be_bytes());
        mvhd.extend_from_slice(&0x0001_0000u32.to_be_bytes());
        mvhd.extend_from_slice(&0x0100u16.to_be_bytes());
        mvhd.extend_from_slice(&[0; 10]);
        mvhd.extend_from_slice(&matrix());
        mvhd.extend_from_slice(&[0; 24]);
        mvhd.extend_from_slice(&(self.tracks.len() as u32 + 1).to_be_bytes());
        let mut body = full(b"mvhd", 1, 0, &mvhd);
        for t in traks {
            body.extend(t);
        }
        bx(b"moov", &body)
    }

    fn trak(&self, id: u32, t: &TrackState, durs: &[u32], media_duration: u64, delay: u64, track_movie: u64) -> Vec<u8> {
        let ts = t.spec.timescale();
        let mut tkhd = Vec::new();
        tkhd.extend_from_slice(&0u64.to_be_bytes());
        tkhd.extend_from_slice(&0u64.to_be_bytes());
        tkhd.extend_from_slice(&id.to_be_bytes());
        tkhd.extend_from_slice(&0u32.to_be_bytes());
        tkhd.extend_from_slice(&(delay + track_movie).to_be_bytes());
        tkhd.extend_from_slice(&[0; 8]);
        tkhd.extend_from_slice(&0u16.to_be_bytes());
        tkhd.extend_from_slice(&(if t.spec.is_video() { 0u16 } else { 1 }).to_be_bytes());
        tkhd.extend_from_slice(&(if t.spec.is_video() { 0u16 } else { 0x0100 }).to_be_bytes());
        tkhd.extend_from_slice(&0u16.to_be_bytes());
        tkhd.extend_from_slice(&matrix());
        let (w, h) = match &t.spec.kind {
            TrackKind::Video { width, height, .. } => (*width as u32, *height as u32),
            _ => (0, 0),
        };
        tkhd.extend_from_slice(&(w << 16).to_be_bytes());
        tkhd.extend_from_slice(&(h << 16).to_be_bytes());
        let first_audio = self.tracks.iter().position(|x| !x.spec.is_video());
        let default = t.spec.is_video() || first_audio == Some(id as usize - 1);
        let tkhd = full(b"tkhd", 1, if default { 3 } else { 1 }, &tkhd);

        let edts = if delay > 0 {
            let mut e = 2u32.to_be_bytes().to_vec();
            e.extend_from_slice(&delay.to_be_bytes());
            e.extend_from_slice(&(-1i64).to_be_bytes());
            e.extend_from_slice(&0x0001_0000u32.to_be_bytes());
            e.extend_from_slice(&track_movie.to_be_bytes());
            e.extend_from_slice(&0i64.to_be_bytes());
            e.extend_from_slice(&0x0001_0000u32.to_be_bytes());
            bx(b"edts", &full(b"elst", 1, 0, &e))
        } else {
            Vec::new()
        };

        let mut mdhd = Vec::new();
        mdhd.extend_from_slice(&0u64.to_be_bytes());
        mdhd.extend_from_slice(&0u64.to_be_bytes());
        mdhd.extend_from_slice(&ts.to_be_bytes());
        mdhd.extend_from_slice(&media_duration.to_be_bytes());
        mdhd.extend_from_slice(&0x55c4u16.to_be_bytes());
        mdhd.extend_from_slice(&0u16.to_be_bytes());
        let mdhd = full(b"mdhd", 1, 0, &mdhd);

        let mut hdlr = vec![0; 4];
        hdlr.extend_from_slice(if t.spec.is_video() { b"vide" } else { b"soun" });
        hdlr.extend_from_slice(&[0; 12]);
        hdlr.extend_from_slice(t.spec.name.as_bytes());
        hdlr.push(0);
        let hdlr = full(b"hdlr", 0, 0, &hdlr);

        let media_header = if t.spec.is_video() {
            full(b"vmhd", 0, 1, &[0; 8])
        } else {
            full(b"smhd", 0, 0, &[0; 4])
        };
        let dinf = bx(
            b"dinf",
            &full(b"dref", 0, 0, &cat(&[1u32.to_be_bytes().to_vec(), full(b"url ", 0, 1, &[])])),
        );
        let stbl = self.stbl(t, durs);
        let minf = bx(b"minf", &cat(&[media_header, dinf, stbl]));
        let mdia = bx(b"mdia", &cat(&[mdhd, hdlr, minf]));
        bx(b"trak", &cat(&[tkhd, edts, mdia]))
    }

    fn stbl(&self, t: &TrackState, durs: &[u32]) -> Vec<u8> {
        let stsd = full(b"stsd", 0, 0, &cat(&[1u32.to_be_bytes().to_vec(), sample_entry_for(&t.spec)]));

        let mut runs: Vec<(u32, u32)> = Vec::new();
        for d in durs {
            match runs.last_mut() {
                Some((n, v)) if v == d => *n += 1,
                _ => runs.push((1, *d)),
            }
        }
        let mut stts = (runs.len() as u32).to_be_bytes().to_vec();
        for (n, d) in &runs {
            stts.extend_from_slice(&n.to_be_bytes());
            stts.extend_from_slice(&d.to_be_bytes());
        }
        let stts = full(b"stts", 0, 0, &stts);

        let mut parts = vec![stsd, stts];
        if t.spec.is_video() && t.samples.iter().any(|s| !s.key) {
            let keys: Vec<u32> = t
                .samples
                .iter()
                .enumerate()
                .filter(|(_, s)| s.key)
                .map(|(i, _)| i as u32 + 1)
                .collect();
            let mut b = (keys.len() as u32).to_be_bytes().to_vec();
            for k in keys {
                b.extend_from_slice(&k.to_be_bytes());
            }
            parts.push(full(b"stss", 0, 0, &b));
        }

        let mut chunks: Vec<(u64, u32)> = Vec::new();
        for s in &t.samples {
            match chunks.last_mut() {
                Some((off, n)) if *off + t.samples_len_before(*off, *n) == s.offset => *n += 1,
                _ => chunks.push((s.offset, 1)),
            }
        }
        let mut stsc_entries: Vec<(u32, u32)> = Vec::new();
        for (i, (_, n)) in chunks.iter().enumerate() {
            if stsc_entries.last().map(|e| e.1) != Some(*n) {
                stsc_entries.push((i as u32 + 1, *n));
            }
        }
        let mut stsc = (stsc_entries.len() as u32).to_be_bytes().to_vec();
        for (first, n) in stsc_entries {
            stsc.extend_from_slice(&first.to_be_bytes());
            stsc.extend_from_slice(&n.to_be_bytes());
            stsc.extend_from_slice(&1u32.to_be_bytes());
        }
        parts.push(full(b"stsc", 0, 0, &stsc));

        let mut stsz = 0u32.to_be_bytes().to_vec();
        stsz.extend_from_slice(&(t.samples.len() as u32).to_be_bytes());
        for s in &t.samples {
            stsz.extend_from_slice(&s.size.to_be_bytes());
        }
        parts.push(full(b"stsz", 0, 0, &stsz));

        let mut co64 = (chunks.len() as u32).to_be_bytes().to_vec();
        for (off, _) in &chunks {
            co64.extend_from_slice(&off.to_be_bytes());
        }
        parts.push(full(b"co64", 0, 0, &co64));
        bx(b"stbl", &cat(&parts))
    }
}

impl TrackState {
    fn samples_len_before(&self, offset: u64, n: u32) -> u64 {
        let i = self.samples.partition_point(|s| s.offset < offset);
        self.samples[i..i + n as usize].iter().map(|s| s.size as u64).sum()
    }
}

// ---------------------------------------------------------------------------
// Crash-safe Fragmented MP4 (fMP4) writer
// ---------------------------------------------------------------------------

struct PendingSample {
    pts: i64, // in track timescale
    data: Vec<u8>,
    key: bool,
}

struct FragTrack {
    spec: TrackSpec,
    pending: Vec<PendingSample>,
    decode_time: u64,
    last_duration: u32,
    total_samples: usize,
    origin_ticks: Option<i64>,
}

/// Crash-safe fragmented MP4 writer: writes `ftyp` + `moov` (with `mvex`/`trex`) once the
/// video codec config is ready, then flushes self-contained `moof` + `mdat` fragments on every
/// keyframe (~1 s). A power cut or process kill loses at most the current unflushed fragment.
pub struct FragmentedMp4Writer<W: Write> {
    out: W,
    tracks: Vec<FragTrack>,
    init_written: bool,
    seq_no: u32,
    default_video_dur: u32,
}

impl<W: Write> FragmentedMp4Writer<W> {
    pub fn new(out: W, tracks: Vec<TrackSpec>, fps: u32) -> Self {
        let default_video_dur = (90_000 / fps.max(1)).max(1);
        let tracks = tracks
            .into_iter()
            .map(|spec| {
                let last_duration = if spec.is_video() { default_video_dur } else { 1024 };
                FragTrack {
                    spec,
                    pending: Vec::new(),
                    decode_time: 0,
                    last_duration,
                    total_samples: 0,
                    origin_ticks: None,
                }
            })
            .collect();
        Self {
            out,
            tracks,
            init_written: false,
            seq_no: 1,
            default_video_dur,
        }
    }

    pub fn set_video_config(&mut self, track: usize, cfg: Vec<u8>) {
        if let Some(t) = self.tracks.get_mut(track) {
            if let TrackKind::Video { config, .. } = &mut t.spec.kind {
                *config = cfg;
            }
        }
    }

    pub fn sample_count(&self, track: usize) -> usize {
        self.tracks.get(track).map(|t| t.total_samples).unwrap_or(0)
    }

    fn ensure_init(&mut self) -> io::Result<()> {
        if self.init_written {
            return Ok(());
        }
        // Only write init segment once video has non-empty codec config (after first keyframe).
        if let Some(v) = self.tracks.first() {
            if let TrackKind::Video { config, .. } = &v.spec.kind {
                if config.is_empty() {
                    return Ok(());
                }
            }
        }
        let mut brands: Vec<&[u8; 4]> = vec![b"isom", b"iso5", b"iso6", b"dash"];
        for t in &self.tracks {
            if let TrackKind::Video { codec, .. } = t.spec.kind {
                brands.push(match codec {
                    VideoCodec::H264 => b"avc1",
                    VideoCodec::Hevc => b"hvc1",
                    VideoCodec::Av1 => b"av01",
                });
            }
        }
        let mut f = b"isom".to_vec();
        f.extend_from_slice(&0x200u32.to_be_bytes());
        for b in brands {
            f.extend_from_slice(b);
        }
        self.out.write_all(&bx(b"ftyp", &f))?;

        let mut mvhd = Vec::new();
        mvhd.extend_from_slice(&0u64.to_be_bytes());
        mvhd.extend_from_slice(&0u64.to_be_bytes());
        mvhd.extend_from_slice(&(MOVIE_TIMESCALE as u32).to_be_bytes());
        mvhd.extend_from_slice(&0u64.to_be_bytes()); // unknown duration for live fMP4
        mvhd.extend_from_slice(&0x0001_0000u32.to_be_bytes());
        mvhd.extend_from_slice(&0x0100u16.to_be_bytes());
        mvhd.extend_from_slice(&[0; 10]);
        mvhd.extend_from_slice(&matrix());
        mvhd.extend_from_slice(&[0; 24]);
        mvhd.extend_from_slice(&(self.tracks.len() as u32 + 1).to_be_bytes());
        let mut moov_body = full(b"mvhd", 1, 0, &mvhd);

        let first_audio = self.tracks.iter().position(|t| !t.spec.is_video());
        for (i, t) in self.tracks.iter().enumerate() {
            let id = i as u32 + 1;
            let ts = t.spec.timescale();
            let mut tkhd = Vec::new();
            tkhd.extend_from_slice(&0u64.to_be_bytes());
            tkhd.extend_from_slice(&0u64.to_be_bytes());
            tkhd.extend_from_slice(&id.to_be_bytes());
            tkhd.extend_from_slice(&0u32.to_be_bytes());
            tkhd.extend_from_slice(&0u64.to_be_bytes());
            tkhd.extend_from_slice(&[0; 8]);
            tkhd.extend_from_slice(&0u16.to_be_bytes());
            tkhd.extend_from_slice(&(if t.spec.is_video() { 0u16 } else { 1 }).to_be_bytes());
            tkhd.extend_from_slice(&(if t.spec.is_video() { 0u16 } else { 0x0100 }).to_be_bytes());
            tkhd.extend_from_slice(&0u16.to_be_bytes());
            tkhd.extend_from_slice(&matrix());
            let (w, h) = match &t.spec.kind {
                TrackKind::Video { width, height, .. } => (*width as u32, *height as u32),
                _ => (0, 0),
            };
            tkhd.extend_from_slice(&(w << 16).to_be_bytes());
            tkhd.extend_from_slice(&(h << 16).to_be_bytes());
            let default = t.spec.is_video() || first_audio == Some(i);
            let tkhd = full(b"tkhd", 1, if default { 3 } else { 1 }, &tkhd);

            let mut mdhd = Vec::new();
            mdhd.extend_from_slice(&0u64.to_be_bytes());
            mdhd.extend_from_slice(&0u64.to_be_bytes());
            mdhd.extend_from_slice(&ts.to_be_bytes());
            mdhd.extend_from_slice(&0u64.to_be_bytes());
            mdhd.extend_from_slice(&0x55c4u16.to_be_bytes());
            mdhd.extend_from_slice(&0u16.to_be_bytes());
            let mdhd = full(b"mdhd", 1, 0, &mdhd);

            let mut hdlr = vec![0; 4];
            hdlr.extend_from_slice(if t.spec.is_video() { b"vide" } else { b"soun" });
            hdlr.extend_from_slice(&[0; 12]);
            hdlr.extend_from_slice(t.spec.name.as_bytes());
            hdlr.push(0);
            let hdlr = full(b"hdlr", 0, 0, &hdlr);

            let media_header = if t.spec.is_video() {
                full(b"vmhd", 0, 1, &[0; 8])
            } else {
                full(b"smhd", 0, 0, &[0; 4])
            };
            let dinf = bx(
                b"dinf",
                &full(b"dref", 0, 0, &cat(&[1u32.to_be_bytes().to_vec(), full(b"url ", 0, 1, &[])])),
            );
            let stsd = full(b"stsd", 0, 0, &cat(&[1u32.to_be_bytes().to_vec(), sample_entry_for(&t.spec)]));
            let empty_table = 0u32.to_be_bytes().to_vec();
            let stbl = bx(
                b"stbl",
                &cat(&[
                    stsd,
                    full(b"stts", 0, 0, &empty_table),
                    full(b"stsc", 0, 0, &empty_table),
                    full(b"stsz", 0, 0, &[0; 8]),
                    full(b"stco", 0, 0, &empty_table),
                ]),
            );
            let minf = bx(b"minf", &cat(&[media_header, dinf, stbl]));
            let mdia = bx(b"mdia", &cat(&[mdhd, hdlr, minf]));
            moov_body.extend(bx(b"trak", &cat(&[tkhd, mdia])));
        }

        let mut mvex_body = Vec::new();
        for (i, t) in self.tracks.iter().enumerate() {
            let mut trex = Vec::new();
            trex.extend_from_slice(&(i as u32 + 1).to_be_bytes());
            trex.extend_from_slice(&1u32.to_be_bytes()); // default_sample_description_index
            trex.extend_from_slice(&t.last_duration.to_be_bytes());
            trex.extend_from_slice(&0u32.to_be_bytes()); // size
            trex.extend_from_slice(&(if t.spec.is_video() { 0x0001_0000u32 } else { 0x0200_0000u32 }).to_be_bytes());
            mvex_body.extend(full(b"trex", 0, 0, &trex));
        }
        moov_body.extend(bx(b"mvex", &mvex_body));
        self.out.write_all(&bx(b"moov", &moov_body))?;
        self.out.flush()?;
        self.init_written = true;
        Ok(())
    }

    pub fn write_sample(&mut self, track: usize, pts: i64, data: &[u8], key: bool) -> io::Result<()> {
        let Some(t) = self.tracks.get_mut(track) else {
            return Err(io::Error::new(io::ErrorKind::InvalidInput, "no such track"));
        };
        let ts_pts = ticks_to(pts, t.spec.timescale());
        if t.origin_ticks.is_none() {
            t.origin_ticks = Some(pts);
        }
        if let Some(last) = t.pending.last() {
            if ts_pts <= last.pts {
                return Ok(());
            }
        }
        // Flush on each new video keyframe once we already have pending video samples.
        if track == 0 && key && !t.pending.is_empty() {
            self.flush_fragment()?;
        }
        let t = &mut self.tracks[track];
        t.pending.push(PendingSample { pts: ts_pts, data: data.to_vec(), key });
        t.total_samples += 1;
        Ok(())
    }

    pub fn flush_fragment(&mut self) -> io::Result<()> {
        self.ensure_init()?;
        if !self.init_written || self.tracks.iter().all(|t| t.pending.is_empty()) {
            return Ok(());
        }

        // Build payload & track fragments with placeholder trun data_offsets, then patch them.
        let mut mfhd = self.seq_no.to_be_bytes().to_vec();
        self.seq_no = self.seq_no.wrapping_add(1);
        let mfhd_box = full(b"mfhd", 0, 0, &mfhd);
        mfhd.clear();

        struct BuiltTraf {
            id: u32,
            tfdt: u64,
            entries: Vec<(u32, u32, u32)>, // dur, size, flags
            payload: Vec<u8>,
        }

        let mut trafs = Vec::new();
        let mut mdat_payload = Vec::new();

        for (i, t) in self.tracks.iter_mut().enumerate() {
            if t.pending.is_empty() {
                continue;
            }
            let samples = std::mem::take(&mut t.pending);
            let mut entries = Vec::with_capacity(samples.len());
            let mut payload = Vec::new();
            for (idx, s) in samples.iter().enumerate() {
                let dur = if idx + 1 < samples.len() {
                    (samples[idx + 1].pts - s.pts).max(1) as u32
                } else {
                    t.last_duration.max(1)
                };
                if idx + 1 < samples.len() {
                    t.last_duration = dur;
                }
                let flags = if t.spec.is_video() {
                    if s.key { 0x0200_0000u32 } else { 0x0101_0000u32 }
                } else {
                    0x0200_0000u32
                };
                entries.push((dur, s.data.len() as u32, flags));
                payload.extend_from_slice(&s.data);
            }
            let tfdt = t.decode_time;
            let frag_dur: u64 = entries.iter().map(|e| e.0 as u64).sum();
            t.decode_time += frag_dur;
            trafs.push(BuiltTraf { id: i as u32 + 1, tfdt, entries, payload });
        }

        // First compute exact moof size using dummy data_offset = 0.
        let build_moof = |offsets: &[u32]| -> Vec<u8> {
            let mut body = mfhd_box.clone();
            for (idx, tr) in trafs.iter().enumerate() {
                let mut tfhd = Vec::new();
                tfhd.extend_from_slice(&tr.id.to_be_bytes());
                // flags: default-base-is-moof (0x020000)
                let tfhd_box = full(b"tfhd", 0, 0x020000, &tfhd);
                let tfdt_box = full(b"tfdt", 1, 0, &tr.tfdt.to_be_bytes());
                let mut trun = Vec::new();
                trun.extend_from_slice(&(tr.entries.len() as u32).to_be_bytes());
                trun.extend_from_slice(&offsets[idx].to_be_bytes());
                for &(dur, sz, fl) in &tr.entries {
                    trun.extend_from_slice(&dur.to_be_bytes());
                    trun.extend_from_slice(&sz.to_be_bytes());
                    trun.extend_from_slice(&fl.to_be_bytes());
                }
                // flags: data-offset-present (0x1) | dur (0x100) | size (0x200) | flags (0x400)
                let trun_box = full(b"trun", 0, 0x000701, &trun);
                body.extend(bx(b"traf", &cat(&[tfhd_box, tfdt_box, trun_box])));
            }
            bx(b"moof", &body)
        };

        let zeros = vec![0u32; trafs.len()];
        let moof_size = build_moof(&zeros).len() as u32;
        let mut offsets = Vec::with_capacity(trafs.len());
        let mut cursor = moof_size + 8; // 8-byte mdat header
        for tr in &trafs {
            offsets.push(cursor);
            cursor += tr.payload.len() as u32;
            mdat_payload.extend_from_slice(&tr.payload);
        }

        let moof = build_moof(&offsets);
        self.out.write_all(&moof)?;
        self.out.write_all(&(8 + mdat_payload.len() as u32).to_be_bytes())?;
        self.out.write_all(b"mdat")?;
        self.out.write_all(&mdat_payload)?;
        self.out.flush()?;
        let _ = self.default_video_dur;
        Ok(())
    }

    pub fn finish(mut self) -> io::Result<W> {
        self.flush_fragment()?;
        self.out.flush()?;
        Ok(self.out)
    }
}

pub fn boxes(data: &[u8]) -> Vec<(usize, String, u64)> {
    fn walk(d: &[u8], depth: usize, out: &mut Vec<(usize, String, u64)>) {
        let mut at = 0usize;
        while at + 8 <= d.len() {
            let mut size = u32::from_be_bytes(d[at..at + 4].try_into().unwrap()) as u64;
            let kind = String::from_utf8_lossy(&d[at + 4..at + 8]).into_owned();
            let mut hl = 8;
            if size == 1 && at + 16 <= d.len() {
                size = u64::from_be_bytes(d[at + 8..at + 16].try_into().unwrap());
                hl = 16;
            }
            if size < hl as u64 || at as u64 + size > d.len() as u64 {
                out.push((depth, format!("{kind}!bad"), size));
                return;
            }
            out.push((depth, kind.clone(), size));
            let body = &d[at + hl..at + size as usize];
            let skip = match kind.as_str() {
                "moov" | "trak" | "mdia" | "minf" | "stbl" | "edts" | "dinf" | "mvex" | "moof" | "traf" => Some(0),
                "stsd" => Some(8),
                "avc1" | "hvc1" | "av01" => Some(78),
                "mp4a" => Some(28),
                _ => None,
            };
            if let Some(s) = skip {
                if body.len() >= s {
                    walk(&body[s..], depth + 1, out);
                }
            }
            at += size as usize;
        }
    }
    let mut out = Vec::new();
    walk(data, 0, &mut out);
    out
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::io::Cursor;

    fn video() -> TrackSpec {
        TrackSpec {
            kind: TrackKind::Video {
                codec: VideoCodec::H264,
                width: 320,
                height: 180,
                config: vec![1, 2, 3],
                color: ColorInfo::bt709(false),
            },
            name: "Video".into(),
        }
    }

    fn audio() -> TrackSpec {
        TrackSpec {
            kind: TrackKind::Audio {
                rate: 48_000,
                channels: 2,
                asc: vec![0x11, 0x90],
                bitrate: 192_000,
            },
            name: "Desktop".into(),
        }
    }

    #[test]
    fn mp4_box_tree_valid() {
        let mut w = Mp4Writer::new(Cursor::new(Vec::new()), vec![video(), audio()]).unwrap();
        for i in 0..10i64 {
            w.write_sample(0, i * 333_333, &[i as u8; 64], i % 5 == 0).unwrap();
            w.write_sample(1, i * 213_333, &[9; 16], true).unwrap();
        }
        let data = w.finish().unwrap().into_inner();
        let b = boxes(&data);
        assert!(!b.iter().any(|x| x.1.ends_with("!bad")), "{b:?}");
        assert!(b.iter().any(|x| x.1 == "colr"));
    }

    #[test]
    fn fmp4_flushes_self_contained_fragments() {
        let mut w = FragmentedMp4Writer::new(Vec::new(), vec![video(), audio()], 30);
        for i in 0..60i64 {
            w.write_sample(0, i * 333_333, &[i as u8; 40], i % 30 == 0).unwrap();
            if i % 2 == 0 {
                w.write_sample(1, i * 333_333, &[5; 12], true).unwrap();
            }
        }
        let data = w.finish().unwrap();
        let b = boxes(&data);
        assert!(!b.iter().any(|x| x.1.ends_with("!bad")), "{b:?}");
        let moofs = b.iter().filter(|x| x.1 == "moof").count();
        assert_eq!(moofs, 2, "expected 2 GOP fragments, got {moofs}");
    }
}
