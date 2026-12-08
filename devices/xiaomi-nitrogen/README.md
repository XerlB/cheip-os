# Xiaomi Mi MAX 3 (`xiaomi-nitrogen`)

Snapdragon 636, 6 GB RAM, Adreno 509, 6.9" 1080x2160 LCD. postmarketOS with the
sdm660-mainline kernel plus the patches in `kernel/`.

## Status

| Works | Not yet |
|---|---|
| Screen, touch, GPU | Wi-Fi |
| Charging, battery level | Audio |
| USB, storage | Calls, SMS, mobile data |
| Sensors (detected; no auto-rotate) | Camera |
| Flashlight, power and volume keys | Deep sleep, CPU frequency scaling |
| Bluetooth (scan), vibration | |

Updates over the air have not been tried: do not install them on this phone yet.

Only the Tianma (ILI7807D) screen is supported. A Mi MAX 3 with another panel
will stay black.

## Install

This erases Android and everything on the phone. Back it up first, and keep a
copy of the original `boot.img` from your MIUI fastboot ROM.

1. Unlock the bootloader (Xiaomi's Mi Unlock).
2. Get `boot.img` and `xiaomi-nitrogen.img` from the same build (they only work
   together).
3. With the phone off, hold Volume Down + Power until FASTBOOT appears.
4. `fastboot flash userdata xiaomi-nitrogen.img`
5. `fastboot flash boot boot.img`
6. `fastboot reboot`

If `fastboot` does not see the phone, try a USB hub or another port.

Back to Android: flash the MIUI fastboot ROM.

## Wi-Fi (paused, not working yet)

- Patch 0006 enables the modem and the WCN3990. The modem boots with the
  firmware of the phone's own partitions (packages: soc-qcom-sdm660-rproc,
  msm-firmware-loader, linux-firmware-ath10k) and offers its QMI services.
- With the generic board-2.bin of linux-firmware, the Wi-Fi firmware never
  reports "ready".
- With the phone's own `modem/image/bdwlan.bin` as `board.bin` (board-2.bin
  moved away), `wlan0` appears, but the Wi-Fi firmware crashes when the
  interface is brought up (`err_qdi.c:459:EX:wlan_process ... PC=b00a5f54`).
- Same crash with every other `bdwlan.*` file (one full restart each) and with
  a `firmware-5.bin` built like the Redmi Note 6 Pro's. So the calibration
  file and the feature flags are not the cause.
- Restarting only the modem leaves ath10k unusable: test with a full restart.

## Speed

- No cpufreq: SDM630/636/660 need Linux to program the OSM and CPR hardware
  (series "cpufreq-qcom-hw: Implement full OSM programming", 2021, not found
  merged). The cores run at the bootloader's clocks.
- Measured: CPUs 0 and 5-7 about 45% faster than 1-4 (`cpu_capacity` says
  otherwise). shell.env keeps the shell on them; a udev rule keeps the GPU
  at 370 MHz or more. Clearly smoother in use.

## Text corruption (fixed)

Both GPU renderers drew broken or flickering text; `FD_MESA_DEBUG=inorder` in
shell.env fixes it (a freedreno a5xx batch reordering problem, to report to Mesa).

## Camera (work in progress)

Rear S5K2L7 (CCI bus 0, 0x10), front S5K4H7 (CCI bus 1, 0x2d), depth sensor not
answering. Both answer with their chip IDs; no picture yet. The sensor driver is
in `modules/camera/` and is not part of the image; its settings files come from
MediaTek's GPL sensor drivers.
