//! The PC's installed memory and graphics card, for the memory estimate of the Graphics screen.

use serde::Serialize;

#[derive(Serialize, Debug, Default)]
#[serde(rename_all = "camelCase")]
pub struct Hardware {
    /// Installed RAM in MB; null when unknown.
    pub ram_mb: Option<u64>,
    /// The adapter with the most dedicated video memory; both null when none was found.
    pub gpu_name: Option<String>,
    pub vram_mb: Option<u64>,
}

const MB: u64 = 1 << 20;

pub fn detect() -> Hardware {
    let (gpu_name, vram_mb) = gpu().unzip();
    Hardware { ram_mb: ram_mb(), gpu_name, vram_mb }
}

#[cfg(windows)]
fn ram_mb() -> Option<u64> {
    use windows_sys::Win32::System::SystemInformation::{GlobalMemoryStatusEx, MEMORYSTATUSEX};
    let mut s: MEMORYSTATUSEX = unsafe { std::mem::zeroed() };
    s.dwLength = std::mem::size_of::<MEMORYSTATUSEX>() as u32;
    (unsafe { GlobalMemoryStatusEx(&mut s) } != 0 && s.ullTotalPhys > 0).then(|| s.ullTotalPhys / MB)
}

#[cfg(windows)]
fn gpu() -> Option<(String, u64)> {
    use windows::Win32::Graphics::Dxgi::{CreateDXGIFactory1, IDXGIFactory1, DXGI_ADAPTER_FLAG_SOFTWARE};
    let factory: IDXGIFactory1 = unsafe { CreateDXGIFactory1() }.ok()?;
    (0..)
        .map_while(|i| unsafe { factory.EnumAdapters1(i) }.ok())
        .filter_map(|a| unsafe { a.GetDesc1() }.ok())
        .filter(|d| d.Flags & DXGI_ADAPTER_FLAG_SOFTWARE.0 as u32 == 0 && d.DedicatedVideoMemory > 0)
        .max_by_key(|d| d.DedicatedVideoMemory)
        .map(|d| {
            let len = d.Description.iter().position(|&c| c == 0).unwrap_or(d.Description.len());
            (String::from_utf16_lossy(&d.Description[..len]), d.DedicatedVideoMemory as u64 / MB)
        })
}

#[cfg(not(windows))]
fn ram_mb() -> Option<u64> {
    None
}

#[cfg(not(windows))]
fn gpu() -> Option<(String, u64)> {
    None
}

#[cfg(all(test, windows))]
mod tests {
    use super::*;

    #[test]
    fn reads_the_installed_memory() {
        assert!(detect().ram_mb.is_some_and(|mb| mb > 0));
    }
}
