# HTC HD2: camera (study, December 2026)

Status of this file: **desk study, nothing was run on the phone for it.** Every
fact below is marked by where it comes from:

- **old-tested**: done on this phone by the older project (akprof2000, kernel
  3.0, notes in Russian), read from its notes. Not repeated here.
- **source**: read in public GPL kernel sources (listed at the end).
- **deduced**: my reasoning from the above. Could be wrong.
- **unknown**: nobody found out.

Short version for the impatient:

| Question | Answer |
|---|---|
| Sensor | Samsung S5K3E2FX, 5 MP Bayer, autofocus motor driven by the sensor chip itself (source). One camera, the board file has no second one. |
| Mainline driver for it | **No.** Not in 7.1.6 (checked in the tree), and only ever existed in the old staging tree. |
| Data path | **Parallel** (12 data lines + pixel clock + two syncs), not MIPI (source). |
| ISP | The **VFE block inside the application processor**, programmed by plain register writes (source). **No DSP image, no firmware blob.** The modem only gives clocks (and maybe rails) through proc_comm. |
| Frames to user space (old kernel) | A private ioctl interface on `/dev/msm_camera/{control,config,frame}N` with Android `pmem` buffers. Not V4L2 (source). |
| Power rails | **Nobody switches any in the public HTC board files** (also not on the Nexus One, the same sensor on the same SoC). Which rail feeds the sensor on the HD2 is **unknown**. |
| Verdict | **No camera in v1.** The cheapest real path is a small V4L2 capture driver plus a sensor driver plus libcamera's software ISP; estimate 4 to 8 weeks of evenings, medium to high risk. Details in "Options". |

## 1. What is on the phone

### Sensor (source, old-tested)

- `board-htcleo.c` (HTC downstream) registers I2C device `s5k3e2fx` at
  `0x20 >> 1` = **0x10** on the first I2C bus (the one of the touch screen,
  microp 0x66, gauge 0x26, compass 0x1c) and a platform device
  `msm_camera_s5k3e2fx` with `sensor_reset = 144`.
- The sensor driver of the same tree (`drivers/media/video/msm/s5k3e2fx.c`,
  Qualcomm, about 3600 lines, most of it register tables) reads the model id
  at register 0x0000 (16-bit register addresses, 8-bit data) and insists on
  `0x3E2F`. Register 0x0002 is a module version: high nibble 4 = "EVT4", 5 =
  "EVT5" (two init tables exist).
- akprof2000's notes say the sensor answered on I2C with "module v1" (= EVT5)
  and gave real pictures on the 3.0 kernel: raw 8-bit Bayer GRBG,
  **1296 x 972** (quarter size, about 30 fps in continuous mode) and
  **2608 x 1960** (full size, only as single shots, see section 4).
  (old-tested; `work/ref/akprof_status.md`, section "КАМЕРА РАБОТАЕТ").
- The numbers in the driver agree with that (deduced): the quarter-size table
  has frame length 994 lines and line length 2732 pixel clocks
  (registers 0x0340/0x0342), the PLL is set for about 83 MHz, so
  83 MHz / (2732 x 994) = 30.6 fps; the full-size table has 1974 lines, so
  about 15 fps. akprof's note "CAMIF frame 2732 x 994 for the preview" is the
  same number.
- **Autofocus**: the voice-coil motor is driven by the sensor chip. Registers
  0x3130 (bit 0 = driver on) and 0x3131/0x3132 (16-bit position) are all the
  driver uses (source). So no second I2C chip is needed for focus; a V4L2
  `FOCUS_ABSOLUTE` control would write those two registers.
- **Lens shading** is done inside the sensor: the driver loads big
  `lc_setting_evt4/evt5` tables into it (source). So the software side needs
  no shading tables.
- **Data sheet**: none is public, as far as a web search could tell (only other
  Samsung parts turned up). The GPL driver (init tables, PLL, gain and
  exposure registers) is the only description. The register layout looks like
  the SMIA/MIPI one for the standard part (0x0100 mode, 0x0202 exposure,
  0x0204 gain, 0x0305.. PLL dividers, 0x0340/0x0342 frame and line length)
  plus many vendor registers at 0x3xxx. It is **not** a CCS-compliant sensor,
  so the generic `ccs` driver cannot be used (deduced).
- **Front camera**: none in the board file (deduced: the HD2 has only the rear
  camera).

### Flash LED (source; also see `BLUETOOTH-GPS-CAMERA.md`)

AAT1271 driver chip on GPIO 143 (flash) and 159 (torch, pulse-coded). This is
the part already used by the shell's torch button. The same HTC tree passes
`flashlight_control` as the sensor's flash callback, so a camera driver would
call the same code. One oddity: the ICS-era Android log of the older project
(`akprof_dmesg-ics-working.txt`) also prints `[FLT]adp1650 Led Flash driver:
init`. That is a driver init line, not proof of an ADP1650 chip on the HD2
(the board file only drives the AAT1271 pins). Left open.

## 2. Wiring: I2C, GPIO, clocks, supplies

All from `work/ref/board-htcleo.c` and the downstream `msm_io8x.c` unless
marked.

| Item | Value | Note |
|---|---|---|
| I2C | bus 0 (`a9900000.i2c`), address 0x10 | shared with touch, microp, gauge. The same bus already hung once on a missing address, fixed by kernel patch 0006 (see memory notes of the port; "validated on hardware", one NAK read afterwards left the bus working). |
| Reset | GPIO 144 | Driver sets it **high to run**, low to hold in reset (it drives it low in suspend). Same number as the Nexus One. |
| Power-down | none | The board file has `sensor_pwd = 143` and `vcm_pwd = 31` commented out ("CAM1_PWDN, enabled in a9"), copied from the Nexus One file. On the HD2, 143 is the flash LED and 31 is a keypad matrix row, so those two numbers are **not** camera pins here (deduced). The driver never uses them anyway. |
| Pixel bus | GPIO 0..11 data, 12 pixel clock, 13 line sync (HSYNC), 14 frame sync (VSYNC) | TLMM function 1, pull-up, 2 mA; pixel clock 16 mA. **Parallel**, 12 lines wired. Which of them carry the 8 or 10 bits in use: unknown (akprof's raw frames are 8 bit; the old driver turns a 10-bit request into 8-bit). |
| Master clock (MCLK) | GPIO 15 function 1, output, 8 mA, **24 MHz** | Made by the clock regime the HTC tree calls `vfe_mdc_clk` (`S5K3E2FX_DEF_MCLK 24000000`, `msm_camio_clk_rate_set` -> `vfe_mdc_clk`). On the 7x30 SoC it is called `cam_m_clk`; the QSD8x50 path does not use that name. |
| Other clocks | `vfe_clk` (96 MHz), `mdc_clk`, `vfe_axi_clk` | In the HTC tree `vfe_axi_clk` is not even in the clock table, so its `clk_get` fails and the code goes on (source). |
| Pad / source select | register at the start of the MDC block (0xAA500000, "CAMIF_CFG": camera select, pixel clock source, pixel clock invert, sync polarities, pad soft reset) and `clk_set_flags(vfe_clk, 0x100 or 0x200)` (internal / external source) | Done by hand in `msm_camio_camif_pad_reg_reset()`. |
| Supplies | **unknown** | See below. |

### Clock numbers: the trap

The port does **not** use the Android clock numbers. The modem of this phone
refuses `PCOM_CLKCTL_RPC_*` and the port uses the *regime* numbers of the UEFI
(`SEC_ENABLE`, `SEC_SEL_SPEED`; `pcom_clocks.h` in the tree is the Android
table and is wrong for this phone, e.g. there 9 = I2C, here 9 = MDP).

The only table for the camera clocks is the UEFI `ClockDxe.c`
(`HtcHd2Pkg/QSD8250Pkg/GplDrivers/ClockDxe`), source:

| Name | Regime number | Speed numbers for `SEC_SEL_SPEED` (from `CotullaClkSetRate`) |
|---|---|---|
| VFE_MDC (camera MCLK) | 40 | 22 = 24 MHz, 32 = 48 MHz, 37 = 96 MHz, 14 = 12 MHz, 6 = 6 MHz, 1 = 3 MHz |
| VFE | 41 | 1 = 36, 2 = 48, 3 = 64, 4 = 78, 5 = 96 MHz |
| VFE_AXI | 24 | none |
| MDC | 53 | none |

Doubts (deduced): 53 is already the **USB core clock** in this port's device
tree and works as such, so the UEFI name "MDC" for 53 is probably wrong or a
shared regime; 24 for the AXI clock is unchecked. Only 40 and 41 look
trustworthy because they agree with the Android numbers. **None of these was
tried for the camera.** The modem also has the commands
`SEC_SEL_VFE_SRC`, `SEC_MSM_SEL_CAMCLK`, `SEC_VFE_RAIL_ON/OFF` (enum in the
kernel's `msm-proc_comm.h`); nobody on this phone knows what they need.

### Supplies (rails): what is known

- The HTC board files for the HD2 **and** for the Nexus One (QSD8250, same
  sensor, same flash chip, same GPIO 144) never call `vreg_enable` for the
  camera. Searched in both `board-*.c`, `s5k3e2fx.c`, `msm_io8x.c`, `msm_camera.c`
  (source). The sensor needs about 2.8 V analog, 1.8 V I/O and the same
  2.8 V class for the focus motor in the usual module design (deduced; no
  data sheet).
- So either the rails are always on, or the modem switches them when the camera
  clocks or "VFE rail" are requested. Which one is **unknown**.
- Important: akprof's working camera ran from a kernel started **by HaRET from
  inside Windows Mobile**, so WinMo and its drivers had set up the power state
  first. The chain here is UEFI straight from HSPL, no WinMo. The rails may be
  in a different state. (deduced)
- Not the microp: `board-htcleo-microp.c` has nothing about the camera
  (searched). Not the TPS65023 at 0x48 either (it does not answer on this
  phone).
- If a PMIC regulator is needed it goes through `PCOM_VREG_SWITCH` /
  `SET_LEVEL` **proc_comm** commands, not through ONCRPC. The port already has
  this: `drivers/regulator/qcom-qsd8250-regulator.c` (used for the SD card
  rail). The downstream vreg id table (`arch/arm/mach-msm/vreg.c`) lists
  `gp1 = 8`; the kernel's own header calls the pull-down id of GP1
  `PM_VREG_PDOWN_CAM_ID`, and the Motorola Backflip notes in this repo use "gp1
  at 2.8 V, vreg id 8" for the same kind of sensor. So **GP1 (id 8) is the
  first candidate**, then GP2 (21), then the other GP rails (deduced, not
  tried). A vreg switch is write-only (no read back), so it cannot be probed
  without changing something.
- No ONCRPC `pm_lib` call is needed for rails or for the flash. (Source: the
  public code does not use it for the camera. The RPC router of this port
  froze the phone on its first NULL call, see `rpcprobe`, so it is not an
  option anyway.)

## 3. Camera interface and ISP: what runs where

- The HTC tree builds `msm_vfe8x.c`, `msm_vfe8x_proc.c`, `msm_io8x.c` for
  `CONFIG_ARCH_QSD8X50` and the DSP-relay `msm_vfe7x.c` for the older
  `CONFIG_ARCH_MSM_ARM11` (`drivers/media/video/msm/Makefile`, source). The
  8x code does `ioremap()` on the VFE registers, `request_irq()` on the VFE
  interrupt and writes registers (`vfe_camif_config`, `vfe_axi_output_config`,
  `vfe_demosaic_config`, `vfe_white_balance_config`, ...). There is **no
  `qdsp5`/`adsp` call anywhere in the 8x files**. So on the QSD8250 the ISP is
  hardware in the application processor, not a DSP image and not in the modem.
  (source). Contrast: the Backflip (MSM7201A) camera needs the aDSP; see
  `devices/motorola-backflip/camera/README.md`. That is **not** our case.
- **No firmware is needed** for the VFE. What the Android world adds on top is
  user-space tuning (black level, gamma tables, roll-off, white balance
  gains, "chromatix" data in the closed `libmmcamera`). akprof2000 showed that
  the raw path needs none of it (own tools, no Qualcomm library) (old-tested).
- Registers (source, `msm_vfe8x_proc.h`): base **0xA0F00000** (1 MB window),
  interrupt `INT_VFE` = 32 + 25 = **57** (QSD8x50 table in `irqs.h`; the
  device tree's interrupt numbering equals the downstream one, e.g. MDP = 19,
  so 57 is expected to work, deduced). `VFE_HW_VERSION` is at offset 0 (a
  harmless first read once the clocks are on). The pad register is at 0xAA500000
  (MDC block). Blocks: CAMIF (offsets 0x110..), AXI write masters with
  ping/pong addresses (encoder Y/CbCr 0x30.., viewfinder Y/CbCr 0x50..),
  demosaic, black level, white balance, colour correction, gamma, scaler,
  chroma subsampling, statistics (AF/AWB/histogram).
- **Raw bypass**: output mode `CAMIFToAXIViaOutput2` writes the sensor's Bayer
  pixels untouched through the "encoder CbCr" write master (ping and pong
  buffers), 8, 10 or 12 bit (source). This is the path akprof used.
- Compared with mainline: `drivers/media/platform/qcom/camss` is for the
  later MIPI-CSI generations (VFE 4.x and up) and has a different register
  layout; nothing in the mainline tree describes this VFE (checked: the tree's
  `qcom` media directory has only `camss`, `iris`, `venus`).

## 4. Memory, and how the old kernel gave frames to user space

- Old kernel (source): `msm_camera.c` creates three misc devices per camera,
  `/dev/msm_camera/control0`, `config0`, `frame0`. User space (libmmcamera, or
  akprof's `camsnap`/`campreview`) registers buffers with
  `MSM_CAM_IOCTL_REGISTER_PMEM` (Android `pmem` files; the kernel turns them
  into physical addresses and writes them into the VFE commands), sends VFE
  and sensor commands through `config0`, and gets frames from `frame0`
  (`GETFRAME`, then `RELEASE_FRAME_BUFFER`). There is a V4L2 wrapper
  (`msm_v4l2.c`) in the tree but the Makefile has it commented out. So it was
  **never V4L2**.
- Memory pools in the HTC board file (source `board-htcleo.h`): `pmem_adsp`
  0x02900000 (41 MB, for camera/video frames), `pmem` (MDP) 32 MB. akprof's
  notes say the full-size frame (2608 x 1960, 5 MB 8-bit) did not fit three
  slots in his ~16 MB pmem_adsp (old-tested).
- On a mainline kernel the right tool is `videobuf2-dma-contig`
  (contiguous buffers; `CONFIG_CMA=y` is already on in the port's kernel
  config, checked). Sizes: 1296 x 972 8-bit = 1.26 MB a frame; full size
  5.1 MB; four buffers of each fit easily in a 32 MB CMA area (the phone has
  about 450 MB).
- **What the old kernel did wrong** (old-tested, important for risk): the
  driver panics when a frame buffer is not handed back, when a single-shot
  capture is repeated without closing, when `DISABLE_VFE` is called (NULL
  pointer in `msm_camio_disable`), when two programs capture at once, or (in
  the last notes, 4 Sept) on a **full-frame RAW snapshot even on a freshly
  opened camera**: "kernel goes silent, network still pings, user space dead,
  only a power cycle helps", cause not found, no serial console at that time.
  Live preview at 1296 x 972 and about 30 fps was stable once buffers were
  returned. So the hardware can do continuous raw capture; the full-frame
  failure is an open question (could be the buffer pool, the AXI bandwidth, or
  a missing step).

## 5. What a mainline stack needs

(source: libcamera documentation and code, the 7.1.6 tree)

- A **V4L2 sensor subdevice** with the controls libcamera requires for raw
  sensors: `ANALOGUE_GAIN`, `EXPOSURE` (in lines), `HBLANK`, `VBLANK`,
  `PIXEL_RATE`; should have the selection targets, `HFLIP/VFLIP`,
  orientation and rotation from the device tree. libcamera also needs a
  sensor helper (gain code to gain) and a properties entry for the sensor.
- A **media controller graph** and a capture video node. libcamera's
  `simple` pipeline handler (the one for sensors without ISP, with its
  CPU "software ISP": debayer, white balance, auto exposure from statistics)
  only matches media devices whose driver name is in a table in
  `simple.cpp` (`qcom-camss`, `sun6i-csi`, `mxc-isi`, ...). A new driver
  needs one line there (an upstream libcamera patch, or a local one in the
  package). `sun6i-csi` is a parallel-bus example in that table. The
  software debayer accepts unpacked 8, 10 and 12-bit Bayer, which is what the
  VFE raw path writes.
- In the Cheip shell: `shell/src/camera.rs` finds cameras as V4L2 subdevices
  that have an `orientation` property in the device tree and reads their frame
  sizes; when there is none, the camera simply does not show. So **"no camera"
  is a supported state** (checked in the shell source).
- The phone has **no GPU driver** (Adreno 200 has no node), so the debayer would
  run on the CPU. Cost is **unmeasured** (see test T6). 1.26 Mpixel at 30 fps is
  38 Mpixel/s on a 1 GHz single core that also runs the shell: expect to get
  well below 30 fps without NEON work (deduced). A cheap approximation can be
  measured today with GStreamer (T6).

## 6. Options

All durations are my rough estimates for evening work with one phone that
needs a power cycle after each hang. Nothing is measured.

### Option 1: small V4L2 path, raw Bayer, software ISP

Parts:

1. **Sensor driver** `s5k3e2fx` (V4L2 subdev, I2C, 16-bit registers, init and
   mode tables copied from the GPL driver, controls above, AF on 0x3131).
   About 1000 to 1500 lines, most of it tables. 1 to 2 weeks, but only after
   the sensor answers (step T3 below). Licence: the Qualcomm file in the HTC
   tree carries only a copyright line; the same file is in the old kernel's
   `drivers/staging/dream/camera` (GPL). Treat as GPL-2.0, keep the
   attribution, and prefer a clean rewrite of the logic with the tables kept as
   data.
2. **Capture driver** for the VFE raw path only: clocks, pad register, CAMIF
   window, AXI write master ping/pong, IRQ, `vb2-dma-contig`, media graph.
   About 600 to 900 lines, from `vfe_camif_config`, `vfe_axi_output_config`,
   `vfe_start`, the IRQ handler in `msm_vfe8x_proc.c`. 2 to 3 weeks; this is
   where the unknowns of section 4 bite.
3. **Clock and pin plumbing**: two more clock numbers in `qcom,clk-ids`,
   `SEL_SPEED` support for regime 40 and 41 (like patch 0074 for the UART), the
   camera pin state, rails if needed. A few days once the ids are measured.
4. **libcamera**: one line in the `simple` table, a sensor helper and
   properties for the S5K3E2FX, packaging. 2 to 4 days.
5. Speed work on the CPU debayer. Open ended.

Result: preview at 1296 x 972 (maybe 10 to 20 fps, unmeasured) and stills.
Total: **4 to 8 weeks**. Risk **medium to high**: unknown rails, unknown clock
ids, the old kernel's crash history, no data sheet, no way to see the modem
side. Reward: a normal mainline camera stack (V4L2, libcamera, PipeWire) and
nothing out of tree except the two drivers.

### Option 1b: same, but let the hardware ISP do the work

The VFE also has demosaic, white balance, colour correction, gamma and a
scaler, and writes YCbCr (Y and CbCr planes) to the viewfinder/encoder
masters. A capture driver that programs these with fixed values (the register
code is in `msm_vfe8x_proc.c`) would give NV12 at low CPU cost. Costs: much
more register work, no ready statistics path for auto exposure and white
balance, a libcamera handler that accepts YUV without ISP, and the old
kernel's own notes call this "writing the user-space half of libmmcamera".
Only worth a look **after** option 1 works. Add 3 to 6 weeks, risk high.

### Option 2: the full vendor path

Port `msm_camera.c`, `msm_vfe8x*.c`, `msm_io8x.c`, `s5k3e2fx.c` as they are.
The interface needs the Android `pmem` driver, wake locks, early suspend and
a private ioctl ABI; none of it exists in 7.1 and none of it is accepted
upstream. There is no V4L2 node, so libcamera/PipeWire would need yet another
translation layer, or a custom daemon like akprof's. The closed
`libmmcamera` is Android (bionic) code and no Qualcomm blob is needed or
usable here. Estimate **2 to 4 months**, risk **high**, outcome not
maintainable. **Not recommended.**

### Option 3: no camera in v1

Cost zero, risk zero. The shell hides the camera when no sensor is found. The
torch button works already (see the flash note in `BLUETOOTH-GPS-CAMERA.md`).

### Recommendation

**Option 3 for v1**, because audio, modem and display work have more value
and the rails/clocks questions cannot be answered from sources. In parallel,
the cheap and safe steps T0 to T3 below can be done at any time and settle the
biggest unknowns in an afternoon. If they succeed (sensor answers with
`3e 2f`), start option 1 with the sensor driver, test it with a dummy
(`v4l2-ctl` on the subdev), then the capture driver, then libcamera.

## 7. First steps on the phone, in order of safety

Written for the lead, who runs them. I could not run any of them.
Everything uses tools that exist or are small and compile-checked.

| Step | What | Writes? | Risk | Notes |
|---|---|---|---|---|
| T0 | `grep -e 'gpio-143 ' -e 'gpio-144 ' -e 'gpio-159 ' /sys/kernel/debug/gpio` (root) | no | none | Shows whether GPIO 144 (reset) is high or low as left by UEFI. Low = sensor held in reset. If debugfs does not list free lines, skip. |
| T1 | `i2crd16 0 0x10 0x0000 2` (new tool `tools/camera/i2crd16.c`, static ARM build, push to `/tmp`) | no | very low | **One** read. Expected result today: no acknowledge (error), because the sensor has no clock and may be in reset. If it prints `3e 2f`, the sensor is awake already: big news, then read `0x0002 1` too. Never loop, never scan. With patch 0006 one NAK left the bus fine in the test of 20 Dec. If the touch screen stops after it: `echo a9900000.i2c > /sys/bus/platform/drivers/i2c-qsd8250/unbind` then `bind`. |
| T2 | **Debug kernel only** (`pcom_cmd` debugfs, not in the shipped kernel): `echo "sec_is_on 40" > /sys/kernel/debug/pcom_cmd; cat /sys/kernel/debug/pcom_cmd`, same for 41, 24, 53, and `sec_get_freq 40`. | no | low | Queries only (the Bluetooth work used the same queries on the UART clock). Tells whether these numbers exist in the modem's table and whether anything left the camera clock on. A refusal (non-zero `ret=`) is also an answer. |
| T3 | Debug kernel: (a) pin mux GPIO 15: `echo "37 0x7c0f1 0" > pcom_cmd` (37 = `PCOM_RPC_GPIO_TLMM_CONFIG_EX`, 0x7c0f1 = `PCOM_GPIO_CFG(15, 1, OUTPUT, PULL_UP, 8MA)`, 0 = enable; both numbers computed from the header, not tried); (b) `sec_enable 40`; (c) `sec_sel_speed 40 22`; (d) `sec_get_freq 40` must read about 24000 kHz, otherwise stop; (e) set GPIO 144 high with libgpiod (`gpioset`) or whatever was used for GPIO 100; (f) T1 again, 20 ms later. | yes (pin, clock, reset line) | low to medium | The worst case is a refused modem call (error code) or a hung proc_comm call; patch 0090 makes proc_comm give up after 2 s. Do **not** disable clock 40 afterwards, leave it until reboot (disabling pcom clocks froze the phone before). Do not touch any other pin. If the sensor answers `3e 2f`: the rails are fine and we know the full minimal sequence. |
| T4 | Only if T3 does not answer and the clock really ran at 24 MHz: try the rails, enable only, never disable: `echo "vreg_switch 8 1" > pcom_cmd` (GP1, candidate), T1; then GP2 (21). | yes | **medium** | A rail switched on that nothing needs is harmless, but a regulator already used by something else must not be switched off, hence enable only. The ids are from the old downstream table and are guesses for this purpose. Do this only with the lead's explicit go. Needs `PCOM_VREG_SWITCH`, which is proc_comm, so **no ONCRPC and no PMIC RPC**. |
| T5 | Read the VFE version: `devmem 0xa0f00000` | no | **medium** | Only after T3 with the camera clocks on. Reading a block whose clock is off can return garbage (MDP did) and on other SoC blocks can hang the bus. Skip until T3 is done, and use clock 41 on first (`sec_enable 41`, `sec_sel_speed 41 5`). |
| T6 | Measure the CPU cost of a software debayer without any camera: `gst-launch-1.0 videotestsrc num-buffers=300 ! video/x-bayer,format=grbg,width=1296,height=972,framerate=30/1 ! bayer2rgb ! fakesink sync=false` and time it (`time`), needs `gst-plugins-bad`. | no | none | Only an approximation of libcamera's software ISP (different code), but it tells whether 30 fps is hopeless. Run it with the shell idle. |

Things that must **not** be done: scanning I2C addresses, enabling the sensor
supplies without a known id, switching off any of the camera clocks, toggling
GPIO 143 as if it were power-down (it is the flash LED), writing sensor
registers before the model id has been read, and any camera test on a phone
that is not on a charger (the flash and the radio share the battery).

## 8. What is in git for this

- `devices/htc-leo/tools/camera/i2crd16.c`: the read-only 16-bit-register
  reader for T1. Compile-checked on the PC with `gcc -Wall -Wextra`; the ARM
  build is the usual static cross build (command in the file header). Not
  run.
- `devices/htc-leo/kernel/pending/0101-dts-htc-leo-camera-description-variant.patch`:
  a new device tree `qcom-qsd8250-htc-leo-cam.dts` that includes the normal one
  and adds the sensor node (I2C 0x10, reset 144, clock, pins, parallel
  endpoint) and the VFE node (registers, interrupt 57), **all disabled**, plus
  two clock numbers (40, 41) in the clock list and a pin state for GPIOs 0..15.
  It is a separate file, so the normal device tree is untouched. Compile-checked
  with `cpp` and `dtc` on top of the device tree patches of the APKBUILD. Not
  booted, no driver binds to it, not in the APKBUILD.

## 9. Open questions

1. Which rail feeds the sensor and the focus motor, and who switches it on
   under the UEFI boot chain (T3/T4).
2. The real clock regime numbers for the camera (T2/T3), and the VFE source
   select (`SEC_SEL_VFE_SRC`, `SEC_MSM_SEL_CAMCLK`) the modem wants.
3. Whether the modem allows `SEC_SEL_SPEED` on regime 40 at all (it did for the
   UART, regime 78).
4. Which data lines carry the pixels, and the sync and pixel clock polarities
   (`CAMIF_CONFIG` values are set by user space in the old stack; akprof's
   `camsnap` has them, in `work/ref` only the notes survive).
5. Why the old kernel hung on full-size raw capture.
6. Module rotation (needed for the device tree `rotation`).
7. Whether any HD2 variant uses a different sensor (the old Kconfig also lists
   MT9P012 and others; the board file and akprof's log show S5K3E2FX only).

## Sources

HTC and Google public kernels (GPL), read for this note:

- HTC downstream HD2 kernel `tytung/android_kernel_htcleo-2.6.32`:
  `drivers/media/video/msm/` (`s5k3e2fx.c`, `msm_io8x.c`, `msm_vfe8x.c`,
  `msm_vfe8x_proc.c/.h`, `msm_camera.c`, `msm_v4l2.c`, `Makefile`, `Kconfig`),
  `arch/arm/mach-msm/` (`devices.c` clock table, `clock.c`, `vreg.c`,
  `msm_flashlight.c`, `include/mach/camera.h`, `irqs.h`, `msm_iomap-8x50.h`):
  <https://github.com/tytung/android_kernel_htcleo-2.6.32>
- HD2 board files kept in `work/ref/` (`board-htcleo.c`, `board-htcleo.h`,
  `board-htcleo-microp.c`).
- Nexus One (QSD8250, same sensor) `board-mahimahi.c` and its
  `s5k3e2fx.c`/`msm_io8x.c`:
  <https://android.googlesource.com/kernel/msm/+/42bad328ba45ee4fe93216e7e99fe79a782d9155/arch/arm/mach-msm/board-mahimahi.c>
- UEFI clock table `ClockDxe.c`:
  <https://github.com/HTC-Leo-Revival-Project/HtcHd2Pkg> (`QSD8250Pkg/GplDrivers/ClockDxe`)
- Kernel tree of the port (7.1.6, commit 1bf2945): `drivers/media/i2c` (no
  S5K3E2FX), `drivers/media/platform/qcom`, `include/linux/mach-msm/`,
  `drivers/regulator/qcom-qsd8250-regulator.c`, `drivers/clk/qcom/clks-qsd8250.c`.
- Old project notes: `work/ref/akprof_status.md`,
  `work/ref/akprof_dmesg-ics-working.txt`.
- libcamera: sensor driver requirements
  <https://github.com/libcamera-org/libcamera/blob/master/Documentation/sensor_driver_requirements.rst>,
  `src/libcamera/pipeline/simple/simple.cpp`,
  `src/libcamera/software_isp/debayer_cpu.cpp`.
- Where the sensor driver lived in Linux: <https://cateee.net/lkddb/web-lkddb/S5K3E2FX.html>
  (2.6.32 to 2.6.36, staging "dream").
- Sibling notes in this repo: `BLUETOOTH-GPS-CAMERA.md`,
  `devices/motorola-backflip/camera/README.md` (aDSP-based MSM7201A camera,
  for contrast).
