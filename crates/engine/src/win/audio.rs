//! WASAPI audio capture supporting desktop loopback, microphone input, and per-app process loopback.
//!
//! Includes live mute/gain scaling, automatic fallback to polled loopback when a driver rejects
//! `EVENTCALLBACK`, dynamic process re-attach, and Media Foundation AAC-LC encoding (48 kHz stereo).

use std::mem::ManuallyDrop;
use std::sync::atomic::{AtomicBool, AtomicU32, Ordering};
use std::sync::mpsc::{self, Sender};
use std::sync::Arc;
use std::thread::JoinHandle;
use std::time::Duration;

use amberplay_core::config::{AudioSourceKind, AudioTrackConfig};
use windows::core::{implement, Interface, Ref, Result, HRESULT};
use windows::Win32::Foundation::{CloseHandle, HANDLE, WAIT_OBJECT_0};
use windows::Win32::Media::Audio::*;
use windows::Win32::Media::MediaFoundation::*;
use windows::Win32::System::Com::StructuredStorage::{
    PROPVARIANT, PROPVARIANT_0, PROPVARIANT_0_0, PROPVARIANT_0_0_0,
};
use windows::Win32::System::Com::{
    CoCreateInstance, CoInitializeEx, CoTaskMemFree, BLOB, CLSCTX_ALL, COINIT_MULTITHREADED,
};
use windows::Win32::System::Diagnostics::ToolHelp::{
    CreateToolhelp32Snapshot, Process32FirstW, Process32NextW, PROCESSENTRY32W, TH32CS_SNAPPROCESS,
};
use windows::Win32::System::Threading::{CreateEventW, SetEvent, WaitForMultipleObjects};
use windows::Win32::System::Variant::{VARENUM, VT_BLOB};

use super::clock;
use super::detector::process_exe_name;

pub const RATE: u32 = 48_000;
pub const CHANNELS: u16 = 2;
pub const AAC_BYTES_PER_SECOND: u32 = 24_000; // 192 kbit/s AAC-LC
const FRAME_TICKS: f64 = 10_000_000.0 / RATE as f64;

#[derive(Clone, Debug)]
pub struct AacFrame {
    pub pts: i64,
    pub data: Vec<u8>,
}

/// Live controls shared between the UI/engine and the audio capture thread.
#[derive(Clone)]
pub struct TrackControl {
    pub muted: Arc<AtomicBool>,
    pub volume_bits: Arc<AtomicU32>,
}

impl TrackControl {
    pub fn new(muted: bool, volume: f32) -> Self {
        Self {
            muted: Arc::new(AtomicBool::new(muted)),
            volume_bits: Arc::new(AtomicU32::new(volume.clamp(0.0, 4.0).to_bits())),
        }
    }

    pub fn set_muted(&self, m: bool) {
        self.muted.store(m, Ordering::Relaxed);
    }

    pub fn set_volume(&self, v: f32) {
        self.volume_bits.store(v.clamp(0.0, 4.0).to_bits(), Ordering::Relaxed);
    }

    fn effective(&self) -> (bool, f32) {
        (
            self.muted.load(Ordering::Relaxed),
            f32::from_bits(self.volume_bits.load(Ordering::Relaxed)),
        )
    }
}

/// Lists running processes that currently have an active audio session on any render device.
pub fn list_audio_apps() -> Vec<(u32, String)> {
    let mut out = Vec::new();
    unsafe {
        let _ = CoInitializeEx(None, COINIT_MULTITHREADED);
        let Ok(en): Result<IMMDeviceEnumerator> = CoCreateInstance(&MMDeviceEnumerator, None, CLSCTX_ALL) else {
            return out;
        };
        let Ok(col) = en.EnumAudioEndpoints(eRender, DEVICE_STATE_ACTIVE) else {
            return out;
        };
        let count = col.GetCount().unwrap_or(0);
        for i in 0..count {
            let Ok(dev) = col.Item(i) else { continue };
            let Ok(mgr): Result<IAudioSessionManager2> = dev.Activate(CLSCTX_ALL, None) else { continue };
            let Ok(sessions) = mgr.GetSessionEnumerator() else { continue };
            let sc = sessions.GetCount().unwrap_or(0);
            for j in 0..sc {
                let Ok(ctl) = sessions.GetSession(j) else { continue };
                let Ok(ctl2): Result<IAudioSessionControl2> = ctl.cast() else { continue };
                if let Ok(pid) = ctl2.GetProcessId() {
                    if pid != 0 && pid != std::process::id() {
                        if let Some(name) = process_exe_name(pid) {
                            out.push((pid, name));
                        }
                    }
                }
            }
        }
    }
    out.sort_by(|a, b| a.1.to_lowercase().cmp(&b.1.to_lowercase()).then(a.0.cmp(&b.0)));
    out.dedup_by(|a, b| a.1.eq_ignore_ascii_case(&b.1));
    out
}

pub fn find_process(name: &str) -> Option<u32> {
    let want = name.to_ascii_lowercase();
    let want_exe = if want.ends_with(".exe") { want.clone() } else { format!("{want}.exe") };
    unsafe {
        let snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0).ok()?;
        let mut e = PROCESSENTRY32W {
            dwSize: std::mem::size_of::<PROCESSENTRY32W>() as u32,
            ..Default::default()
        };
        let mut found = None;
        if Process32FirstW(snap, &mut e).is_ok() {
            loop {
                let n = e.szExeFile.iter().position(|c| *c == 0).unwrap_or(e.szExeFile.len());
                let exe = String::from_utf16_lossy(&e.szExeFile[..n]).to_ascii_lowercase();
                if exe == want || exe == want_exe {
                    found = Some(e.th32ProcessID);
                    break;
                }
                if Process32NextW(snap, &mut e).is_err() {
                    break;
                }
            }
        }
        let _ = CloseHandle(snap);
        found
    }
}

fn resolve_app_pid(target: &str) -> Option<u32> {
    let trimmed = target.trim();
    if trimmed.is_empty() {
        return None;
    }
    if let Ok(pid) = trimmed.parse::<u32>() {
        return (pid != 0).then_some(pid);
    }
    find_process(trimmed)
}

fn wave_format() -> WAVEFORMATEX {
    WAVEFORMATEX {
        wFormatTag: WAVE_FORMAT_PCM as u16,
        nChannels: CHANNELS,
        nSamplesPerSec: RATE,
        nAvgBytesPerSec: RATE * CHANNELS as u32 * 2,
        nBlockAlign: CHANNELS * 2,
        wBitsPerSample: 16,
        cbSize: 0,
    }
}

#[implement(IActivateAudioInterfaceCompletionHandler)]
struct Activated(std::sync::Mutex<Option<mpsc::Sender<()>>>);

impl IActivateAudioInterfaceCompletionHandler_Impl for Activated_Impl {
    fn ActivateCompleted(&self, _op: Ref<IActivateAudioInterfaceAsyncOperation>) -> Result<()> {
        if let Some(tx) = self.0.lock().unwrap().take() {
            let _ = tx.send(());
        }
        Ok(())
    }
}

fn process_loopback_client(pid: u32) -> Result<IAudioClient> {
    unsafe {
        let mut params = AUDIOCLIENT_ACTIVATION_PARAMS {
            ActivationType: AUDIOCLIENT_ACTIVATION_TYPE_PROCESS_LOOPBACK,
            Anonymous: AUDIOCLIENT_ACTIVATION_PARAMS_0 {
                ProcessLoopbackParams: AUDIOCLIENT_PROCESS_LOOPBACK_PARAMS {
                    TargetProcessId: pid,
                    ProcessLoopbackMode: PROCESS_LOOPBACK_MODE_INCLUDE_TARGET_PROCESS_TREE,
                },
            },
        };
        // ManuallyDrop: windows crate Drop calls PropVariantClear which would free stack `params`.
        let pv = ManuallyDrop::new(PROPVARIANT {
            Anonymous: PROPVARIANT_0 {
                Anonymous: ManuallyDrop::new(PROPVARIANT_0_0 {
                    vt: VARENUM(VT_BLOB.0),
                    wReserved1: 0,
                    wReserved2: 0,
                    wReserved3: 0,
                    Anonymous: PROPVARIANT_0_0_0 {
                        blob: BLOB {
                            cbSize: std::mem::size_of::<AUDIOCLIENT_ACTIVATION_PARAMS>() as u32,
                            pBlobData: &mut params as *mut _ as *mut u8,
                        },
                    },
                }),
            },
        });
        let (tx, rx) = mpsc::channel();
        let handler: IActivateAudioInterfaceCompletionHandler = Activated(std::sync::Mutex::new(Some(tx))).into();
        let op = ActivateAudioInterfaceAsync(
            VIRTUAL_AUDIO_DEVICE_PROCESS_LOOPBACK,
            &IAudioClient::IID,
            Some(&*pv),
            &handler,
        )?;
        rx.recv_timeout(Duration::from_secs(5))
            .map_err(|_| windows::core::Error::new(HRESULT(-1), "process loopback activation timed out"))?;
        let mut hr = HRESULT(0);
        let mut unk = None;
        op.GetActivateResult(&mut hr, &mut unk)?;
        hr.ok()?;
        unk.unwrap().cast()
    }
}

fn open_client(cfg: &AudioTrackConfig, event_handle: HANDLE) -> Result<(IAudioClient, bool, bool)> {
    unsafe {
        let (client, loopback): (IAudioClient, bool) = match cfg.source {
            AudioSourceKind::App => {
                let pid = resolve_app_pid(&cfg.app_target).ok_or_else(|| {
                    windows::core::Error::new(HRESULT(-1), format!("app '{}' not running", cfg.app_target))
                })?;
                (process_loopback_client(pid)?, true)
            }
            AudioSourceKind::DefaultOutput | AudioSourceKind::DefaultInput => {
                let e: IMMDeviceEnumerator = CoCreateInstance(&MMDeviceEnumerator, None, CLSCTX_ALL)?;
                let flow = if cfg.source == AudioSourceKind::DefaultOutput { eRender } else { eCapture };
                let dev = e.GetDefaultAudioEndpoint(flow, eConsole)?;
                (dev.Activate(CLSCTX_ALL, None)?, cfg.source == AudioSourceKind::DefaultOutput)
            }
        };
        let base_flags = AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM
            | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY
            | if loopback { AUDCLNT_STREAMFLAGS_LOOPBACK } else { 0 };
        let event_flags = base_flags | AUDCLNT_STREAMFLAGS_EVENTCALLBACK;
        // Some Windows 10 render/Bluetooth/USB loopback drivers reject EVENTCALLBACK with
        // E_INVALIDARG. Try event-driven first, then fall back cleanly to polled loopback.
        let (use_events, init_res) = match client.Initialize(
            AUDCLNT_SHAREMODE_SHARED,
            event_flags,
            2_000_000,
            0,
            &wave_format(),
            None,
        ) {
            Ok(()) => (true, Ok(())),
            Err(_) if loopback => {
                // Re-activate client cleanly before fallback Initialize.
                let client2: IAudioClient = match cfg.source {
                    AudioSourceKind::App => {
                        let pid = resolve_app_pid(&cfg.app_target).ok_or_else(|| {
                            windows::core::Error::new(HRESULT(-1), format!("app '{}' not running", cfg.app_target))
                        })?;
                        process_loopback_client(pid)?
                    }
                    AudioSourceKind::DefaultOutput => {
                        let e: IMMDeviceEnumerator = CoCreateInstance(&MMDeviceEnumerator, None, CLSCTX_ALL)?;
                        let dev = e.GetDefaultAudioEndpoint(eRender, eConsole)?;
                        dev.Activate(CLSCTX_ALL, None)?
                    }
                    AudioSourceKind::DefaultInput => unreachable!(),
                };
                let r = client2.Initialize(
                    AUDCLNT_SHAREMODE_SHARED,
                    base_flags,
                    2_000_000,
                    0,
                    &wave_format(),
                    None,
                );
                if r.is_ok() {
                    return Ok((client2, loopback, false));
                }
                (false, r)
            }
            Err(e) => (false, Err(e)),
        };
        init_res?;
        if use_events {
            client.SetEventHandle(event_handle)?;
        }
        Ok((client, loopback, use_events))
    }
}

/// Applies live mute/gain to interleaved 16-bit PCM in-place.
fn apply_gain_and_mute(pcm: &mut [u8], muted: bool, volume: f32) {
    if muted || volume <= 0.001 {
        pcm.fill(0);
        return;
    }
    if (volume - 1.0).abs() < 0.001 {
        return;
    }
    for chunk in pcm.chunks_exact_mut(2) {
        let sample = i16::from_le_bytes([chunk[0], chunk[1]]) as f32;
        let scaled = (sample * volume).clamp(i16::MIN as f32, i16::MAX as f32) as i16;
        let b = scaled.to_le_bytes();
        chunk[0] = b[0];
        chunk[1] = b[1];
    }
}

struct AacEncoder {
    t: IMFTransform,
    out_size: u32,
}

impl AacEncoder {
    fn new() -> Result<AacEncoder> {
        unsafe {
            let _ = MFStartup(MF_VERSION, MFSTARTUP_FULL);
            let input = MFT_REGISTER_TYPE_INFO { guidMajorType: MFMediaType_Audio, guidSubtype: MFAudioFormat_PCM };
            let output = MFT_REGISTER_TYPE_INFO { guidMajorType: MFMediaType_Audio, guidSubtype: MFAudioFormat_AAC };
            let mut ptr: *mut Option<IMFActivate> = std::ptr::null_mut();
            let mut n = 0u32;
            MFTEnumEx(
                MFT_CATEGORY_AUDIO_ENCODER,
                MFT_ENUM_FLAG_SYNCMFT | MFT_ENUM_FLAG_SORTANDFILTER,
                Some(&input),
                Some(&output),
                &mut ptr,
                &mut n,
            )?;
            let mut acts = Vec::new();
            for i in 0..n as usize {
                if let Some(a) = std::ptr::read(ptr.add(i)) {
                    acts.push(a);
                }
            }
            if !ptr.is_null() {
                CoTaskMemFree(Some(ptr as *const _));
            }
            let a = acts.first().ok_or_else(|| {
                windows::core::Error::new(HRESULT(-1), "no AAC encoder available")
            })?;
            let t: IMFTransform = a.ActivateObject()?;
            let common = |sub: &windows::core::GUID| -> Result<IMFMediaType> {
                let m = MFCreateMediaType()?;
                m.SetGUID(&MF_MT_MAJOR_TYPE, &MFMediaType_Audio)?;
                m.SetGUID(&MF_MT_SUBTYPE, sub)?;
                m.SetUINT32(&MF_MT_AUDIO_BITS_PER_SAMPLE, 16)?;
                m.SetUINT32(&MF_MT_AUDIO_SAMPLES_PER_SECOND, RATE)?;
                m.SetUINT32(&MF_MT_AUDIO_NUM_CHANNELS, CHANNELS as u32)?;
                Ok(m)
            };
            let out = common(&MFAudioFormat_AAC)?;
            out.SetUINT32(&MF_MT_AUDIO_AVG_BYTES_PER_SECOND, AAC_BYTES_PER_SECOND)?;
            out.SetUINT32(&MF_MT_AAC_PAYLOAD_TYPE, 0)?;
            t.SetOutputType(0, &out, 0)?;
            let inp = common(&MFAudioFormat_PCM)?;
            inp.SetUINT32(&MF_MT_AUDIO_BLOCK_ALIGNMENT, CHANNELS as u32 * 2)?;
            inp.SetUINT32(&MF_MT_AUDIO_AVG_BYTES_PER_SECOND, RATE * CHANNELS as u32 * 2)?;
            t.SetInputType(0, &inp, 0)?;
            t.ProcessMessage(MFT_MESSAGE_NOTIFY_BEGIN_STREAMING, 0)?;
            let info = t.GetOutputStreamInfo(0)?;
            Ok(AacEncoder { t, out_size: info.cbSize.max(8192) })
        }
    }

    fn encode(&self, pcm: &[u8], pts: i64, out: &mut Vec<AacFrame>) -> Result<()> {
        unsafe {
            let buf = MFCreateMemoryBuffer(pcm.len() as u32)?;
            let mut p = std::ptr::null_mut();
            buf.Lock(&mut p, None, None)?;
            std::ptr::copy_nonoverlapping(pcm.as_ptr(), p, pcm.len());
            buf.Unlock()?;
            buf.SetCurrentLength(pcm.len() as u32)?;
            let s = MFCreateSample()?;
            s.AddBuffer(&buf)?;
            s.SetSampleTime(pts)?;
            s.SetSampleDuration((pcm.len() as i64 / 4) * 10_000_000 / RATE as i64)?;
            self.t.ProcessInput(0, &s, 0)?;
            loop {
                let ob = MFCreateMemoryBuffer(self.out_size)?;
                let os = MFCreateSample()?;
                os.AddBuffer(&ob)?;
                let mut db = [MFT_OUTPUT_DATA_BUFFER {
                    dwStreamID: 0,
                    pSample: ManuallyDrop::new(Some(os.clone())),
                    dwStatus: 0,
                    pEvents: ManuallyDrop::new(None),
                }];
                let mut status = 0;
                let r = self.t.ProcessOutput(0, &mut db, &mut status);
                drop(ManuallyDrop::take(&mut db[0].pSample));
                drop(ManuallyDrop::take(&mut db[0].pEvents));
                match r {
                    Ok(()) => {
                        let b = os.ConvertToContiguousBuffer()?;
                        let mut q = std::ptr::null_mut();
                        let mut len = 0u32;
                        b.Lock(&mut q, None, Some(&mut len))?;
                        let data = std::slice::from_raw_parts(q, len as usize).to_vec();
                        b.Unlock()?;
                        if !data.is_empty() {
                            out.push(AacFrame { pts: os.GetSampleTime().unwrap_or(pts), data });
                        }
                    }
                    Err(e) if e.code() == MF_E_TRANSFORM_NEED_MORE_INPUT => return Ok(()),
                    Err(e) => return Err(e),
                }
            }
        }
    }
}

pub struct AudioCapture {
    stop: Arc<AtomicBool>,
    stop_event: HANDLE,
    pub control: TrackControl,
    thread: Option<JoinHandle<()>>,
}

unsafe impl Send for AudioCapture {}

impl AudioCapture {
    pub fn start(cfg: AudioTrackConfig, out: Sender<AacFrame>) -> Result<AudioCapture> {
        let stop = Arc::new(AtomicBool::new(false));
        let stop2 = stop.clone();
        let control = TrackControl::new(cfg.muted, cfg.volume);
        let ctl2 = control.clone();
        let stop_event = unsafe { CreateEventW(None, true, false, None)? };
        let stop_ev_raw = stop_event.0 as usize;

        let thread = std::thread::Builder::new()
            .name(format!("audio-{}", cfg.name))
            .spawn(move || {
                unsafe {
                    let _ = CoInitializeEx(None, COINIT_MULTITHREADED);
                }
                let stop_ev = HANDLE(stop_ev_raw as _);
                let Ok(data_ev) = (unsafe { CreateEventW(None, false, false, None) }) else {
                    return;
                };
                let Ok(enc) = AacEncoder::new() else {
                    let _ = unsafe { CloseHandle(data_ev) };
                    return;
                };
                let mut next: Option<f64> = Some(clock::now() as f64 - 300_000.0);
                let mut frames_out = Vec::new();
                let mut pending: Vec<u8> = Vec::new();
                let mut pending_pts = 0i64;
                let mut push = |pcm: &[u8], pts: f64, pending: &mut Vec<u8>, pending_pts: &mut i64| {
                    if pending.is_empty() {
                        *pending_pts = pts.round() as i64;
                    }
                    pending.extend_from_slice(pcm);
                    while pending.len() >= 4096 {
                        let block: Vec<u8> = pending.drain(..4096).collect();
                        frames_out.clear();
                        if enc.encode(&block, *pending_pts, &mut frames_out).is_err() {
                            return;
                        }
                        for f in frames_out.drain(..) {
                            let _ = out.send(f);
                        }
                        *pending_pts += (1024.0 * FRAME_TICKS).round() as i64;
                    }
                };

                while !stop2.load(Ordering::Relaxed) {
                    // Attempt to open / dynamically re-attach (e.g., if target app launches later).
                    let (client, _loopback, use_events) = match open_client(&cfg, data_ev) {
                        Ok(c) => c,
                        Err(_) => {
                            // Keep silence flowing so track timestamps remain continuous while waiting.
                            let now = clock::now() as f64 - 300_000.0;
                            if let Some(at) = next {
                                if now - at > 200_000.0 {
                                    let gap = ((now - at) / FRAME_TICKS) as usize;
                                    push(&vec![0u8; gap * 4], at, &mut pending, &mut pending_pts);
                                    next = Some(at + gap as f64 * FRAME_TICKS);
                                }
                            }
                            let _ = unsafe { WaitForMultipleObjects(&[stop_ev], false, 500) };
                            continue;
                        }
                    };
                    let Ok(cap): Result<IAudioCaptureClient> = (unsafe { client.GetService() }) else {
                        continue;
                    };
                    if unsafe { client.Start() }.is_err() {
                        continue;
                    }

                    // Event-driven capture loop (falls back to 10 ms wait when driver rejects EVENTCALLBACK).
                    while !stop2.load(Ordering::Relaxed) {
                        let wait = if use_events {
                            unsafe { WaitForMultipleObjects(&[stop_ev, data_ev], false, 50) }
                        } else {
                            unsafe { WaitForMultipleObjects(&[stop_ev], false, 10) }
                        };
                        if wait == WAIT_OBJECT_0 {
                            break;
                        }
                        let mut failed = false;
                        loop {
                            let n = match unsafe { cap.GetNextPacketSize() } {
                                Ok(v) => v,
                                Err(_) => {
                                    failed = true;
                                    break;
                                }
                            };
                            if n == 0 {
                                break;
                            }
                            let mut data = std::ptr::null_mut();
                            let mut frames = 0u32;
                            let mut flags = 0u32;
                            let mut qpc = 0u64;
                            if unsafe { cap.GetBuffer(&mut data, &mut frames, &mut flags, None, Some(&mut qpc)) }.is_err() {
                                failed = true;
                                break;
                            }
                            let bytes = frames as usize * 4;
                            let silent = flags & AUDCLNT_BUFFERFLAGS_SILENT.0 as u32 != 0;
                            let mut pcm = if silent || data.is_null() {
                                vec![0u8; bytes]
                            } else {
                                unsafe { std::slice::from_raw_parts(data, bytes).to_vec() }
                            };
                            let _ = unsafe { cap.ReleaseBuffer(frames) };

                            let (muted, vol) = ctl2.effective();
                            apply_gain_and_mute(&mut pcm, muted, vol);

                            let t = qpc as f64;
                            let expect = *next.get_or_insert(t);
                            if t - expect > 200_000.0 {
                                let gap = ((t - expect) / FRAME_TICKS) as usize;
                                push(&vec![0u8; gap * 4], expect, &mut pending, &mut pending_pts);
                                next = Some(expect + gap as f64 * FRAME_TICKS);
                            }
                            let at = next.unwrap();
                            push(&pcm, at, &mut pending, &mut pending_pts);
                            next = Some(at + frames as f64 * FRAME_TICKS);
                        }
                        if let Some(at) = next {
                            let now = clock::now() as f64 - 300_000.0;
                            if now - at > 200_000.0 {
                                let gap = ((now - at) / FRAME_TICKS) as usize;
                                push(&vec![0u8; gap * 4], at, &mut pending, &mut pending_pts);
                                next = Some(at + gap as f64 * FRAME_TICKS);
                            }
                        }
                        if failed {
                            // Device lost / app closed -> break out to dynamic re-attach loop.
                            break;
                        }
                    }
                    unsafe {
                        let _ = client.Stop();
                    }
                }
                unsafe {
                    let _ = CloseHandle(data_ev);
                }
            })
            .map_err(|e| windows::core::Error::new(HRESULT(-1), e.to_string()))?;

        Ok(AudioCapture { stop, stop_event, control, thread: Some(thread) })
    }
}

impl Drop for AudioCapture {
    fn drop(&mut self) {
        self.stop.store(true, Ordering::Relaxed);
        unsafe {
            let _ = SetEvent(self.stop_event);
        }
        if let Some(t) = self.thread.take() {
            let _ = t.join();
        }
        unsafe {
            let _ = CloseHandle(self.stop_event);
        }
    }
}
