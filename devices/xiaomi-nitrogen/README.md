# Xiaomi Mi MAX 3 (`xiaomi-nitrogen`)

Snapdragon 636, 6 GB RAM, Adreno 509, 6.9" 1080x2160 LCD. postmarketOS with the
sdm660-mainline kernel plus the patches in `kernel/`.

## Status

| Works | Not yet |
|---|---|
| Screen, touch, GPU | Wi-Fi |
| Charging, battery level | Calls, SMS, mobile data |
| USB, storage | Automatic sleep, CPU frequency scaling |
| Speaker, main microphone | Earpiece, headphone jack (not tested) |
| Rear and front cameras (photos; flash and low-resolution video not yet checked) | Autofocus (written, not confirmed), depth camera (so no Portrait mode) |
| Sensors (detected; no auto-rotate) | SD card (not tested) |
| Flashlight, power and volume keys | |
| Bluetooth (scan), vibration | |
| Suspend-to-idle (one test: woke by alarm; screen, sound, camera, Bluetooth fine after) | |

There are no updates over the air for this phone yet. The official channel has
builds for the Lumia only, so `nitrogen-ota-guard` takes it out of apk's
repository list and nothing from it can be installed. New versions are flashed
with fastboot (below). A build with its own signed channel (docs/OTA.md,
"Unofficial builds") names it in the device package's `ota-base` and `ota-key`;
none has been published or tried.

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
- Putting the modem in "online" mode first does not help.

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

## Sleep and clock

- Automatic sleep (suspend-to-idle), **not tested on the phone yet**: after
  30 s with the screen off the shell asks `cheip-sleep` to suspend. The power
  button, the cable and the next alarm, timer or calendar reminder wake it.
  It stays awake on a cable, during calls, sound or the flashlight. The log is
  `/var/log/cheip-sleep.log`; `touch /var/lib/cheip/no-sleep` switches it off.
- The modem cannot wake the phone: before calls work here, that has to be
  solved (`cheip-sleep` stays awake if ModemManager has a modem).
- A 90 second sleep did not trip the watchdog.
- The clock chip cannot be set from Linux (it reads 1978). `nitrogen-rtc` saves
  the difference to the real time and puts the date back at start.

## Headphone jack

`nitrogen-jack` moves the sound to the headphones when they are plugged in (not
tried with headphones yet). Alarms then play only in the headphones; a song that
is playing may need restarting after plugging.

## Camera

- Rear S5K2L7 (CCI bus 0, 0x10, CSIPHY0), front S5K4H7 (CCI bus 1, 0x2d,
  CSIPHY2). The depth sensor does not answer.
- Sensor driver: patch 0019. The receiver gives raw pictures only, so
  `cheip-camera` does colour, white balance and exposure in software: the
  preview is a few frames a second.
- Autofocus of the rear camera (`nitrogen_focus.py`, not tried on the phone
  yet): the lens motor is an AK7374 or a BU64748 on the rear camera's I2C bus,
  powered by GPIO 50. Its settings are read from the vendor partition, and the
  lens is swept for the sharpest middle of the picture.
- Settings: the front ones come from MediaTek's GPL driver; the rear ones are
  read on the phone from its own vendor partition (`nitrogen-camera-setup`).
- Flash (rear only): a photo fires the LED's flash mode for about a second and
  takes the picture once the exposure has followed. `61-nitrogen-flash.rules`
  lets the shell's user do that.
- Video: the preview pictures (378x504 rear, 306x408 front) and the microphone,
  encoded by ffmpeg into `~/Movies`. No Portrait mode: it needs the depth
  camera (or a person-detection model).

## Sound

- The speaker amplifier is a TAS2559 on the secondary MI2S, driven by the
  TAS2557 driver. `nitrogen-audio-setup` takes its DSP file from the phone's
  vendor partition and marks it as mono (the "aac" speaker variant; the
  "goer" one is not selected automatically). The second amplifier (TAS2560)
  is not driven.
- Playback uses PCM 0 and recording PCM 1: the audio DSP refuses both on one.

## Modem and GPS

The modem boots and offers its phone, SIM, data and GPS services over QRTR
(checked with `qmicli`). Not yet tried with a SIM card.

- ModemManager insists on a network port, and Linux has none for this chip.
  `nitrogen-modem` gives it an empty dummy interface (`mmstub0`) so that the
  modem shows up for SIM PIN, network registration, signal and SMS .
  Without a SIM it shows as "failed, sim-missing" (checked).
- Insert the SIM with the phone off (the slot is chosen at start).
- Mobile data: not working. The data path is the chip's IPA block, version
  2.6L; the Linux `ipa` driver starts at 3.0.
- Calls: not working. There is no call audio path for this chip in Linux, and
  where 2G/3G are gone calls also need VoLTE.
- `rmtfs` runs read-only (postmarketOS default): the modem's partitions are
  never written, so what the modem saves itself is lost at restart.

The GPS engine starts, but satellite reception has not been checked at a window
or outdoors yet. To check it (as root):

    /usr/libexec/cheip/cheip-location test --xtra

It lists the satellites heard, their signal and the position. `--unlock` removes
a GPS lock in the modem, `--online` switches the modem's radio on for the test.

In Cheip OS, with Location switched on, Weather offers "Use my location" when
adding a place. The same helper then looks for up to 3 minutes. It may download
Qualcomm's satellite prediction file and asks pool.ntp.org for the time. Weather
keeps and sends the position rounded to about 1 km. Other apps get no location
(no geoclue).

## Infrared

The IR blaster is enabled (`/dev/lirc0`). The "Remote" app (helper
`cheip-ir`) sends power, volume, mute and channel for Samsung, LG, Sony,
Philips (RC5) and Toshiba TVs. Not checked with a TV yet. Kernel patch 0030 is
needed: this chip's SPI clock cannot run at the rate the unpatched `ir-spi`
driver asks for.
