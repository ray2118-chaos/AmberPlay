//! Gapless Auto-Switch Capture Manager (`DXGI` Desktop Duplication <-> `WGC` dGPU).
//!
//! Both capture backends write BGRA frames into ONE shared `Latest` texture owned
//! by the persistent encode GPU (e.g., RTX 3050). Switching between desktop DXGI
//! and gaming WGC never restarts the encoder, never drops audio, and keeps the
//! exact same 100 ns QPC timeline.
//!
//! On muxless dual-GPU laptops:
//! - In WGC mode, frames stay 100% on the dGPU (zero iGPU involvement).
//! - In DXGI mode, a temporary capture device on the display-owning iGPU grabs
//!   borderless Win10 desktop frames and transfers them via shared texture (or
//!   CPU staging fallback if cross-adapter sharing is unsupported). Switching back
//!   to WGC tears down that iGPU device immediately.

use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::{Arc, Mutex};
use std::thread::JoinHandle;

use amberplay_core::ActiveCaptureMethod;
use windows::core::{factory, Interface, Result};
use windows::Foundation::TypedEventHandler;
use windows::Graphics::Capture::{Direct3D11CaptureFramePool, GraphicsCaptureItem, GraphicsCaptureSession};
use windows::Graphics::DirectX::Direct3D11::IDirect3DDevice;
use windows::Graphics::DirectX::DirectXPixelFormat;
use windows::Win32::Foundation::HWND;
use windows::Win32::Graphics::Direct3D11::{
    ID3D11Texture2D, D3D11_BIND_SHADER_RESOURCE, D3D11_BOX, D3D11_MAPPED_SUBRESOURCE,
    D3D11_MAP_READ, D3D11_MAP_WRITE_DISCARD, D3D11_TEXTURE2D_DESC, D3D11_USAGE_DYNAMIC,
    D3D11_CPU_ACCESS_WRITE,
};
use windows::Win32::Graphics::Dxgi::Common::{DXGI_FORMAT_B8G8R8A8_UNORM, DXGI_SAMPLE_DESC};
use windows::Win32::Graphics::Dxgi::{
    IDXGIOutput1, IDXGIOutputDuplication, IDXGIResource, DXGI_ERROR_ACCESS_LOST,
    DXGI_ERROR_WAIT_TIMEOUT, DXGI_OUTDUPL_FRAME_INFO,
};
use windows::Win32::Graphics::Gdi::HMONITOR;
use windows::Win32::System::WinRT::Direct3D11::{
    CreateDirect3D11DeviceFromDXGIDevice, IDirect3DDxgiInterfaceAccess,
};
use windows::Win32::System::WinRT::Graphics::Capture::IGraphicsCaptureItemInterop;
use windows::Win32::UI::WindowsAndMessaging::GetForegroundWindow;

use super::clock;
use super::d3d::{find_output_for_monitor, texture_size, Gpu};
use super::detector;

#[derive(Clone, Debug, PartialEq)]
pub enum CaptureTarget {
    Monitor(usize),
    Window(isize),
    FocusedWindow,
}

pub struct Latest {
    pub texture: Option<ID3D11Texture2D>,
    pub content: (u32, u32),
    pub time: i64,
    pub seq: u64,
}

unsafe impl Send for Latest {}

pub(super) fn copy_into(
    gpu: &Gpu,
    latest: &Mutex<Latest>,
    src: &ID3D11Texture2D,
    content: (u32, u32),
    time: i64,
) {
    let (w, h) = texture_size(src);
    let content = (content.0.min(w).max(1), content.1.min(h).max(1));
    let mut l = latest.lock().unwrap();
    let need_new = match &l.texture {
        Some(t) => texture_size(t) != (w, h),
        None => true,
    };
    if need_new {
        l.texture = gpu.texture(w, h, DXGI_FORMAT_B8G8R8A8_UNORM, D3D11_BIND_SHADER_RESOURCE).ok();
    }
    if let Some(dst) = &l.texture {
        let b = D3D11_BOX { left: 0, top: 0, front: 0, right: content.0, bottom: content.1, back: 1 };
        unsafe { gpu.context.CopySubresourceRegion(dst, 0, 0, 0, 0, src, 0, Some(&b)) };
        l.content = content;
        l.time = time;
        l.seq += 1;
    }
}

fn resolve_monitor(index: usize) -> Result<(HMONITOR, (u32, u32))> {
    let mons = detector::monitors();
    let m = mons
        .get(index)
        .or_else(|| mons.iter().find(|m| m.primary))
        .or(mons.first())
        .ok_or_else(|| windows::core::Error::new(windows::core::HRESULT(-1), "no monitors found"))?;
    Ok((HMONITOR(m.handle as *mut _), (m.rect.2.max(2) as u32, m.rect.3.max(2) as u32)))
}

struct AgileDevice(IDirect3DDevice);
unsafe impl Send for AgileDevice {}
unsafe impl Sync for AgileDevice {}
impl AgileDevice {
    fn get(&self) -> &IDirect3DDevice {
        &self.0
    }
}

struct SendDup(IDXGIOutputDuplication);
unsafe impl Send for SendDup {}

enum ActiveBackend {
    Wgc {
        session: GraphicsCaptureSession,
        pool: Direct3D11CaptureFramePool,
        _item: GraphicsCaptureItem,
    },
    Dxgi {
        stop: Arc<AtomicBool>,
        thread: Option<JoinHandle<()>>,
    },
}

impl ActiveBackend {
    fn stop(self) {
        match self {
            ActiveBackend::Wgc { session, pool, .. } => {
                let _ = session.Close();
                let _ = pool.Close();
            }
            ActiveBackend::Dxgi { stop, mut thread } => {
                stop.store(true, Ordering::Relaxed);
                if let Some(t) = thread.take() {
                    let _ = t.join();
                }
            }
        }
    }
}

/// Manages hot-swapping between DXGI (borderless Win10 desktop) and WGC (dGPU gaming)
/// into a single persistent `Latest` texture on `encode_gpu`.
pub struct CaptureManager {
    encode_gpu: Gpu,
    pub latest: Arc<Mutex<Latest>>,
    pub size: (u32, u32),
    cursor: bool,
    target: CaptureTarget,
    active: Option<ActiveBackend>,
    active_method: Option<ActiveCaptureMethod>,
    /// Set to true by the DXGI thread when `DXGI_ERROR_ACCESS_LOST` occurs for 0 ms failover.
    pub dxgi_access_lost: Arc<AtomicBool>,
}

impl CaptureManager {
    pub fn new(
        encode_gpu: Gpu,
        target: CaptureTarget,
        cursor: bool,
        initial: ActiveCaptureMethod,
    ) -> Result<Self> {
        let latest = Arc::new(Mutex::new(Latest {
            texture: None,
            content: (0, 0),
            time: 0,
            seq: 0,
        }));
        let dxgi_access_lost = Arc::new(AtomicBool::new(false));
        let mut mgr = Self {
            encode_gpu,
            latest,
            size: (1920, 1080),
            cursor,
            target,
            active: None,
            active_method: None,
            dxgi_access_lost,
        };
        mgr.switch_to(initial)?;
        Ok(mgr)
    }

    pub fn active_method(&self) -> Option<ActiveCaptureMethod> {
        self.active_method
    }

    /// Hot-swaps the active capture backend without disturbing the persistent encoder.
    pub fn switch_to(&mut self, method: ActiveCaptureMethod) -> Result<()> {
        if self.active_method == Some(method) && self.active.is_some() {
            return Ok(());
        }
        // Only monitors support DXGI Desktop Duplication; windows always use WGC.
        let method = if matches!(self.target, CaptureTarget::Window(_) | CaptureTarget::FocusedWindow) {
            ActiveCaptureMethod::Wgc
        } else {
            method
        };
        // Start new backend cleanly before or after stopping old one.
        // Stop old first so we never keep duplicate capture overhead (especially iGPU DXGI).
        if let Some(old) = self.active.take() {
            old.stop();
        }
        self.active_method = None;
        self.dxgi_access_lost.store(false, Ordering::Release);

        let backend = match method {
            ActiveCaptureMethod::Wgc => self.start_wgc()?,
            ActiveCaptureMethod::Dxgi => match self.start_dxgi() {
                Ok(b) => b,
                Err(e) => {
                    eprintln!("amberplay: DXGI start failed ({}), falling back to WGC", e.message());
                    let b = self.start_wgc()?;
                    self.active = Some(b);
                    self.active_method = Some(ActiveCaptureMethod::Wgc);
                    return Ok(());
                }
            },
        };
        self.active = Some(backend);
        self.active_method = Some(method);
        Ok(())
    }

    fn start_wgc(&mut self) -> Result<ActiveBackend> {
        let interop = factory::<GraphicsCaptureItem, IGraphicsCaptureItemInterop>()?;
        let item: GraphicsCaptureItem = unsafe {
            match &self.target {
                CaptureTarget::Monitor(idx) => {
                    let (mon, _) = resolve_monitor(*idx)?;
                    interop.CreateForMonitor(mon)?
                }
                CaptureTarget::Window(h) => interop.CreateForWindow(HWND(*h as *mut _))?,
                CaptureTarget::FocusedWindow => interop.CreateForWindow(GetForegroundWindow())?,
            }
        };
        let sz = item.Size()?;
        self.size = (sz.Width.max(2) as u32 & !1, sz.Height.max(2) as u32 & !1);
        let inspectable = unsafe { CreateDirect3D11DeviceFromDXGIDevice(&self.encode_gpu.dxgi_device()?)? };
        let d3d: IDirect3DDevice = inspectable.cast()?;
        let pool = Direct3D11CaptureFramePool::CreateFreeThreaded(
            &d3d,
            DirectXPixelFormat::B8G8R8A8UIntNormalized,
            2,
            sz,
        )?;
        let gpu = self.encode_gpu.clone();
        let latest = self.latest.clone();
        let device = AgileDevice(d3d);
        let pool_size = Arc::new(Mutex::new(sz));
        pool.FrameArrived(&TypedEventHandler::<Direct3D11CaptureFramePool, windows::core::IInspectable>::new(
            move |p, _| {
                let Some(p) = p.as_ref() else { return Ok(()) };
                let frame = p.TryGetNextFrame()?;
                let content = frame.ContentSize()?;
                let time = frame.SystemRelativeTime()?.Duration;
                let access: IDirect3DDxgiInterfaceAccess = frame.Surface()?.cast()?;
                let tex: ID3D11Texture2D = unsafe { access.GetInterface()? };
                copy_into(&gpu, &latest, &tex, (content.Width as u32, content.Height as u32), time);
                let mut ps = pool_size.lock().unwrap();
                if content.Width != ps.Width || content.Height != ps.Height {
                    *ps = content;
                    p.Recreate(
                        device.get(),
                        DirectXPixelFormat::B8G8R8A8UIntNormalized,
                        2,
                        content,
                    )?;
                }
                Ok(())
            },
        ))?;
        let session = pool.CreateCaptureSession(&item)?;
        let _ = session.SetIsCursorCaptureEnabled(self.cursor);
        // Windows 11 removes the yellow capture border; ignored safely on Windows 10.
        let _ = session.SetIsBorderRequired(false);
        session.StartCapture()?;
        Ok(ActiveBackend::Wgc { session, pool, _item: item })
    }

    fn start_dxgi(&mut self) -> Result<ActiveBackend> {
        let CaptureTarget::Monitor(idx) = self.target else {
            return Err(windows::core::Error::new(
                windows::core::HRESULT(-1),
                "DXGI Desktop Duplication captures monitors only",
            ));
        };
        let (mon, mon_size) = resolve_monitor(idx)?;
        let (out_adapter, out_idx, out_luid) = find_output_for_monitor(mon).ok_or_else(|| {
            windows::core::Error::new(windows::core::HRESULT(-1), "monitor output not found in DXGI")
        })?;
        // Use the display-owning adapter (e.g. AMD iGPU on muxless laptops).
        let same_gpu = self.encode_gpu.same_adapter(out_luid);
        let cap_gpu = if same_gpu {
            self.encode_gpu.clone()
        } else {
            Gpu::on_index(out_adapter)?
        };
        let (dup, size) = unsafe {
            let adapter = cap_gpu.dxgi_device()?.GetAdapter()?;
            let output = adapter.EnumOutputs(out_idx)?;
            let out1: IDXGIOutput1 = output.cast()?;
            let dup = out1.DuplicateOutput(&cap_gpu.device)?;
            let d = dup.GetDesc();
            (dup, (d.ModeDesc.Width.max(2), d.ModeDesc.Height.max(2)))
        };
        self.size = (size.0 & !1, size.1 & !1);
        let _ = mon_size;

        // For cross-GPU (muxless), try shared texture first, else staging CPU bounce buffer.
        let cross_bridge = if same_gpu {
            CrossBridge::SameGpu
        } else {
            match try_shared_bridge(&cap_gpu, &self.encode_gpu, size.0, size.1) {
                Ok(b) => b,
                Err(_) => create_staging_bridge(&cap_gpu, &self.encode_gpu, size.0, size.1)?,
            }
        };

        let stop = Arc::new(AtomicBool::new(false));
        let stop2 = stop.clone();
        let latest = self.latest.clone();
        let enc_gpu = self.encode_gpu.clone();
        let access_lost = self.dxgi_access_lost.clone();
        let dup = SendDup(dup);
        let thread = std::thread::Builder::new()
            .name("dxgi-cap".into())
            .spawn(move || {
                let dup = dup;
                let mut bridge = cross_bridge;
                while !stop2.load(Ordering::Relaxed) {
                    let mut info = DXGI_OUTDUPL_FRAME_INFO::default();
                    let mut res = None;
                    match unsafe { dup.0.AcquireNextFrame(1, &mut info, &mut res) } {
                        Ok(()) => {
                            let first = latest.lock().unwrap().seq == 0;
                            if info.LastPresentTime != 0 || first {
                                if let Some(tex) = res.and_then(|r| r.cast::<ID3D11Texture2D>().ok()) {
                                    let t = if info.LastPresentTime != 0 {
                                        clock::qpc_to_ticks(info.LastPresentTime)
                                    } else {
                                        clock::now()
                                    };
                                    bridge.transfer(&cap_gpu, &enc_gpu, &tex, size, t, &latest);
                                }
                            }
                            let _ = unsafe { dup.0.ReleaseFrame() };
                        }
                        Err(e) if e.code() == DXGI_ERROR_WAIT_TIMEOUT => {
                            std::thread::sleep(std::time::Duration::from_millis(1));
                        }
                        Err(e) if e.code() == DXGI_ERROR_ACCESS_LOST => {
                            // Signal instant (0 ms) failover to WGC on exclusive fullscreen / mode change.
                            access_lost.store(true, Ordering::Release);
                            break;
                        }
                        Err(_) => {
                            access_lost.store(true, Ordering::Release);
                            break;
                        }
                    }
                }
            })
            .map_err(|e| windows::core::Error::new(windows::core::HRESULT(-1), e.to_string()))?;
        Ok(ActiveBackend::Dxgi { stop, thread: Some(thread) })
    }
}

impl Drop for CaptureManager {
    fn drop(&mut self) {
        if let Some(old) = self.active.take() {
            old.stop();
        }
    }
}

enum CrossBridge {
    SameGpu,
    Shared {
        src_shared: ID3D11Texture2D,
        dst_opened: ID3D11Texture2D,
    },
    Staging {
        cap_staging: ID3D11Texture2D,
        enc_dynamic: ID3D11Texture2D,
    },
}

unsafe impl Send for CrossBridge {}

fn try_shared_bridge(cap_gpu: &Gpu, enc_gpu: &Gpu, w: u32, h: u32) -> Result<CrossBridge> {
    let src_shared = cap_gpu.shared_texture(w, h, DXGI_FORMAT_B8G8R8A8_UNORM, D3D11_BIND_SHADER_RESOURCE)?;
    let dxgi_res: IDXGIResource = src_shared.cast()?;
    let handle = unsafe { dxgi_res.GetSharedHandle()? };
    let mut dst_opened: Option<ID3D11Texture2D> = None;
    unsafe { enc_gpu.device.OpenSharedResource(handle, &mut dst_opened)? };
    Ok(CrossBridge::Shared {
        src_shared,
        dst_opened: dst_opened.ok_or_else(|| windows::core::Error::new(windows::core::HRESULT(-1), "null shared texture"))?,
    })
}

fn create_staging_bridge(cap_gpu: &Gpu, enc_gpu: &Gpu, w: u32, h: u32) -> Result<CrossBridge> {
    let cap_staging = cap_gpu.staging_read_texture(w, h, DXGI_FORMAT_B8G8R8A8_UNORM)?;
    let desc = D3D11_TEXTURE2D_DESC {
        Width: w,
        Height: h,
        MipLevels: 1,
        ArraySize: 1,
        Format: DXGI_FORMAT_B8G8R8A8_UNORM,
        SampleDesc: DXGI_SAMPLE_DESC { Count: 1, Quality: 0 },
        Usage: D3D11_USAGE_DYNAMIC,
        BindFlags: D3D11_BIND_SHADER_RESOURCE.0 as u32,
        CPUAccessFlags: D3D11_CPU_ACCESS_WRITE.0 as u32,
        MiscFlags: 0,
    };
    let mut enc_dynamic = None;
    unsafe { enc_gpu.device.CreateTexture2D(&desc, None, Some(&mut enc_dynamic))? };
    Ok(CrossBridge::Staging {
        cap_staging,
        enc_dynamic: enc_dynamic.unwrap(),
    })
}

impl CrossBridge {
    fn transfer(
        &mut self,
        cap_gpu: &Gpu,
        enc_gpu: &Gpu,
        src: &ID3D11Texture2D,
        size: (u32, u32),
        time: i64,
        latest: &Mutex<Latest>,
    ) {
        match self {
            CrossBridge::SameGpu => copy_into(enc_gpu, latest, src, size, time),
            CrossBridge::Shared { src_shared, dst_opened } => {
                unsafe {
                    cap_gpu.context.CopyResource(&*src_shared, src);
                    cap_gpu.context.Flush();
                }
                copy_into(enc_gpu, latest, dst_opened, size, time);
            }
            CrossBridge::Staging { cap_staging, enc_dynamic } => {
                let (w, h) = size;
                unsafe {
                    cap_gpu.context.CopyResource(&*cap_staging, src);
                    let mut src_map = D3D11_MAPPED_SUBRESOURCE::default();
                    if cap_gpu.context.Map(&*cap_staging, 0, D3D11_MAP_READ, 0, Some(&mut src_map)).is_ok() {
                        let mut dst_map = D3D11_MAPPED_SUBRESOURCE::default();
                        if enc_gpu.context.Map(&*enc_dynamic, 0, D3D11_MAP_WRITE_DISCARD, 0, Some(&mut dst_map)).is_ok() {
                            let row_bytes = w as usize * 4;
                            for y in 0..h as usize {
                                let s = (src_map.pData as *const u8).add(y * src_map.RowPitch as usize);
                                let d = (dst_map.pData as *mut u8).add(y * dst_map.RowPitch as usize);
                                std::ptr::copy_nonoverlapping(s, d, row_bytes);
                            }
                            enc_gpu.context.Unmap(&*enc_dynamic, 0);
                        }
                        cap_gpu.context.Unmap(&*cap_staging, 0);
                        copy_into(enc_gpu, latest, enc_dynamic, size, time);
                    }
                }
            }
        }
    }
}
