# HD2: display vsync interrupt and SD card `-110`, study and proposals

Written 31 December 2026 from the sources only. **Nothing here was run on
the phone.** Every statement is marked:

- **read**: seen in a source file (named) in this tree or in a public GPL tree;
- **deduced**: follows from what was read, not measured;
- **unknown**: needs a measurement on the phone (the commands are in 5 and 11).

Kernel tree read: the one the image is built from (HTC-Leo-Revival-Project
`linux`, commit `1bf29457`, plus the patches of `kernel/APKBUILD`; checked
with `git apply` that the whole chain applies and that the new patches
compile). Public references: marc1706/hd2_kernel (Android 3.0 kernel of the
HD2: `drivers/video/msm/mdp_hw.h`, `mdp_lcdc.c`, `mdp.c`,
`arch/arm/mach-msm/board-htcleo-panel.c`, `include/mach/irqs-8x50.h`,
`drivers/mmc/host/msm_sdcc.c`).

## 1. Short version

**Display.** The vsync interrupt of the MDP never arrives because **the VIC
driver never switches it on** (read, strong): `irq-msm-vic.c` only enables an
interrupt that has an entry in the `irq-mapping` property, and INT_MDP (19)
has none. This is a software bug, not a wiring or panel question. Two
equivalent fixes are written (patch 0082, device tree, one line; patch 0083,
driver, one line). The panel is **not MDDI** and there is **no TE pin**: it
is a plain RGB (LCDC) panel scanned continuously, so the frame-start
interrupt of the MDP is the only vsync there is.

**SD card.** The literal message `mmc1: error -110 doing runtime resume`
cannot come from the host's own runtime PM (read): it comes from the card
layer, and only after a **system** suspend (our `pm_test` runs). The data
failure seen at 271 s after boot (`tried to HW reset card, got error -110`,
root file system read-only) is a different path: a request failed, then the
card re-initialisation timed out. Most likely causes, in order: the host
clock is switched off and on through the modem after every 50 ms of idle with
the result not checked (H1), and the card initialisation is flaky because the
clock rate and the card power cannot really be controlled (H2, the same thing
as the `-110` at boot). Severity: **high for availability, low to moderate
for data loss** (section 9). Immediate, reversible mitigation:
`echo on > .../a0400000.mmc/power/control` (section 11, E2).

## 2. What the panel and the interface are

- **read** The HD2 panel is driven by the **LCDC** block of the MDP (parallel
  RGB), not by MDDI. `board-htcleo-panel.c` registers a `msm_mdp_lcdc`
  device, never mentions MDDI, 480x800, pixel clock 24.576 MHz, active-low
  HSYNC and VSYNC. The panel chip itself is configured over a bit-banged SPI
  (GPIO 17/18/19/20) plus the GPIOs `HTCLEO_GPIO_LCM_POWER` / `_RESET`.
- **read** `board-htcleo.h` (our `work/ref` copy): `HTCLEO_LCD_PCLK` = GPIO
  135, `HTCLEO_LCD_VSYNC` = 136, `HTCLEO_LCD_HSYNC` = 137. These are the RGB
  sync **outputs** of the LCDC (muxed to function 1 in `display_on_gpio_table`),
  not an input from the panel.
- **read** There is **no** `MSM_GPIO_VSYNC`, `vsync_gpio` or tearing-effect
  (TE) line in `board-htcleo-panel.c`. The Android driver did not use one.
- **read** (our notes, UEFI) The UEFI also uses LCDC mode; the MDP registers
  read on the phone say LCDC enabled, 480x800, DMA_P to the LCDC.
- So the older assumption "MDDI panel, vsync = MDDI client sync" is **wrong**
  for this phone. `INT_MDDI_*` (16, 17, 18) are not involved.
- **deduced** The screen is scanned out continuously (60 Hz) from the buffer
  `DMA_P_IBUF_ADDR` points to. Tearing seen today comes from the CPU writing
  into the buffer that is being scanned (one buffer, simpledrm); a driver
  with two buffers and a vsync can fix that.

## 3. Which interrupt, which bits

All **read** in `mdp_hw.h` (MDP 3.1 section) and `irqs-8x50.h` of
marc1706/hd2_kernel, and in our `htcleo-mdp3.c`:

| Item | Value |
|---|---|
| MDP interrupt line (VIC) | **19** (`INT_MDP`). Others near it: 16 MDDI_PRI, 17 MDDI_EXT, 18 MDDI_CLIENT, 20 GRAPHICS, 21 ADM_AARM |
| `MDP_INTR_ENABLE` / `STATUS` / `CLEAR` | `0xaa200000` + `0x20` / `0x24` / `0x28` |
| bit 14 | `MDP_DMA_P_DONE`: end of the fetch of one frame. The Android LCDC driver registered its flip callback on this one (`lcdc_dma_start` through `mdp_out_if_register`) |
| bit 15 | `MDP_LCDC_FRAME_START`: the vsync. `lcdc_request_vsync` used it |
| bit 16 | `MDP_LCDC_UNDERFLOW` |
| What the UEFI leaves in `INTR_STATUS` | `0x0001c000` = bits 14, 15, 16 (from our notes, measured) |
| Handler of the Android driver | reads status, writes the same value to `INTR_CLEAR`, masks with what is enabled, loops (`mdp_isr`, `mdp.c`) |
| IRQ flags of the Android driver | only `IRQF_DISABLED`: no trigger type, so the VIC default (level, active high) |

In this tree the VIC virtual number equals the hardware number (legacy
domain at 0, 64 interrupts: `irq-msm-vic.c`), so `/proc/interrupts` shows the
MDP as line **19**. The SD host `sdcc2` is 26 and 27, `sdcc1` (Wi-Fi) 24 and
25, I2C 34, USB 58. The device tree node of the MDP (patch 0081) already says
`interrupts = <19>` on the VIC.

## 4. Why interrupt 19 never arrives (read)

`drivers/irqchip/irq-msm-vic.c`:

```c
static int msm_irq_to_smsm(u32 irq)
{ ... for each entry of irq-mapping: if (irq matches) return smsm;
  return -ENOENT; }

static void msm_irq_unmask(struct irq_data *d)
{ ... int smsm_irq = msm_irq_to_smsm(d->irq);
  if (smsm_irq < 0)
          return;                 /* <-- before the write to VIC_INT_ENSET */
  ... writel(mask, reg); ...}
```

An interrupt that is not listed in the `irq-mapping` property of the VIC node
(`qcom-qsd8250.dtsi`) is therefore **never enabled in the controller**, however
well the device is set up. INT_MDP (19) is not in the list. Every interrupt
that works today is in it: 9 (SIRC, so all GPIO interrupts), 7 (timer), 24 to
27 (SD), 34 (I2C), 44 and 45 (UART), 58 (USB). The Android kernel used 0 for
"no SMSM bit" (a zero-filled array) and enabled the interrupt anyway.

This matches the measurement of 23 December (mode 1: 0 interrupts in 5 s,
whatever the bit-15 state). It is **deduced** from the code, not yet measured
on the phone; the read-only check is in 5 (VIC register `VIC_INT_EN0`, bit 19
must be 0).

One more consequence (**deduced**): on this VIC an interrupt that is enabled
by hand (writing `VIC_INT_ENSET0`) fires **once**, because the core masks it
(`msm_irq_mask`, `VIC_INT_ENCLEAR0`) before the handler and `msm_irq_unmask`
then returns early. So a live test by writing the register shows exactly one
interrupt, not 60 per second, until patch 0082 or 0083 is in.

### Fixes (patches in `kernel/pending/`, build-checked only)

- **0082** `dts: qsd8250: put INT_MDP (19) in the VIC irq-mapping`: one line,
  `19 SMSM_FAKE_IRQ`. Can be tested **without a new kernel**: the script
  `tools/htc-leo-dtb-add-mdp-irq.sh IN.dtb OUT.dtb` makes the same change on a
  copy of the booted device tree blob (tested here on a blob built from the
  tree, with and without the entry; idempotent). Copying the blob to the card
  is the user's step.
- **0083** `irqchip: msm-vic: enable the interrupts that are not in irq-mapping`:
  `msm_irq_to_smsm()` returns 0 instead of `-ENOENT`, as the Android kernel
  did. Fixes MDP, and later the GPU (20) and anything else unlisted, without
  touching the device tree. Every caller already handles 0. No interrupt
  used today changes behaviour (all have an entry). Use 0082 **or** 0083;
  both together are harmless. Recommended for the final image: 0083.

## 5. Phone checks for the vsync, exact commands

None of the first group changes anything. `devmem` is the tool of the ESP
`/tools` (`devmem ADDR [VALUE]`, one 32-bit word through `/dev/mem`).

**Group 1, read only (risk: none).** The VIC is at `0xac000000`
(`qcom-qsd8250.dtsi`); offsets from `qcom-vic.h`. Do **not** read offset
`0xd0` or `0xd4` (reading them acknowledges an interrupt).

```
devmem 0xac000010     # VIC_INT_EN0: which of 0..31 are enabled. Expect 24..27 (0x0f000000) set, 19 (0x00080000) NOT set
devmem 0xac000014     # VIC_INT_EN1: bit 2 = interrupt 34 (I2C), bit 26 = 58 (USB)
devmem 0xac000040     # VIC_INT_TYPE0: bit 19 should be 0 (level)
devmem 0xac000050     # VIC_INT_POLARITY0: bit 19 should be 0 (active high)
devmem 0xac0000a0     # VIC_RAW_STATUS0: bit 19 = state of the MDP line (1 means the MDP is asking)
devmem 0xaa200020; devmem 0xaa200024     # MDP INTR_ENABLE, INTR_STATUS
grep -E '^ *(19|24|25|26|27):' /proc/interrupts
```

Reading: bit 19 of `VIC_INT_EN0` is 0 even after `modprobe htcleo-mdp3
mode=1` (the module has requested the interrupt, but the VIC bit stays off):
the diagnosis is confirmed. If `VIC_RAW_STATUS0` bit 19 is 0 while `INTR_ENABLE`
bit 15 is set, the MDP does not raise the line at all: a different problem
(then see 6).

**Group 2, live enable test, no reboot (risk: low).** Only with the existing
module (patch 0080 as built in image 6 and later). The risk is an interrupt
storm if the MDP line stays high and cannot be cleared; the worst case seen
in our notes (bit 15 back within 5 ms of every clear) is a few hundred
interrupts per second, not a hang. Do it with the phone idle.

```
modprobe htcleo-mdp3 mode=1     # enables INTR_ENABLE bit 15, requests irq 19
devmem 0xac000030 0x00080000    # VIC_INT_ENSET0: switch interrupt 19 on by hand
sleep 2; dmesg | tail -5; grep -E '^ *19:' /proc/interrupts
modprobe -r htcleo-mdp3         # puts INTR_ENABLE back
```

Expected with the bug (deduced): **one** interrupt (count 1 in
`/proc/interrupts`), then nothing. That is a positive confirmation. Expected
once 0082 or 0083 is in: about 60 per second (`/proc/interrupts` 19 grows by
~60 each second, and the module's dmesg line after 1 s says about 60).

**Group 3, with the new module (patch 0084; needs a module rebuild with the
chk6 flow or an image).** All of it is reading, except that `probe` writes
`INTR_CLEAR` on bits 14 and 15 (the same thing the old module's polling
did):

```
cat /sys/kernel/debug/htcleo-mdp3/probe      # no interrupt used: does bit 15 / 14 pulse once per frame?
cat /sys/kernel/debug/htcleo-mdp3/irqstat    # handler runs, not ours, last status, enable/status now, "gave up"
```

`probe` prints, per bit, the interval between successive sets after a clear:
about 16 700 us (59.9 Hz: 24.576 MHz / (507 x 809) from the UEFI registers)
means a once-per-frame pulse (healthy); about 0 means the bit follows a level
(then use `vsync_bit=14` or the timer); "never set again" means the block does
not produce the event. It also measures the real frame rate, which the
fallback timer uses (`frame_us=` overrides it).

**Group 4, the screen path** (only after groups 1 to 3 look right, same plan
as `MDP-GPU.md` in the `agent/mdp-gpu` branch, milestones 3 and 4): stop the
shell, `modprobe htcleo-mdp3 mode=2`, `drmtest`. Reversible by
`modprobe -r htcleo-mdp3`; the screen goes back to the UEFI buffer.

## 6. Open points of the display (unknown)

- The earlier observation "bit 15 comes back within 5 ms after every clear,
  like a level" is odd for a once-per-frame event (16.7 ms). It may be that
  the status bit is set whenever the LCDC is in its vsync part (a level), or
  the polls were lucky. Only `probe` (group 3) settles it. If it is a level,
  the interrupt would storm once the VIC line works: the new storm guard
  switches the bit off after 400 interrupts in a second and the timer takes
  over. Alternative bit: `vsync_bit=14` (DMA_P done).
- The old module compared nothing about the VIC; the claim in section 4 is
  from the code. A second, independent cause could be hiding behind it
  (for instance the MDP never asserts the line). Group 1 separates the two.
- Whether `DMA_P_IBUF_ADDR` is latched at the frame start or taken line by
  line is not known; with the interrupt working the flip is written right
  after the frame start (as Android did), which is the safest.
- The fallback timer (patch 0084) is **not** locked to the real scan-out:
  it gives DRM a steady 60 Hz clock and paces the shell, but a flip can still
  land in the middle of a frame (tearing of one frame per flip at worst).
  With the old 60 ms watchdog, the shell would have been held to about 16
  flips a second.
- GPIO 136 is the LCDC's VSYNC **output**. Using it as a GPIO interrupt (the
  pulse is only about 2 lines long) is a last resort that was not examined;
  not recommended.

## 7. The driver changes (patch 0084, on top of 0080)

- clears the stale `INTR_STATUS` before requesting the interrupt and prints
  the trigger type the kernel chose;
- debugfs `irqstat` and `probe` (section 5);
- module parameters `vsync_bit` (15 or 14) and `frame_us`;
- storm guard (more than 400 vsync interrupts in a second: bit off, timer on);
- `hrtimer` at the frame rate instead of the one-flip-per-60-ms watchdog when
  the interrupt does not work: DRM keeps vblank events and the flips are paced.

Compile-checked (`W=1`, gcc 15, ARMv7, no warning) together with 0082/0083
and the device tree. The module was not loaded.

## 8. SD card: what the code does

### 8.1 Two different "runtime PM"

1. **The host** (`mmci`, amba device `a0400000.mmc`): `mmci_probe` sets a 50
   ms autosuspend delay. After 50 ms without a request,
   `mmci_runtime_suspend` switches off the card clock (modem clock 67, DT
   index 1) and then the AMBA bus clock (16, index 2); `mmci_runtime_resume`
   switches them on again (`mmci.c`, `amba/bus.c`). **read** In the Dec 18
   log (`htc-leo-dump/logs/20261218-155328/dmesg.txt`) the pair
   "Disabled clock ID 67 / 16, Enabled ID 16 / 67" repeats every few
   seconds, so this gating is really happening. Every switch is a proc_comm
   call to the modem (`drivers/mfd/msm-proc_comm.c`: `PCOM_CLK_REGIME_SEC_ENABLE`
   / `_DISABLE`), done with interrupts off and, without patch 0090, with no
   time limit.
2. **The card** (`mmc_card` device): autosuspend 3 s (`block.c`), but its
   callbacks do nothing unless the host sets `MMC_CAP_AGGRESSIVE_PM`
   (`sd.c: mmc_sd_runtime_suspend` returns 0 at once; `mmci.c` does not set
   that capability). So the card is never powered down by idle.

The message `mmcN: error -110 doing runtime resume` is printed only by
`sd.c: mmc_sd_runtime_resume`, and `_mmc_sd_resume` does something only if
the card is marked suspended, which happens in `mmc_sd_suspend` (system
suspend: our `pm_test` ladder, "mmc1 -110 runtime resume, system recovered"
of 23 December). It re-initialises the card (power up, CMD0, CMD8, ACMD41...)
and that failed with -110. So: **that exact message is a post-suspend event**,
not an idle one. The idle-time failure seen at 271 s is
`core.c: mmc_hw_reset` ("tried to HW reset card, got error -110"): the block
layer had a request error, called a card reset, and the re-initialisation
timed out, then ext4 aborted its journal.

### 8.2 Things in the device tree that do not do what the comment says

- **read** `keep-power-in-suspend` on `sdcc2` (patch 0072) only sets
  `pm_caps |= MMC_PM_KEEP_POWER`, a **capability**. The core flag that
  `mmc_card_keep_power()` tests is `pm_flags`, set only by SDIO function
  drivers (such as brcmfmac). `sd.c` never looks at it: `_mmc_sd_suspend`
  always calls `mmc_power_off()`. So for the SD card the property changes
  nothing; the comment of patch 0072 ("do not cut its power") is wrong. (It
  is correct and useful for the Wi-Fi host.)
- **read** The card supply `gp6` (`qsd8250-regulator`) has no `is_enabled` op
  and its own refcount stays at 0, so `regulator_enable` is skipped by the core
  and `regulator_disable` returns early: **Linux never switches the card
  rail** (the earlier analysis in `README.md` is right). Power-off/on in the
  MMC core therefore only stops and starts the clock; the card sees no real
  power cycle, not after boot, not after suspend, not in `mmc_hw_reset`.
- **read** `non-removable` is right. `cap-sd-highspeed` is not set, so the
  card stays at the 25 MHz default speed (4-bit); adding it would not help
  the `-110` and is not proposed (the real clock rate is unknown, see 8.3).
- **read** No `sleep` pinctrl state exists for `sdcc2`, so
  `pinctrl_pm_select_sleep_state` in runtime suspend does nothing and the
  resume `pinctrl_select_default_state` returns at once (same state).

### 8.3 Clocks (read)

- The clock provider (`clks-qsd8250.c`) is a thin wrapper: enable/disable
  call proc_comm; the cached rate is returned by `recalc_rate`; `set_rate`
  asks the modem and the notes say the modem may refuse. `determine_rate`
  accepts everything.
- `mmci` has `explicit_mclk_control` for this variant: the card clock IS the
  controller clock, so `clk_set_rate()` on modem clock 67 is the only way the
  card clock changes. `mmci_set_ios` prints `Error setting clock rate` if the
  modem refuses; nothing else uses that result. A silent refusal means the
  card is identified at whatever rate the clock regime has (**unknown**).
- At power-off `mmci_set_ios` asks for rate 0 (`ios->clock = 0`); what the
  modem does with a request for rate 0 is **unknown**.
- `mmci_runtime_resume()` ignored the return of `clk_prepare_enable()` and
  restored nothing but the interrupt mask (`pwrreg_nopower` is not set for
  `variant_qcom_adm`): if the controller loses its `CLOCK`/`POWER`
  registers when the clock regime is switched off, nothing puts them back.
  The Android driver (`msm_sdcc.c`) rewrote `MMCICLOCK` in `set_ios` after
  turning the clocks on, waited (`msmsdcc_delay`, 3 clock cycles) and
  watched requests with a 10 s timer.

## 9. SD card: hypotheses, ranked

| # | Hypothesis | Evidence | Rank |
|---|---|---|---|
| H1 | The 50 ms runtime gating of the host clock through the modem sometimes fails or glitches (error unchecked, no settle time, registers not restored), so a request runs on a block without a good clock: command timeout, then `mmc_hw_reset`, then re-init -110, read-only root | gating confirmed in the Dec 18 log (dozens of cycles); `mmci_runtime_resume` code; Android driver rewrites clock registers and waits; fits "idle then request fails ~4.5 min after boot" | **most likely for the 271 s event** (deduced) |
| H2 | Card (re)initialisation is flaky because the card clock rate is not really controlled and the card is never power-cycled; the same cause as the `-110` at every boot (2 failures, success on the 3rd try) and as the failed re-init after system suspend and inside `mmc_hw_reset` | boot log: failures 68 ms apart then success; `README.md` analysis (rail never switched, modem may refuse SET_RATE) | **likely**, explains the re-init failures (deduced) |
| H3 | proc_comm clock switches by other drivers (Wi-Fi `sdcc1`, UART, USB, I2C) hold interrupts off for as long as the modem takes to answer; a PIO transfer of `sdcc2` (interrupt 27, no DMA) then overruns | proc_comm spins with irqs off (`msm-proc_comm.c`); the PIO interrupt dominates our wake-up counts; Wi-Fi was active in the 271 s boot | possible (deduced); an overrun gives `-EIO` more than `-110` |
| H4 | Lost or mis-typed VIC interrupt for 26/27 | both are in `irq-mapping`; level high default is right; the card works for hours | unlikely |
| H5 | Card/hardware fault (worn card, power dips when Wi-Fi starts) | single card, unknown | cannot be excluded |

Not a cause: the card runtime PM (no aggressive PM), `keep-power-in-suspend`
(no effect on SD), the card regulator (never switched).

### Severity, honestly

- **Availability: high.** When it happens the root file system turns read-only
  (`errors=remount-ro`, journal aborted); the shell, Wi-Fi state, bonding keys
  etc. cannot be written, and the phone needs a hard reset (hold power).
  Observed once in our notes at 271 s after boot (not on every boot), and the
  card init `-110` at boot (always recovers by the 3rd attempt, in 5 boots
  read; a non-removable host is scanned only once, so four failures would leave
  no root device).
- **Data loss: low to moderate, not silent corruption.** A failed request
  returns an error, it does not write wrong data; ext4 is journaled and replays
  at the next mount (an `fsck` may be needed). What is lost: whatever was not yet
  committed (a few seconds) and anything the aborted journal refused. The EFI
  partition (vfat, no journal) is the more fragile one if it was mounted
  read-write at that moment. Practical advice: keep an image of the card
  (`read-card.sh`) before long experiments, and run `fsck` on the PC after a
  forced reset.
- Nothing here is certain until the logs of a failing boot are read
  (the failing boot's `dmesg` is **not** in our files).

## 10. Proposals for the SD card

Order of use: first the sysfs experiment (no change), then, if it helps, the
patches.

- **Patch 0085** `mmc: mmci: retry a failed clock enable at runtime resume,
  htc,keep-clock-on`: the runtime resume tries up to 3 times and prints a
  warning on failure (the log line will name the problem if H1 is the
  cause), and a new boolean property `htc,keep-clock-on` calls
  `pm_runtime_forbid()` at the end of probe (same as writing `on` to
  `power/control`; system suspend still stops the clock). It never returns an
  error from the resume (the runtime PM core would then refuse all later
  resumes of the device).
- **Patch 0086** `dts: htc-leo: keep the SD card host clock on`: adds the
  property to `sdcc2`. Apply only if experiment E2 helps. Cost: the SD
  controller clock stays on (small power); fine while the phone is
  cable-powered or awake; revisit with the suspend work.
- Not written, listed for later:
  - a real card power cycle (`is_enabled` in the regulator driver): risk that
    the rail is switched off at shutdown and the UEFI needs it;
  - the message of patch 0072 should be corrected, and the SD card needs real
    suspend support in the core (re-init after resume is where `-110` shows up);
  - register restore in `mmci_runtime_resume` (`pwrreg_nopower`-like) if the
    experiment below shows the registers are lost.

## 11. SD card: safe experiments, in this order

The SD host is identified by its path, not by `mmcN`: the number depends on
probe order and our notes disagree (the card was `mmc0`, later `mmc1`).

**E0, read only (risk: none), do it on a booted phone, before and after a
failure if possible:**

```
ls -l /sys/class/mmc_host/                         # which mmcN is which controller
readlink -f /sys/bus/amba/devices/a0400000.mmc     # the SD host (sdcc2); a0300000 = Wi-Fi
D=/sys/bus/amba/devices/a0400000.mmc/power
cat $D/control $D/runtime_status $D/runtime_suspended_time $D/runtime_active_time $D/autosuspend_delay_ms
dmesg | grep -iE 'mmc|mmci|pcom-clk|Failed to (en|dis)able|setting clock rate|runtime resume|HW reset|EXT4|I/O error'
grep -E '^ *(24|25|26|27):' /proc/interrupts
cat /sys/kernel/debug/clk/clk_summary | grep -E 'clk\.(16|17|66|67)'   # enable counts; the pcom clocks
for f in /sys/kernel/debug/mmc*/ios; do echo $f; cat $f; done          # clock, vdd, bus width, timing, power mode
mount | grep ' / '                                 # errors= option
ls /sys/fs/ext4/*/errors_count 2>/dev/null && cat /sys/fs/ext4/*/errors_count   # if present
```

`runtime_suspended_time` growing while idle = the host gating is active.
Keep the output of a boot that fails.

**E1, find out which command fails (no rebuild, needs one edit of the boot
entry on the card by the user, risk: none, the log gets long):** add to the
`options` line `dyndbg="file drivers/mmc/core/*.c +p; file drivers/mmc/host/mmci.c +p"`
(from `README.md`), boot 4 or 5 times, keep `dmesg | grep -i mmc` of a boot
with `-110`, remove the option afterwards.

**E2, the immediate mitigation (risk: very low, reversible by `echo auto`):**
right after boot, as root,

```
echo on > /sys/bus/amba/devices/a0400000.mmc/power/control
cat /sys/bus/amba/devices/a0400000.mmc/power/runtime_status      # must say active
cat /sys/kernel/debug/clk/clk_summary | grep -E 'clk\.(16|67)'   # enable count stays >= 1
```

Then run the phone **idle for at least 8 minutes** (the failure was at 271 s)
on **three boots**, and compare with three boots without it. Measurable
outcomes: no `-110`/`HW reset` lines, `runtime_suspended_time` frozen,
ext4 `errors_count` 0. The service that sets it at boot is a one-line OpenRC
`local.d` script; do not make it permanent before it has helped three times.
One change per reboot, as always; do not combine with the display tests.
A success supports H1 (the gating is the trigger); no change supports H2/H5 or
points to the card.

**E3, with patch 0085 in a kernel (image) and no sysfs change:** look for
`runtime resume: clock enable failed` in `dmesg`. If it shows up, H1 is
confirmed and the clock layer needs the real fix (modem busy, retry or wait).

**Do not:** unbind or rebind `a0400000.mmc` while it is the root device;
touch `a0300000.mmc` (Wi-Fi); read SDIO registers `0xF0..0xF3` (froze the
phone twice); force `pm_test`/suspend on this card until E2 is understood.

## 12. Tested / deduced / unknown, in one table

| Statement | State |
|---|---|
| Panel is LCDC RGB, no MDDI, no TE pin, no vsync GPIO | read (Android `board-htcleo-panel.c`, `board-htcleo.h`) |
| INT_MDP = 19, bits 14/15/16 meanings | read (`irqs-8x50.h`, `mdp_hw.h`) |
| VIC never enables an interrupt without `irq-mapping` entry | read (`irq-msm-vic.c`) |
| This is why the MDP interrupt never arrives | deduced, strong; confirm with `devmem 0xac000010` |
| After a manual enable only one interrupt arrives | deduced |
| Patches 0082-0086 compile (W=1) and apply on the full chain | **tested on the PC** (not on the phone) |
| Script `htc-leo-dtb-add-mdp-irq.sh` | tested on the PC on a blob built from the tree |
| Bit 15 behaviour (pulse or level) | unknown (`probe`) |
| Real pixel clock / frame rate | unknown (`probe`) |
| SD: exact message path, `keep-power-in-suspend` no effect, rail never switched | read |
| SD: cause of the 271 s failure | unknown; H1 most likely |
| SD: effect of `power/control = on` | unknown (E2) |
| SD: real clock rate the card sees | unknown |

## 13. Sources

- This tree: `drivers/irqchip/irq-msm-vic.c`, `arch/arm/boot/dts/qcom/qcom-qsd8250.dtsi`
  and `-htc-leo.dts`, `drivers/gpu/drm/tiny/htcleo-mdp3.c` (0080),
  `drivers/mmc/host/mmci.c`, `drivers/mmc/core/{sd,block,core,host}.c`,
  `drivers/amba/bus.c`, `drivers/clk/qcom/clks-qsd8250.c`,
  `drivers/mfd/msm-proc_comm.c`, `drivers/regulator/qcom-qsd8250-regulator.c`,
  `include/dt-bindings/interrupt-controller/qcom-vic.h`.
- marc1706/hd2_kernel (GitHub): `drivers/video/msm/mdp_hw.h`, `mdp_lcdc.c`,
  `mdp.c`, `arch/arm/mach-msm/board-htcleo-panel.c`,
  `arch/arm/mach-msm/include/mach/irqs-8x50.h`, `drivers/mmc/host/msm_sdcc.c`
  (read through a summarising fetch: the facts about callbacks, IRQ flags and
  clock handling are from that summary; re-check against the file before
  relying on a detail).
- `work/ref/board-htcleo.h`, `board-htcleo-mmc.c`, `akprof_dmesg-ics-working.txt`.
- `htc-leo-dump/logs/20261218-155328/dmesg.txt` (SD init at boot, clock gating).
- `devices/htc-leo/README.md` (card `-110` at boot analysis), `TELEPHONY.md`
  (271 s read-only event), `WIFI.md`, memory notes of 18-29 December.
- Patch files: `kernel/pending/0082` to `0086`, script
  `tools/htc-leo-dtb-add-mdp-irq.sh`.

## 13. Results on the phone (1 Jan 2027, image 16)

- **MDP vsync: confirmed and fixed by patch 0083.** Before: VIC enable word
  `0x0f000280` (bit 19 off), raw status bit 19 off, `INTR_STATUS 0x0001c000`.
  With image 16 and `modprobe htcleo-mdp3 mode=1`: VIC `0x0f080280` (bit 19
  on), interrupt 19 counts 59 in the first second and 175 in three seconds
  (about 58 per second), every one ours (`handler runs 237, not ours 0`). The
  `probe` file without interrupt: bit 15 sets every 17 223 us, bit 14 every
  16 600 to 17 223 us, no timeout: a once per frame pulse of about 58 Hz.
  No storm, heartbeat clean, `mode 2` (DRM driver) still to try.
- **SD card `-110` at boot.** Each plain reboot of image 16 printed `mmc1:
  error -110 whilst initialising SD card` at 2.2 s in 4 of 5 cold boots (1 of 4
  on image 15, 0 on the very first boot of each card); the retry always worked
  in the same 60 ms and the system came up every time. So it is the first
  attempt of the card initialisation after a reboot with the card already
  powered. Patches 0085 and 0086 (clock kept on) do not change this.
- **System suspend** (see POWER.md section 12): the same `mmc1: error -110
  doing runtime resume` line appears after a resume; the disk stayed usable.
- **Freezes** (FREEZE.md section 10): the root cause is the SD host clock call
  to the modem; `power/control=on` (udev rule) cuts the chain.
