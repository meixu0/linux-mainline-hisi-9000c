# patches/

6.18 kernel patch series for the HUAWEI Kirin 9000C (`charlotte`) board.
Baseline: upstream `v6.18`. Apply in order with `git am`.

| # | Subject | Area |
|---|---|---|
| 0001 | arm64: dts: hisilicon: add QHW-100 (charlotte) board support | DTS |
| 0002 | tty: serial: add uart_v500 serial console driver | console |
| 0003 | misc: add dss-power-probe diagnostic driver | display recon |
| 0004 | ufs: core: add HUF S per-core queue support for charlotte | UFS core |
| 0005 | ufs: host: add ufshcd-charlotte variant driver | UFS host |
| 0006 | ufs: charlotte: negotiate HS-G4 through the private UniPro window | UFS speed |
| 0007 | pci: dwc: add charlotte PCIe host support | PCIe |
| 0008 | arm64: dts: charlotte: enable PCIe1 with a 64-bit BAR window | DTS |
| 0009 | pci: dwc: charlotte: release PCIe1 through the platdrv FF-A partition | PCIe |
| 0010 | drm/amdgpu: enable bus mastering and refresh the SI VRAM aperture | GPU |
| 0011 | drm/amdgpu: report the 56 MiB charlotte aperture and force GTT WC | GPU |
| 0012 | drm/amdgpu: keep charlotte user-space VRAM mappings in GTT | GPU |
| 0013 | drm/amdgpu: add the SI PASID TLB flush callback | GPU |
| 0014 | drm/amdgpu: use I/O accessors for SI reset magic and UVD messages | GPU |
| 0015 | drm/amdgpu: restore DCE vblank and pageflip IRQs after a modeset | GPU |
| 0016 | drm/amdgpu: only unpin the old FB when legacy set_base pinned it | GPU |
| 0017 | cpufreq: charlotte: add hw_vote based CPUFreq support | cpufreq |
| 0018 | arm64: dts: charlotte: split the PCIe1 windows like the running board | DTS |

## Status

0001-0018 are functional.  PCIe1 (the external x1 slot) trains, enumerates
and gives the card a 256 MiB BAR0; on this board BAR0 is relocated to bus
`0x90000000` and the CPU reaches 56 MiB of it through the low window at
`0xea200000`.  0009 also programs the inbound iATU windows for device DMA
(do **not** use `dma-ranges` for this board, see the doc).

amdgpu brings up VBIOS, VRAM, GART, DPM and the display connectors, and
reaches X11 GNOME, Weston and GNOME Wayland with radeonsi (GL 4.6 /
GLES 3.2).  The SI VRAM window, GTT cache policy, user-space GTT policy,
PASID TLB flush and 8-byte-safe VRAM accessors are patches 0010-0014;
patch 0015 restores the DCE vblank/pageflip IRQ masks after a modeset,
which fixes 4K↔1080p switching (verified under Wayland and X11);
patch 0016 only unpins the old FB when the legacy set_base path holds
a pin, removing the session-start ttm_bo_unpin warning.  The boot-time
4K fbcon pin failure is avoided by disabling DRM fbdev
(`drm_kms_helper.fbdev_emulation=0`, a boot config rather than a
patch) while the compositor keeps 4K.  See
`docs/amdgpu_bringup_zh.md` for the evidence and the remaining
observations.

Patch 0017 adds the `charlotte-hv` CPUFreq driver.  The three CPU
clusters have no mainline clock provider, so the driver votes through the
vendor hw_vote block at `0xff340000` and exposes 335–1550 MHz (little),
335–2180 MHz (middle) and 1120–2300 MHz (big) through OPP tables.
`schedutil` and the `userspace` governor both work; pinning a frequency
changes `scaling_cur_freq` and the hardware result readback
(`cpuinfo_cur_freq`).  See `docs/cpufreq_zh.md`.

Patch 0018 splits the PCIe1 windows as used on the running board: a
1 MiB 32-bit non-prefetchable window for the registers/ROM, plus the
56 MiB 64-bit prefetchable window at bus `0x90000000` (CPU `0xea200000`)
for the Oland BAR0.  PCIe1 and amdgpu were validated with this split.


## Apply

```sh
git clone --depth 1 --branch v6.18 <linux.git> linux-6.18
cd linux-6.18
git am /path/to/patches/*.patch
```

The series has been verified with `git am` on a clean `v6.18` checkout: all
eighteen commits replay without conflicts.

## Notes

- Patch 0004 touches the mainline UFS core; keep it before 0005/0006.
- Patch 0007 depends on `CONFIG_PCIE_DW_HOST`, which it selects through its own
  Kconfig entry.
- Debug prints are deliberately `dev_dbg`; enable dynamic debug only when
  investigating.
