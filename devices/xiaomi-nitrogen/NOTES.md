# Mi MAX 3 port notes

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
  at 370 MHz or more. The user found this clearly better.

## Text corruption (fixed)

Both GPU renderers drew broken or flickering text; `FD_MESA_DEBUG=inorder` in
shell.env fixes it (a freedreno a5xx batch reordering problem, to report to Mesa).
