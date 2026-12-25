//! Direct3D 11 device management with muxless dual-GPU adapter selection.
//!
//! Derived from r3clusionn/rbuf (MIT license), extended with:
//! - Smart adapter selection (`Auto` prefers dGPU: NVIDIA > AMD >= 2 GB > Intel >= 2 GB > iGPU).
//! - Display-owning adapter lookup for DXGI Desktop Duplication on muxless laptops.
//! - Vendor detection helper for UI encoder badges.

use amberplay_core::config::GpuPreference;
use windows::core::{Interface, Result};
use windows::Win32::Foundation::{HMODULE, LUID};
use windows::Win32::Graphics::Direct3D::{D3D_DRIVER_TYPE_UNKNOWN, D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_11_1};
use windows::Win32::Graphics::Direct3D11::{
    D3D11CreateDevice, ID3D11Device, ID3D11DeviceContext, ID3D11Multithread, ID3D11Texture2D,
    D3D11_BIND_FLAG, D3D11_CPU_ACCESS_READ, D3D11_CREATE_DEVICE_BGRA_SUPPORT,
    D3D11_CREATE_DEVICE_PREVENT_INTERNAL_THREADING_OPTIMIZATIONS, D3D11_CREATE_DEVICE_VIDEO_SUPPORT,
    D3D11_RESOURCE_MISC_SHARED, D3D11_SDK_VERSION, D3D11_TEXTURE2D_DESC, D3D11_USAGE_DEFAULT,
    D3D11_USAGE_STAGING,
};
use windows::Win32::Graphics::Dxgi::Common::{DXGI_FORMAT, DXGI_SAMPLE_DESC};
use windows::Win32::Graphics::Dxgi::{
    CreateDXGIFactory1, IDXGIAdapter1, IDXGIDevice, IDXGIFactory1, DXGI_ADAPTER_DESC1,
    DXGI_ADAPTER_FLAG_SOFTWARE,
};
use windows::Win32::Graphics::Gdi::HMONITOR;

pub const VENDOR_NVIDIA: u32 = 0x10DE;
pub const VENDOR_AMD: u32 = 0x1002;
pub const VENDOR_INTEL: u32 = 0x8086;

#[derive(Clone, Debug)]
pub struct AdapterInfo {
    pub index: u32,
    pub name: String,
    pub vendor_id: u32,
    pub dedicated_vram_mb: u64,
    pub luid: LUID,
    pub is_software: bool,
}

impl AdapterInfo {
    pub fn vendor_name(&self) -> &'static str {
        match self.vendor_id {
            VENDOR_NVIDIA => "NVIDIA",
            VENDOR_AMD => "AMD",
            VENDOR_INTEL => "Intel",
            _ => "Other",
        }
    }
}

#[derive(Clone)]
pub struct Gpu {
    pub device: ID3D11Device,
    pub context: ID3D11DeviceContext,
    pub adapter_index: u32,
    pub adapter_name: String,
    pub vendor_id: u32,
    pub dedicated_vram_mb: u64,
    pub luid: LUID,
}

unsafe impl Send for Gpu {}
unsafe impl Sync for Gpu {}

fn name_of(d: &DXGI_ADAPTER_DESC1) -> String {
    let n = d.Description.iter().position(|c| *c == 0).unwrap_or(d.Description.len());
    String::from_utf16_lossy(&d.Description[..n])
}

pub fn adapters() -> Result<Vec<AdapterInfo>> {
    let f: IDXGIFactory1 = unsafe { CreateDXGIFactory1()? };
    let mut out = Vec::new();
    let mut i = 0;
    while let Ok(a) = unsafe { f.EnumAdapters1(i) } {
        let d = unsafe { a.GetDesc1()? };
        out.push(AdapterInfo {
            index: i,
            name: name_of(&d),
            vendor_id: d.VendorId,
            dedicated_vram_mb: d.DedicatedVideoMemory as u64 / (1024 * 1024),
            luid: d.AdapterLuid,
            is_software: (d.Flags & DXGI_ADAPTER_FLAG_SOFTWARE.0 as u32) != 0,
        });
        i += 1;
    }
    Ok(out)
}

/// Picks the best adapter index according to `pref`.
/// `Auto` prefers NVIDIA > AMD >= 2 GB > Intel >= 2 GB > highest VRAM hardware adapter.
pub fn select_adapter_index(list: &[AdapterInfo], pref: GpuPreference) -> Option<u32> {
    let hw: Vec<&AdapterInfo> = list.iter().filter(|a| !a.is_software).collect();
    if hw.is_empty() {
        return list.first().map(|a| a.index);
    }
    match pref {
        GpuPreference::Index(i) => list.iter().find(|a| a.index == i).map(|a| a.index),
        GpuPreference::Nvidia => hw
            .iter()
            .find(|a| a.vendor_id == VENDOR_NVIDIA)
            .map(|a| a.index)
            .or_else(|| select_adapter_index(list, GpuPreference::Auto)),
        GpuPreference::Amd => hw
            .iter()
            .filter(|a| a.vendor_id == VENDOR_AMD)
            .max_by_key(|a| a.dedicated_vram_mb)
            .map(|a| a.index)
            .or_else(|| select_adapter_index(list, GpuPreference::Auto)),
        GpuPreference::Intel => hw
            .iter()
            .filter(|a| a.vendor_id == VENDOR_INTEL)
            .max_by_key(|a| a.dedicated_vram_mb)
            .map(|a| a.index)
            .or_else(|| select_adapter_index(list, GpuPreference::Auto)),
        GpuPreference::Auto => {
            if let Some(nv) = hw
                .iter()
                .filter(|a| a.vendor_id == VENDOR_NVIDIA)
                .max_by_key(|a| a.dedicated_vram_mb)
            {
                return Some(nv.index);
            }
            if let Some(amd) = hw
                .iter()
                .filter(|a| a.vendor_id == VENDOR_AMD && a.dedicated_vram_mb >= 2048)
                .max_by_key(|a| a.dedicated_vram_mb)
            {
                return Some(amd.index);
            }
            if let Some(intel) = hw
                .iter()
                .filter(|a| a.vendor_id == VENDOR_INTEL && a.dedicated_vram_mb >= 2048)
                .max_by_key(|a| a.dedicated_vram_mb)
            {
                return Some(intel.index);
            }
            hw.iter().max_by_key(|a| a.dedicated_vram_mb).map(|a| a.index)
        }
    }
}

/// Finds `(adapter_index, output_index, adapter_luid)` owning `mon` for DXGI Desktop Duplication.
pub fn find_output_for_monitor(mon: HMONITOR) -> Option<(u32, u32, LUID)> {
    let f: IDXGIFactory1 = unsafe { CreateDXGIFactory1().ok()? };
    let mut a = 0u32;
    while let Ok(adapter) = unsafe { f.EnumAdapters1(a) } {
        let mut o = 0u32;
        while let Ok(output) = unsafe { adapter.EnumOutputs(o) } {
            if unsafe { output.GetDesc() }.map(|d| d.Monitor == mon).unwrap_or(false) {
                let luid = unsafe { adapter.GetDesc1().ok()?.AdapterLuid };
                return Some((a, o, luid));
            }
            o += 1;
        }
        a += 1;
    }
    None
}

impl Gpu {
    pub fn new(pref: GpuPreference) -> Result<Gpu> {
        let list = adapters()?;
        let idx = select_adapter_index(&list, pref).unwrap_or(0);
        Self::on_index(idx)
    }

    pub fn on_index(adapter_index: u32) -> Result<Gpu> {
        unsafe {
            let f: IDXGIFactory1 = CreateDXGIFactory1()?;
            let a: IDXGIAdapter1 = f.EnumAdapters1(adapter_index)?;
            let desc = a.GetDesc1()?;
            let mut device = None;
            let mut context = None;
            D3D11CreateDevice(
                &a,
                D3D_DRIVER_TYPE_UNKNOWN,
                HMODULE::default(),
                // Prevents NVIDIA's driver from spinning a worker thread waiting on sparse calls.
                D3D11_CREATE_DEVICE_BGRA_SUPPORT
                    | D3D11_CREATE_DEVICE_VIDEO_SUPPORT
                    | D3D11_CREATE_DEVICE_PREVENT_INTERNAL_THREADING_OPTIMIZATIONS,
                Some(&[D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0]),
                D3D11_SDK_VERSION,
                Some(&mut device),
                None,
                Some(&mut context),
            )?;
            let device = device.unwrap();
            let context = context.unwrap();
            let mt: ID3D11Multithread = context.cast()?;
            let _ = mt.SetMultithreadProtected(true);
            Ok(Gpu {
                device,
                context,
                adapter_index,
                adapter_name: name_of(&desc),
                vendor_id: desc.VendorId,
                dedicated_vram_mb: desc.DedicatedVideoMemory as u64 / (1024 * 1024),
                luid: desc.AdapterLuid,
            })
        }
    }

    pub fn is_nvidia(&self) -> bool {
        self.vendor_id == VENDOR_NVIDIA
    }

    pub fn same_adapter(&self, other_luid: LUID) -> bool {
        self.luid.LowPart == other_luid.LowPart && self.luid.HighPart == other_luid.HighPart
    }

    pub fn dxgi_device(&self) -> Result<IDXGIDevice> {
        self.device.cast()
    }

    pub fn texture(
        &self,
        width: u32,
        height: u32,
        format: DXGI_FORMAT,
        bind: D3D11_BIND_FLAG,
    ) -> Result<ID3D11Texture2D> {
        self.texture_with_misc(width, height, format, bind, 0)
    }

    pub fn shared_texture(
        &self,
        width: u32,
        height: u32,
        format: DXGI_FORMAT,
        bind: D3D11_BIND_FLAG,
    ) -> Result<ID3D11Texture2D> {
        self.texture_with_misc(width, height, format, bind, D3D11_RESOURCE_MISC_SHARED.0 as u32)
    }

    fn texture_with_misc(
        &self,
        width: u32,
        height: u32,
        format: DXGI_FORMAT,
        bind: D3D11_BIND_FLAG,
        misc: u32,
    ) -> Result<ID3D11Texture2D> {
        let desc = D3D11_TEXTURE2D_DESC {
            Width: width,
            Height: height,
            MipLevels: 1,
            ArraySize: 1,
            Format: format,
            SampleDesc: DXGI_SAMPLE_DESC { Count: 1, Quality: 0 },
            Usage: D3D11_USAGE_DEFAULT,
            BindFlags: bind.0 as u32,
            CPUAccessFlags: 0,
            MiscFlags: misc,
        };
        let mut t = None;
        unsafe { self.device.CreateTexture2D(&desc, None, Some(&mut t))? };
        Ok(t.unwrap())
    }

    pub fn staging_read_texture(
        &self,
        width: u32,
        height: u32,
        format: DXGI_FORMAT,
    ) -> Result<ID3D11Texture2D> {
        let desc = D3D11_TEXTURE2D_DESC {
            Width: width,
            Height: height,
            MipLevels: 1,
            ArraySize: 1,
            Format: format,
            SampleDesc: DXGI_SAMPLE_DESC { Count: 1, Quality: 0 },
            Usage: D3D11_USAGE_STAGING,
            BindFlags: 0,
            CPUAccessFlags: D3D11_CPU_ACCESS_READ.0 as u32,
            MiscFlags: 0,
        };
        let mut t = None;
        unsafe { self.device.CreateTexture2D(&desc, None, Some(&mut t))? };
        Ok(t.unwrap())
    }
}

pub fn texture_size(t: &ID3D11Texture2D) -> (u32, u32) {
    let mut d = D3D11_TEXTURE2D_DESC::default();
    unsafe { t.GetDesc(&mut d) };
    (d.Width, d.Height)
}

/// Raises process GPU scheduling priority (realtime, falling back to high).
/// Helpful so a GPU-bound game doesn't starve the encoder.
pub fn raise_gpu_priority() -> std::result::Result<(), u32> {
    use windows::core::s;
    use windows::Win32::Foundation::HANDLE;
    use windows::Win32::System::LibraryLoader::{GetProcAddress, LoadLibraryA};
    use windows::Win32::System::Threading::GetCurrentProcess;
    const HIGH: i32 = 4;
    const REALTIME: i32 = 5;
    unsafe {
        let m = LoadLibraryA(s!("gdi32.dll")).map_err(|e| e.code().0 as u32)?;
        let f = GetProcAddress(m, s!("D3DKMTSetProcessSchedulingPriorityClass")).ok_or(0xC000_0139u32)?;
        let set: unsafe extern "system" fn(HANDLE, i32) -> i32 = std::mem::transmute(f);
        match set(GetCurrentProcess(), REALTIME) {
            0 => Ok(()),
            _ => match set(GetCurrentProcess(), HIGH) {
                0 => Ok(()),
                status => Err(status as u32),
            },
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn mk(index: u32, vendor_id: u32, vram: u64) -> AdapterInfo {
        AdapterInfo {
            index,
            name: String::new(),
            vendor_id,
            dedicated_vram_mb: vram,
            luid: LUID::default(),
            is_software: false,
        }
    }

    #[test]
    fn auto_prefers_nvidia_dgpu_over_igpu() {
        let list = vec![mk(0, VENDOR_AMD, 512), mk(1, VENDOR_NVIDIA, 4096)];
        assert_eq!(select_adapter_index(&list, GpuPreference::Auto), Some(1));
        assert_eq!(select_adapter_index(&list, GpuPreference::Amd), Some(0));
        assert_eq!(select_adapter_index(&list, GpuPreference::Nvidia), Some(1));
        assert_eq!(select_adapter_index(&list, GpuPreference::Index(0)), Some(0));
    }
}
