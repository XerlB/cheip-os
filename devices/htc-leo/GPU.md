# HD2: GPU acceleration (Adreno 200) with the mainline kernel and Mesa

Status: **study only. Nothing here was tried on the phone.** What was checked
on the PC is marked "checked"; what was concluded by reading code is marked
"deduced"; what nobody knows yet is marked "unknown". Source names are in
brackets and listed in section 9.

Short answer: the mainline kernel and Mesa already contain an Adreno 200
(a2xx) driver. What is missing is the board side (power rail, clocks, device
tree node, firmware files) and the way the finished frames reach our own
display driver. It is a bet of weeks, the first real milestone is a spinning
triangle, and the gain for the Cheip shell is real but not measured
(section 7).

## 1. What the shell does today

- The shell draws every frame on the CPU (Slint software renderer) into a
  dumb buffer; `devices/htc-leo/pkg/shell.env` only sets the scale factor.
  `system/cheip-session` picks `linuxkms-software` because there is no
  `/dev/dri/renderD128` [cheip-session, README.md of the device].
- The screen is the UEFI framebuffer, scanned by the MDP (display engine).
  `htcleo-mdp3` (patches 0080/0081) is in the APKBUILD; its page flip mode
  (`mode=2`) is not proven yet (frame interrupt never arrived in `mode=1`)
  [memory notes of 23 Dec, MDP-GPU.md].
- Earlier measurements by earlier work (not repeated now): 30 ms per frame on
  the home screen, 50 ms in settings, 85 ms on the lock screen; 11.6 fps
  full-screen after the wallpaper fix [MDP-GPU.md section 2, memory notes].
  The CPU is already at 998 MHz.

## 2. (a) What the kernel needs for a2xx on the QSD8250

### 2.1 What mainline gives us (checked in the 7.1.6 tree)

- `drivers/gpu/drm/msm/adreno/a2xx_catalog.c`: chip id `0x02000000`,
  revision 200, **256 KiB GMEM**, firmware `yamato_pm4.fw` and
  `yamato_pfp.fw`. Same file has a 201 (i.MX51, 128 KiB), 220 and 225.
- `a2xx_gpu.c` and `a2xx_gpummu.c`: the a2xx has its **own small MMU**
  ("GPUMMU"), so no IOMMU is needed. Page table = 256 KiB of coherent
  memory, GPU address space 16 MiB .. about 256 MiB, 4 KiB pages.
- `DRM_MSM=m` is **already in our kernel config** (`config-htc-leo.armv7`,
  with MDP4, MDP5 and DPU off), so `msm.ko` (13.9 MB with debug info in the
  work build) is built already. Nothing loads it because there is no
  device-tree node [checked: `work/chk6/kb2/drivers/gpu/drm/msm/msm.ko`,
  `modinfo`, `strings`]. Whether the module is in the installed image is not
  checked (see command list, section 8).
- The device-tree node of the mainline example (i.MX53, `imx53.dtsi`):
  compatible `amd,imageon-200.0` + `amd,imageon`, `reg` of 0x20000 bytes,
  `reg-names = "kgsl_3d0_reg_memory"`, one interrupt, `clock-names =
  "core_clk", "mem_iface_clk"`. The driver reads exactly these names
  (`adreno_gpu.c`: `kgsl_3d0_reg_memory`, `core_clk`; `msm_gpu.c`: first
  interrupt, all clocks of the node) [checked].
- The chip id comes from the compatible string, not from a register
  (`adreno_device.c`, `find_chipid`), so no register read is needed to
  recognise the GPU [checked].

### 2.2 What the HD2 has, from the old Android port

| Item | Value | Source |
|---|---|---|
| Registers | `0xA0000000`..`0xA001FFFF` | `board-htcleo.c` `kgsl_3d0_resources` |
| Interrupt | `INT_GRAPHICS` = **20** (`INT_MDP` = 19, which our MDP node already uses) | tytung `irqs.h` lines 44-45 |
| GPU clock | clock regime **56** (`GRP_CLK`) | tytung `clock-wince.c`, `new_clk_enable()`; memory notes (EDK2 table: GRP 56) |
| GPU memory interface clock | clock regime **55** (`IMEM_CLK`) | same |
| Pad/bus clock | `grp_pclk` was missing even on Android ("no grp_pclk, continuing") | `akprof_dmesg-ics-working.txt` line 182 |
| Power rail | a **separate rail** "rail 0", put in manual mode, switched off, 100 ms wait, then on: `PCOM_CLK_REGIME_SEC_RAIL_CONTROL` (mode 1), `..._RAIL_DISABLE`, `..._RAIL_ENABLE` | `board-htcleo.c` `htcleo_kgsl_power*`, `htcleo_init()` |
| Reset | `do_grp_reset()` writes `0x20000` into the clock controller at `+0x214` before anything else | `board-htcleo.c` |
| Direct clock-controller sequence | in the WinCE-mode clock code, `set_grp_clk()` touches `CLK_CTL+0x00 (bit 3)`, `+0x84 GRP_NS`, `+0x208 AXI_RESET`, `+0x214/+0x218 ROW_RESET`, `+0x284 VDD_GRP_GFS_CTL`, `+0x290 RAIL_CLAMP_IO`; but `pc_clk_enable()` returns before it for GRP/IMEM because the regime call (`SEC_ENABLE` 55/56) handles them. So the modem probably does this itself. | tytung `clock-wince.c` lines 236-300, 885-945 (read; the second point is deduced) |
| GPU rate | the board data has `gpu_freq = 0` and one power level (no rate change); a 128 MHz bus vote | `board-htcleo.c` `kgsl_3d0_pdata` |
| Memory | the Android port reserved an **8 MiB GPU area in the SMI** (`MSM_GPU_PHYS_SIZE`) | `board-htcleo.h` |
| Android used it | dmesg shows `msm_kgsl: initilized dev=1 mmu=on` and the two firmware requests, so the GPU did start on this phone with the (WinCE-booted) modem | `akprof_dmesg-ics-working.txt` lines 400-402 |

The PCOM command numbers of the rail commands (`SEC_RAIL_DISABLE` 95,
`ENABLE` 96, `CONTROL` 97, `SEC_ENABLE` 50) are **the same** in our
`msm-proc_comm.h` and in the Android `proc_comm.h` [checked by script].
Whether this modem accepts the rail commands from Linux is unknown (the
modem refuses `PCOM_CLKCTL_RPC_*`, the `SEC_*` family works [memory notes]).

### 2.3 What is missing, in order of risk

1. **Rail.** No driver. The msm driver can take an optional `vdd` regulator
   (`msm_gpu.c`: `devm_regulator_get(dev, "vdd")`, optional). The clean fix is
   a 40-line regulator that calls the three PCOM rail commands (unwritten).
2. **Clocks 55 and 56 in our clock provider.** The provider only registers
   the ids listed in `qcom,clk-ids`; the pending patch adds them (index 11 =
   IMEM, 12 = GRP). Our `set_rate` goes to `PCOM_CLKCTL_RPC_SET_RATE`, which
   the modem refuses; the msm driver ignores the error but asks for 200 MHz
   (`adreno_get_pwrlevels`: a2xx falls back to 200 MHz without an OPP table)
   and later for 27 MHz (`disable_clk`). Harmless but noisy; the clean fix is
   "ignore set_rate for 55/56", like the UART special case in patch 0074.
3. **A register is written during probe.** `msm_gpu_init()` allocates the
   ring buffer and maps it into the GPU address space, which calls
   `a2xx_gpummu_map()`, which writes `MH_MMU_INVALIDATE`. This happens
   **before** the driver turns any clock or regulator on [deduced from
   `msm_gpu.c`, `msm_gem.c`, `a2xx_gpummu.c`]. On the i.MX53 the clocks are
   on by default. On the HD2 an access with the rail or clock off can hang the
   bus (the whole phone freezes). So both must already be on when the node
   probes, or `a2xx_gpummu_map()` must skip the write while the GPU is
   powered down (small kernel patch, not written).
4. **Firmware** (section 4) and a **probe without firmware is not a safe
   test**, because of point 3 (the firmware is loaded after the maps).
5. The interrupt is requested with `IRQF_TRIGGER_HIGH`; our VIC driver
   supports that (`msm_irq_set_type`). MDP's interrupt looked like a level
   that never arrives [memory notes]; the same trouble could appear here.
   Unknown.
6. Bus (EBI1) clock vote: optional in the driver (`"bus"`), the old kernel
   voted 128 MHz. Unknown what rate the memory bus has when Linux runs; it
   caps GPU memory speed.

### 2.4 What is prepared

`kernel/pending/0100-dts-htc-leo-adreno-200-gpu-node-disabled.patch`: the
node in `qcom-qsd8250.dtsi` (disabled), the two clock ids added to
`qcom,clk-ids`, and the `clocks` of the node in the HD2 file. Compile-checked
(cpp + dtc on the patched tree of image 9, the resulting node shows the right
registers, interrupt 20 and clocks 12/11) and `git apply --check` passes on
that tree; not tried on the phone; not in the APKBUILD; node stays disabled.

## 3. (b) Display and GPU in the msm driver, and our MDP3 driver

Checked in `drivers/gpu/drm/msm/msm_drv.c` and `adreno/adreno_device.c`:

- The msm module has **three DRM driver descriptions**: GPU + display in one
  device, display only (`msm_kms_driver`), and **render only**
  (`msm_gpu_driver`, features `DRIVER_RENDER`, no modesetting).
- `adreno_probe()` chooses the render-only form when the node is compatible
  with `amd,imageon` (our node is) or when the module parameter
  `separate_gpu_kms=1` is set. In that form the GPU is **its own DRM device
  and needs no display part at all**. This is the "gpu only" mode.
- Because MDP4, MDP5 and DPU are off in our config, msm.ko has no display
  code anyway. The GPU would appear as a render node (`renderD128`) next to
  the card of `htcleo-mdp3` (and simpledrm).
- The render device exports and imports dma-buf (`msm_gem_prime_import_sg_table`
  is set in the render-only driver). `htcleo-mdp3` uses GEM DMA (CMA) helpers,
  so its dumb buffers are physically contiguous and can be exported as dma-buf.

**How frames get to the screen.** Three ways, from the cleanest:

- **A. Mesa render-only offload ("kmsro"):** the shell opens the display card
  through GBM; Mesa allocates the scanout buffer on the display driver and
  renders into it with the GPU of the render node. Needs: (1) `htcleo-mdp3`
  in mode 2 working; (2) Mesa to accept the driver name `htcleo-mdp3`.
  On the host Fedora Mesa 26.3.2 every display driver name is a separate
  symlink in `/usr/lib64/dri/` to `libdril_dri.so`, and `libdril_dri.so` has
  one entry point per name (`__driDriverGetExtensions_mxsfb_drm`, ...); there is
  no `htcleo-mdp3` [checked on the PC]. Options: build Mesa with the name
  added (an Alpine `mesa` patch), or change the DRM driver name in patch 0080
  to a name that is already known (hack, unverified that the generic
  render-offload code then finds the msm node: unknown). Mesa source could not
  be read (see section 9), so this is deduced from file names only.
  The Linux side is a known soft spot: a 2026 kernel mail thread says msm's
  GBM backend and Mesa kmsro disagree about which device allocates the buffer
  (kmsro uses dumb buffers from the display driver, Rob Clark calls that
  "problematic") [lkml 2603.0/09177]. Expect trouble.
- **B. Render on the GPU, copy on the CPU:** render into a GBM buffer made on
  the render node, then `memcpy` it into a dumb buffer of simpledrm or
  htcleo-mdp3. A full 480x800 XRGB8888 frame is 1.5 MB; writing 1.5 MB into a
  normal dumb buffer took 1.8 ms [`fbbench` result in memory notes], the read
  from GPU memory adds a cache step. This needs **no** support in Mesa for our
  display driver and works with simpledrm today. It needs a new small display
  backend in the vendored `i-slint-backend-linuxkms` (the existing
  `femtovg_mdp` / `mdpdisplay.rs` pair is the pattern; the shell is not
  changed here). Best first target.
- **C. The Lumia trick does not apply.** On the Lumia the GPU has no MMU, so a
  buffer's GPU address is its physical address and the shell writes that
  address into the MDP registers (`display/mdpdisplay.rs`, `MSM_INFO_GET_IOVA`).
  On the a2xx the address is a virtual address in the GPU's own page table, so
  it is not the physical address. Do not copy that path.

Side effect to know: `system/cheip-session` switches the shell to GPU
rendering by itself as soon as `/dev/dri/renderD128` exists (with a fall-back
to the CPU after two crashes in two minutes). The first GPU tests must create
`/var/lib/cheip/gpu-ui-off` first, so the session stays on the CPU.

## 4. Firmware files (never commit)

- `yamato_pm4.fw` and `yamato_pfp.fw` are in **linux-firmware**, directory
  `qcom/`, licence "Redistributable, BSD-3-Clause, see LICENSE.qcom_yamato"
  [WHENCE of linux-firmware 20261124, "Driver: adreno"]. The WHENCE note says
  they were generated from the **Freescale/EfikaMX i.MX kernel headers** with
  four zero bytes added in front. They are therefore the i.MX53 build of the
  same AMD core family. **Unknown** whether they run on the Qualcomm QSD8250
  (the Android kernel asked for files of the same names, but with Qualcomm's own
  content from `/system/etc/firmware`). If they do not, the owner can copy the
  two files from his own HD2 Android image; they must not be committed.
- Where users get them: with the `linux-firmware` packages of the distribution
  (check the Alpine package name with `apk search yamato`, unknown now),
  installed to `/lib/firmware/qcom/`. The driver tries both `qcom/` and the
  plain path (`adreno_request_fw`).
- The images of this repository must carry no firmware blob in git; if it
  turns out to be needed, the pmaports package pulls the distribution package,
  same as `linux-firmware-brcm` for Wi-Fi.
- The driver prints "Legacy firmware detected, disabling protection support"
  for old ucode without a version word (`a2xx_gpu.c`); that is only a warning.

## 5. (c) Mesa and Slint

### Mesa (freedreno a2xx)

- The Mesa docs say freedreno covers "Adreno 2xx-6xx" [docs.mesa3d.org]. The
  a2xx back end uses the **ir2** shader compiler (NIR based since 2018-2019,
  Jonathan Marek's series) and was passing deqp work in 2019 [mesa-dev
  threads, MR 1882 title].
- **Checked on the PC:** `libgallium-26.3.2.so` (Fedora, December 2026)
  contains the a2xx chip names (`FD200`, `FD201`, `FD205`, `FD220`, `FD225`)
  and the a2xx-only debug texts, so the a2xx code is still built in current
  Mesa. Whether the **Alpine armv7** build includes freedreno is not
  checked (`apk info -L mesa-dri-gallium` on the phone shows it).
- **Unknown:** the real GLES version and feature set of a2xx today (a2xx is
  GLES 2.0 hardware; Mesa's GLES3 is not available on it, from memory), the
  size limits of the ir2 shader compiler, texture format support, and whether
  recent Mesa still renders correctly on a200. I found no published
  benchmark of a200 on mainline (searched). Nobody can say until
  `es2gears`/`glmark2-es2` run on the phone.

### Slint renderers

- The shell's `device` feature builds **FemtoVG (OpenGL ES 2.0) and the
  software renderer**; `device-skia` additionally builds Skia on OpenGL
  (`shell/Cargo.toml`). The linuxkms backend creates a GLES **2.0** context for
  FemtoVG (`renderer/femtovg.rs`), so a2xx's level is enough on paper. FemtoVG
  fits a small GPU best (few shader programs); Skia (Ganesh) wants more
  shader features and extensions; treat it as out of reach on a2xx (unknown).
- FemtoVG tessellates paths on the CPU and needs a stencil buffer for filled
  shapes. On a tile-based GPU with 256 KB of GMEM that means many tiles for
  a 480x800 frame (deduced, not measured), which costs. Whether FemtoVG's
  shaders compile with ir2 is **unknown and is the main risk**.
- `ctl_wl.rs` already has a GPU adapter for apps' dma-buf frames
  (`CHEIP_RENDERER=gpu`, EGL image import). It would be tried only after the
  shell itself draws on the GPU.
- Backflip's `devices/motorola-backflip/GLES1-UI.md` shows the repository's
  fall-back idea when only fixed-function GPUs exist; the a200 is not that
  case (it has shaders).

## 6. RAM and disk cost (estimate, deduced from the code)

Approximate extra memory when the shell moves from software to GLES2:

| Item | Size |
|---|---|
| GPU page table (kernel, coherent) | 256 KB |
| Ring buffer and misc kernel buffers | under 1 MB |
| Scanout / render buffers, 3 x 1.5 MB | 4.5 MB |
| FemtoVG atlases and textures (wallpaper 1.5 MB, glyph and image atlases) | roughly 5 to 10 MB (not measured) |
| Mesa `libgallium` pages actually used | roughly 5 to 10 MB |
| `msm.ko` stripped | about 3 to 4 MB (13.9 MB with debug info today) |

Total about 15 to 30 MB of 452 MB. Acceptable; the zram swap remains. Disk
for Mesa (libgallium and LLVM-free build) a few tens of MB. All numbers are
estimates.

## 7. (d) Is the CPU renderer acceptable, and would the GPU be faster?

- **CPU renderer.** Usable, not smooth. The earlier numbers (30/50/85 ms) mean
  about 33 fps on the home screen at best and 12 fps on the lock screen, with
  one core fully busy. 60 fps is impossible on the CPU; the lag the owner
  sees is real. Cheaper CPU work is still available (RGB565 buffer, cached
  icon rasters, less overdraw) and does not need a GPU; none of it is part of
  this study.
- **GPU, estimate.** The Adreno 200 of the QSD8250 is a 65 nm part, clock
  reported as 133 MHz in public hardware tables (not verified; the GPU rate
  Linux will get is unknown), one pixel pipe, 256 KB tile memory. At 133 Mpixel
  per second peak, one full-screen layer (0.38 Mpixel) costs under 3 ms, so a
  home screen with 4 to 6 layers is roughly 10 to 20 ms if the memory bus is
  not the limit. FemtoVG's CPU part (building the drawing list, path
  tessellation) is extra and unknown on a Scorpion. Honest range: **about
  1.5x to 3x faster on blend-heavy screens, and most of the CPU time freed
  for the apps**, but only if FemtoVG's shaders work. If they do not, the GPU
  is of no use to the shell at all.
- The part that clearly gains is CPU load and heat: today the CPU does the
  wallpaper scaling and blends, exactly what a GPU does best. The part that
  may not gain: path-heavy screens (icons, rounded shapes) where FemtoVG
  works on the CPU.
- **Decision rule.** Do not plan the shell around the GPU before the
  `es2gears` / `glmark2` numbers from step 6 exist. If the GPU cannot beat
  25 ms per frame on a blend test, stay on the CPU and optimise it.

## 8. Ranked step plan

Marks: **S** = safe study (PC only), **P** = needs a phone test, **F** = may
freeze the phone (power-key hold or battery pull to recover; never writes
flash).

1. **S** Read this note; decide to go on. No phone.
2. **S** Check packaging on the PC: names of the Alpine packages for
   `linux-firmware` (yamato files), `mesa-dri-gallium` for armv7 (freedreno
   included?), `mesa-egl`, `mesa-gbm`, `mesa-demos` (`es2gears`). No phone.
3. **P (read only)** On the phone, with the installed image, run the list in
   section 8.1: is `msm.ko` there, is Mesa there, what do the clock
   controller registers around GRP look like now. The last part only reads
   the clock controller (always readable, same as the SCPLL reads done before),
   not the GPU.
4. **P** Finish the display side first: `htcleo-mdp3` mode 1 (interrupt) then
   mode 2 (flip) from MDP-GPU.md. The GPU is of no use to the user without it,
   except for way B (copy), which only needs simpledrm.
5. **P** Build an image with pending patch 0100 and `55 56` in
   `qcom,critical-clk-ids` (still no `gpu` node enabled). Re-read the same
   clock registers; `GLBL_CLK_ENA` (`0xA8600000`) bit 3 should be set if
   regime 56 turned the GRP clock on. One regime call per boot. Risk: the
   modem refusing or hanging on the first use of regimes 55/56 from Linux is
   unknown (low). Note: the clock framework may also call the disable op on
   unused clocks at the end of boot; the "critical" setting prevents that.
6. **F** Write the rail regulator (about 40 lines, calls
   `PCOM_CLK_REGIME_SEC_RAIL_CONTROL(0, 1)`, `..._RAIL_ENABLE(0)` after a
   disable and 100 ms, as the Android board code does) and mark it
   `regulator-boot-on`/`always-on` for the first try. Boot with clocks and rail
   on and **read one GPU register** from user space with the read-only tool:
   `RBBM_PERIPHID1` = register 0x3f9 -> byte address `0xA0000FE4`. First
   access to the GPU bus: freeze is possible. Expected: a stable value, not
   a bus lock. Do nothing else in that boot.
7. **F** Patch `a2xx_gpummu_map()` so it does not write while the GPU is
   powered down (or keep rail and clocks on from boot), drop `gpu-ui-off`
   in place, add the firmware files by hand to `/lib/firmware/qcom/`, enable
   the node (`status = "okay"`). Watch `dmesg` for: probe, firmware load,
   hardware init, `RBBM` errors, interrupt count in `/proc/interrupts`. A bad
   firmware (i.MX build) shows here as a hang of the command processor, not a
   freeze of the phone, if the interrupt works.
8. **P** Mesa: `modetest`-free tests on the render node only: `es2_info` /
   `eglinfo`, `es2gears` off-screen (`-fullscreen` not needed), `glmark2-es2-drm`
   with `--off-screen`; record frames per second and the shader compile
   failures (set `FD_MESA_DEBUG=` options as listed by Mesa).
9. **P** Way B: new display backend in the vendored Slint linuxkms (GPU render
   on the render node, CPU copy into the dumb buffer), `CHEIP_RENDERER` /
   `SLINT_BACKEND` switch. Measure with `SLINT_DEBUG_PERFORMANCE`. This is
   the first point where the shell benefits.
10. **P** Way A (kmsro) once `htcleo-mdp3` mode 2 is stable: Mesa name for
    `htcleo-mdp3`, GBM on the display card, direct scan-out, no copy.
11. Later: apps' GPU buffers (`CHEIP_RENDERER=gpu` in `ctl_wl.rs`), bus clock
    vote, GPU frequency, suspend.

### 8.1 Read-only commands for the lead (steps 2/3)

All read only. Run as the usual user on the phone after checking `uname -r`
(7.1.6) and the route to 172.16.42.1, as in the notes.

```
ls /lib/modules/$(uname -r)/kernel/drivers/gpu/drm/msm/ 2>&1
apk list -I 2>/dev/null | grep -i -E "mesa|firmware|libdrm|gbm"
ls /usr/lib/dri/ /usr/lib/libgallium* 2>&1 | head -50
ls /lib/firmware/qcom/ 2>&1 | head
cat /proc/iomem | head -30
cat /proc/interrupts | head -30
cat /sys/kernel/debug/clk/clk_summary 2>/dev/null | head -40
# clock controller (not the GPU), read only, mmap read-only:
sudo /tmp/regread 0xa8600000 0xa8600084 0xa8600208 0xa8600214 0xa8600218 0xa8600284 0xa8600288 0xa8600290
```

`/tmp/regread` is `work/tools/regread` (read-only `/dev/mem` mapping, static
ARM binary, already used for the SCPLL reads). The offsets are the clock
controller registers named in `clock-wince.c` (GLBL_CLK_ENA, GRP_NS, AXI_RESET,
ROW_RESET, VDD_GRP_GFS_CTL, VDD_VDC_GFS_CTL, RAIL_CLAMP_IO); I do not know what
values to expect, so the first run is just a "before" picture. Do **not** read
anything at `0xA0000000` yet.

## 9. Sources and what was not read

- 7.1.6 tree (`work/src/linux-1bf29457...`): `drivers/gpu/drm/msm/msm_drv.c`
  (separate_gpu_kms, `msm_gpu_match`, `msm_gpu_probe`), `msm_gpu.c`
  (`get_clocks`, `enable_clk`, `msm_gpu_init`), `adreno/adreno_device.c`,
  `adreno_gpu.c` (`adreno_get_pwrlevels`, fw names), `adreno/a2xx_catalog.c`,
  `a2xx_gpu.c`, `a2xx_gpummu.c`, `arch/arm/boot/dts/nxp/imx/imx53.dtsi`
  (gpu node), `drivers/clk/qcom/clks-qsd8250.c`, `drivers/mfd/msm-proc_comm.c`,
  `include/linux/mach-msm/msm-proc_comm.h`, `qcom-qsd8250.dtsi`.
- Repository: `devices/htc-leo/README.md`, `kernel/` patches 0007, 0074, 0080,
  0081; `system/cheip-session`; `shell/Cargo.toml`;
  `shell/vendor/i-slint-backend-linuxkms-1.19.1` (`calloop_backend.rs`,
  `renderer/femtovg.rs`, `display/mdpdisplay.rs`, `display/gbmdisplay.rs`);
  `devices/motorola-backflip/GLES1-UI.md`; the earlier note
  `MDP-GPU.md` of branch `agent/mdp-gpu` (not merged into this branch).
- Old project files: `work/ref/board-htcleo.c`, `board-htcleo.h`,
  `akprof_dmesg-ics-working.txt`, `akprof_status.md` (the old X desktop ran
  without GPU: "no video accelerator", software llvmpipe was measured slow).
- Android tree (GPL, read through `gh api`): `github.com/tytung/android_kernel_htcleo-2.6.32`,
  tag `ics_r1`: `arch/arm/mach-msm/clock-wince.c`, `include/mach/irqs.h`,
  `proc_comm.h`, `drivers/video/msm/gpu/kgsl/kgsl_yamato.c` (MMU/firmware
  parts only).
- `WHENCE` of linux-firmware 20261124 (host package `linux-firmware-whence`).
- Web: docs.mesa3d.org/drivers/freedreno.html ("Adreno 2xx-6xx");
  mesa-dev 2018-2019 "freedreno: a2xx: NIR backend" and MR 1882 "pass deqp
  tests" (titles only); freedreno list 2017 "Whether A200 driver is supported
  by Linux Mainline Kernel" (a200 was not in mainline then); lkml.iu.edu
  2603.0/09177 (restore GEM ioctls for KMS devices, kmsro discussion); lore
  and dri-devel threads on Mesa renderonly.
- **Not read:** the Mesa source tree. Its Git web interface answered with a
  bot-protection page and I did not work around it. Everything about Mesa
  internals (kmsro name list, ir2 limits, GLES level of a2xx) is therefore
  from the docs, thread titles, and strings of the host `libgallium`. The
  Mesa-side steps (8, 10) must start by reading `src/gallium/drivers/freedreno/a2xx/`
  and `src/gallium/auxiliary/target-helpers/` from a downloaded release tarball.

## 10. Tested / deduced / unknown, in one table

| Statement | State |
|---|---|
| msm.ko (GPU only) is built with our config | checked (module in work build) |
| a2xx entry for chip 200 with 256 KB GMEM, firmware names | checked (source) |
| GPU can be a render-only DRM device with no display part | checked (source) |
| Register base, IRQ 20, clock regimes 55/56, rail 0 | read from old Android sources; **nothing verified on this kernel** |
| Probe writes a GPU register before clocks/rail are on | deduced from reading, not run |
| Modem accepts regimes 55/56 and rail commands from Linux | unknown |
| yamato firmware from linux-firmware runs on the QSD8250 | unknown |
| Mesa freedreno a2xx works at GLES2 on a200 today | unknown (code is present, checked on the host library) |
| FemtoVG shaders compile on ir2 | unknown |
| Mesa accepts the display driver name `htcleo-mdp3` | unknown (name list not read; probably no) |
| GPU gives 1.5x to 3x on blend-heavy screens | estimate only |
| RAM cost 15 to 30 MB | estimate only |

## 11. Results on the phone (2 Jan 2027, image 18)

- **Step 5 (clocks 55 and 56 critical, node still disabled): passed.** The
  clock provider registers 13 clocks, no `modem did not answer`, no freeze.
  `clk_summary`: `clk.55` and `clk.56` enable count 1, hardware enable `Y`.
  `GLBL_CLK_ENA` (0xa8600000) reads `0x637bff2b` (bit 3 set). Other clock
  controller words, as a reference: `+0x84` `0x280`, `+0x208` `0x3`, `+0x214`
  `0x8c1`, `+0x218` `0`, `+0x284` `0x11f`, `+0x288` `0x1f`, `+0x290` `0x8a`.
  So the modem accepts the two clock regimes from Linux.
- **Step 6 (rail), replaced by a read: the GPU block is powered already.** With
  the clocks on and no rail command, a user space read of the GPU registers
  does not hang the bus and gives stable values: `PERIPHID0` (0xa0000fe0)
  `0x3d`, `PERIPHID1` (0xa0000fe4) `0x60`, `PERIPHID2` (0xa0000fe8) `0x22`,
  `PERIPHID3` and the rest `0`, register 1 (0xa0000004) `1`, `RBBM_STATUS`
  (0xa0001740) `0x110`. Read twice, same values, heartbeat clean. So no rail
  regulator is needed for now: the UEFI or the modem leaves the GPU rail on.
  (The clocks were on in this test; a read with them off was not tried.)
- **Step 7 prepared** (image 19): node `okay` (patch 0103), `msm` blacklisted
  (loaded by hand with `modprobe msm`, heartbeat running), the shell kept on the
  CPU by `/var/lib/cheip/gpu-ui-off` (device package), firmware files
  `yamato_pm4.fw` (9220 bytes) and `yamato_pfp.fw` (1156 bytes) from the public
  linux-firmware tree copied by hand to `/lib/firmware/qcom/`, not in git.

## 12. Results on the phone: the GPU works (2 Jan 2027, image 19)

Image 19: GPU node `okay` (patch 0103), `msm` blacklisted and loaded by hand,
`/var/lib/cheip/gpu-ui-off` present, firmware files copied by hand.

- **Step 7, the probe: passed, no freeze.** `modprobe msm` (with
  `allow_vram_carveout=0 vram=0`, the options of the shell's own
  `cheip-gpu.conf` are for another SoC and are ignored or must not be used
  here: 128 MB of carveout is a quarter of the RAM and the a2xx has its own
  page table): `[drm] Initialized msm 1.13.0 for a0000000.gpu on minor 1`,
  `loaded qcom/yamato_pm4.fw`, `loaded qcom/yamato_pfp.fw`, `Legacy firmware
  detected, disabling protection support`, `Unable to find the OPP table.
  Falling back to 200 MHz`, dummy regulators for `vdd` and `vddcx`. Then
  `/dev/dri/renderD128` exists. The public linux-firmware `yamato_*.fw`
  (i.MX53 build) **run on the QSD8250**: no hang of the command processor.
- **Step 8, Mesa: passed.** Mesa 26.3.3 (Alpine): `eglinfo` gives vendor
  `freedreno`, renderer `FD200`, `OpenGL ES 2.0 Mesa 26.3.3`, GLSL ES 1.0.16.
  `tools/gpu/gltest.py` (Python ctypes, surfaceless EGL, one FBO, one shader,
  `glReadPixels`) draws a gradient and the pixels are exactly right.
  480x800, trivial shader: first frame 54 ms (shader compile, ring setup),
  **7.3 ms per frame** without readback (60 frames), **21.4 ms per frame** with
  `glReadPixels` of the whole 1.5 MB frame. 64x64: 0.4 ms per frame.
- **Warning in the log:** at the first draw of each process the kernel prints
  11 times `MH_INT: 00000001` / `MMU_PAGE_FAULT: 00000000` (address 0, within
  10 ms, 36 in total over three runs). The picture is correct, so it looks like
  a prefetch of an unbound address; not investigated. Interrupt 20 is a level
  line and works (no storm, heartbeat `late=0ms`, `blk=0` through all runs).
- **Not done:** the shell on the GPU (ways A and B of section 3 need a display
  back end in the Slint backend and, for A, Mesa to know `htcleo-mdp3`; this is
  shell work, not port work), `vram` and the RAM cost when a real UI runs,
  bus clock vote, GPU frequency (the driver falls back to 200 MHz, the modem
  refuses `SET_RATE`), suspend with the GPU probed, the `gpu-ui-off` marker and
  the `msm` blacklist to remove when the shell knows how to use it.
