# HTC HD2 (`htc-leo`)

Snapdragon S1 QSD8250 (one Scorpion core, ARMv7, 1 GHz), about 452 MB of RAM
seen by Linux (448 MB T8585; 576 MB on the T-Mobile US model), Adreno 200,
4.3" 480x800, microSD.

**Work in progress, not a finished port.** Cheip OS starts from a microSD card
on a real phone: the shell runs on the CPU (software renderer), touch, Wi-Fi
and Bluetooth work. There is no GPU, no calls or mobile data, no sound and no
camera yet. The phone has about half of the 1 GB of RAM that Cheip OS asks for.

Everything below was tried on one phone (a T8585), up to the test image 12 of
29 December 2026. **Nothing has been tried yet on an image made by the new
release workflow** (see "Release image and devel image" and the checklist at
the end). "Done" means seen working on that phone; it is not a promise for other
units.

## Where it stands

| Part | State | What is known | Notes |
|---|---|---|---|
| Boot: HSPL, EDK2 UEFI, systemd-boot, Linux 7.1.6 | done | needs the `winceclocks` branch of the kernel (see below) | this file |
| Clocks, pinctrl, interrupts | done | the modem owns the clocks (proc_comm); level interrupts fixed by patch 0010 | `kernel/` |
| microSD | partly | the system lives here. PIO only (no DMA); card init sometimes answers `-110` at boot; once (image 8) the root file system went read-only about 270 s after boot, not understood | known problems |
| USB to the PC (network and serial) | done | the PC sees `18d1:d001`, the phone is `172.16.42.1` | patches 0001, 0002 |
| Power, volume, call, home, back, windows keys | done | | |
| Key backlight, flash LED | done | the torch may drive the flash pin at full current: use it for seconds only | [BLUETOOTH-GPS-CAMERA.md](BLUETOOTH-GPS-CAMERA.md) section 3 |
| Touch screen | done | one and two fingers, `htcleo-ts` driver | patch 0003 |
| Screen | partly | shows the framebuffer the UEFI leaves (simpledrm). The MDP clock is kept on (patch 0007). The vsync interrupt works since image 16 (about 58 per second, patch 0083); no rotation, no display driver yet: `htcleo-mdp3` mode 2 is untested | |
| LCD backlight | done | microp chip, 10 levels, real screen-off | patches 0008, 0009 |
| GPU (Adreno 200) | not done | nothing wires `drm/msm` to this SoC; the shell draws on the CPU, about 12 frames per second full screen | |
| Vibrator | done | checked in December, before the image work; check it again on the release image | |
| Battery gauge | partly | DS2746: voltage is right, current scale and capacity curve are estimates | patch 0004 |
| Charging | partly | a charger on/off switch (patches 0020 to 0022) is in the image; the charger works as the hardware does it. No full recharge cycle was measured, no charge current control | |
| Wi-Fi (BCM4329) | partly | scan, WPA2 connection, ping and a 3 MB transfer worked. The driver's first start at boot used to fail (`-110`); since patch 0013 (image 14/15) `wlan0` is there at about 11 s on the first load, four cold boots out of four, without the reload service (kept in the package as a safety net). A scan lists neighbouring networks; the chip's out-of-band wake interrupt still hardly ever fires, the driver polls while a command is in flight. Needs a board file (nvram) that is **not** in git | [WIFI.md](WIFI.md) |
| Bluetooth (BCM4329) | partly | `hci0` at boot, scan, pairing with a phone worked. Needs a firmware file that is **not** in git. No audio profile, no data, the chip address is made up | [BLUETOOTH-GPS-CAMERA.md](BLUETOOTH-GPS-CAMERA.md) section 1 |
| Sensors (accelerometer, light, proximity) | partly | the module `htcleo_microp_sensors` reads all three; it is blacklisted and loaded by hand; the mount matrix is a guess | patches 0050 to 0052 |
| CPU idle | partly | a WFI idle driver with counters; no frequency scaling (the CPU already runs at 998 MHz) | patches 0070, 0071 |
| Suspend | not done | the freezer, device and platform steps of the test ladder passed (5 s suspend-to-idle with `pm_test`); a real suspend was never tried; a real suspend-to-idle works and the power key wakes it (1 Jan 2027); the wake-up alarm had a bug, fixed in image 17 | |
| Modem: AT commands | partly | the AT channel answers from user space and from the module `htcleo_smd_tty` (blacklisted, loaded by hand). Queries were read-only, with no SIM. Two freezes happened (see known problems) | [TELEPHONY.md](TELEPHONY.md) |
| Calls, SMS, mobile data | not done | needs a SIM test, ModemManager, and voice audio | [TELEPHONY.md](TELEPHONY.md) |
| Audio | not done | design notes only; the RPC probe froze the phone once | [AUDIO.md](AUDIO.md) |
| Camera, GPS | not done | design notes only | [BLUETOOTH-GPS-CAMERA.md](BLUETOOTH-GPS-CAMERA.md) sections 2 and 3 |
| Cheip shell | done | software renderer, no animations by default; 452 MB of RAM, plus compressed swap (zram) | |

Two limits to know before investing time:

- **Memory.** Cheip OS asks for 1 GB of RAM. This phone has about half. The
  kernel enables zram; the Android apps (Waydroid) are not realistic, and the
  port may never be accepted as `ready`.
- **Files that are not in this repository.** The Wi-Fi nvram and the Bluetooth
  firmware are vendor files. The installer scripts fetch them from public
  sources on your PC or take your own copy; they are never stored in git (see
  "Install").

## Release image and devel image

The workflow `.github/workflows/htc-leo-cheip-image.yml` builds two variants of
the same image.

| | release | devel |
|---|---|---|
| What it is | what a user gets | for working on the phone |
| Remote login | none: no `sshd` in the image | SSH over the USB cable only (`172.16.42.1`), user `cheip` |
| Password of `cheip` | random, made for each build, never printed or kept: nobody can log in with it | known throwaway password `cheip` (the same as in the installer scripts). Never hand this image out |
| Marker on the phone | none | `/var/lib/cheip/devel-image` |
| Extra package | none | `htc-leo-devel` (`pkg-devel/`) |
| Screen timeout | the shell's default | 5 minutes |
| Artifact | `htc-leo-cheip-image` | `htc-leo-cheip-image-devel` |

When the workflow runs: on a push to `port/htc-leo` (both variants), on a tag
`htc-leo-v*` (release only), and by hand from the Actions page with the inputs
`variant` (`release`, `devel`, `both`) and `ref` (the branch or tag to build).
GitHub shows that button only for a workflow file that exists on the default
branch of the repository.

Parts of the image that exist for development or for the port, and what was
decided about each:

| Part | Where | Decision |
|---|---|---|
| SSH over USB and the known password | `pkg-devel/`, workflow | devel image only |
| initramfs debug shell (telnet, no password), boot log copied to the card, verbose kernel messages (`dyndbg`) | `debug/`, used only by `htc-leo-image.yml` (plain postmarketOS debug image) | not in the Cheip OS image, either variant |
| Boot arguments `rodata=off console=tty0 log_buf_len=2M` | `device-htc-leo/kernel-cmdline.conf` | kept: `rodata=off` is needed (the kernel tree does not boot with read-only kernel memory); the log buffer is harmless |
| Modules `htcleo_microp_sensors` and `htcleo_smd_tty` are not loaded at boot | `pkg/modprobe-htc-leo.conf` | kept: the modem channel must never be closed once opened, and the sensors share a chip with the backlight. Load them by hand on purpose |
| Udev rule for ModemManager | `pkg/udev/90-htc-leo-modem.rules.not-installed` | stays "not installed": ModemManager would send dozens of untested AT commands |
| `/var/lib/cheip/no-i2cscan` | `pkg/` | kept: the I2C fix (patch 0006) held on the phone, but reading an address nobody answers is still not worth the risk |
| No over-the-air repository | `pkg/cheip-device-htc-leo.post-install` | kept until Cheip OS publishes builds for this phone: its newer shell would replace the one built here |
| Wi-Fi reload and Bluetooth patch services | `pkg/*.initd` | kept: workarounds for the problems below |
| Kernel options for debugging (`BRCMDBG`, `PM_DEBUG`, `DEVMEM`, `DEBUG_FS_ALLOW_ALL`, dynamic debug, pstore) | `kernel/config-htc-leo.armv7` | **kept for now** in both variants: changing them needs a kernel rebuild and a test on the phone, and the measuring tools use `/dev/mem`. Trim them when the hardware work is finished |
| Test branches `test/htc-leo-image6` to `12` in the workflow | workflow | removed |
| Shell symbols build for profiling | `htc-leo-shell-symbols.yml` | development only; never goes into an image |

## What's here

- `device.json`: status for the Cheip device list.
- `device-htc-leo/`: the postmarketOS device package. It carries the release
  boot arguments (the downstream one in pmaports `device/archived` cannot run
  Cheip OS, which needs DRM/KMS).
- `kernel/`: `linux-htc-leo`,
  [HTC-Leo-Revival-Project/linux](https://github.com/HTC-Leo-Revival-Project/linux)
  branch `winceclocks`, commit `1bf2945` (7.1.6), plus the patches `0001` to
  `0092` (all listed in the `APKBUILD`). The modem of this phone refuses
  `PCOM_CLKCTL_RPC_ENABLE` and `SET_RATE`, so clocks go through the modem's own
  `SEC_*` calls, and the clock numbers are the modem's: SDC1 is 66 (card) and
  17 (bus), SDC2 is 67 and 16, the MDP is 9, UART1DM is 78. `config-htc-leo.armv7`
  is the tree's `qsd8250_defconfig` merged with `config-additions`:

  ```sh
  make ARCH=arm CROSS_COMPILE=arm-linux-gnueabihf- qsd8250_defconfig
  ./scripts/kconfig/merge_config.sh -m .config config-additions
  make ARCH=arm CROSS_COMPILE=arm-linux-gnueabihf- olddefconfig
  ```

  `kernel/pending/` has a patch written but not tried (0075, Bluetooth, only
  needed if an early baud command shows up).
- `pkg/`: `cheip-device-htc-leo`: interface scale for a 480 pixel wide screen,
  first-start settings (no animations), the Wi-Fi reload and Bluetooth patch
  services, the module blacklist, `no-i2cscan`, the Broadcom firmware
  dependency.
- `pkg-devel/`: `htc-leo-devel`, the devel image's SSH access.
- `debug/`: boot arguments and initramfs hook for the plain debug image.
- `tools/`: installer scripts (`htc-leo-wifi-install.sh`,
  `htc-leo-bt-install.sh`), Bluetooth boot-entry and test scripts (`bt/`), and
  the modem tools and their tests (see [TELEPHONY.md](TELEPHONY.md)).
- `.github/workflows/htc-leo-cheip-image.yml` (fork only, not part of a pull
  request): the Cheip OS image described above.
- `.github/workflows/htc-leo-image.yml` (fork only): a plain postmarketOS
  **debug** image with the initramfs debug shell and the password `pmos`. Never
  a release.
- Notes: [WIFI.md](WIFI.md), [BLUETOOTH-GPS-CAMERA.md](BLUETOOTH-GPS-CAMERA.md), [CAMERA.md](CAMERA.md), [GPU.md](GPU.md), [POWER.md](POWER.md), [FREEZE.md](FREEZE.md), [DISPLAY-STORAGE.md](DISPLAY-STORAGE.md),
  [TELEPHONY.md](TELEPHONY.md), [AUDIO.md](AUDIO.md).

No HTC, Broadcom or Qualcomm files are in this repository: no firmware, no
nvram, no calibration, no bootloader.

## Boot chain

```
HSPL (HTC)  ->  EDK2 UEFI  ->  systemd-boot  ->  Linux
                       \______ microSD card ______/
```

On the phone used here the UEFI (`LEOIMG.nbh`, flashed through HSPL) replaced
MAGLDR and the Android in NAND, and starts from HSPL directly. It starts
`\EFI\BOOT\BOOTARM.EFI` from the card by default. cLK can sit in between
instead. Nothing of the system lives in NAND.

- [HtcLeoPkg](https://github.com/HTC-Leo-Revival-Project/HtcLeoPkg)
  (release `2611.01`) is the UEFI whose boot menu was read for this port.
  [HtcHd2Pkg](https://github.com/HTC-Leo-Revival-Project/HtcHd2Pkg) is its
  newer rewrite (release `alpha`: `uefi.img`, `LEOIMG.nbh`).
- The UEFI carries only a minimal device tree (interrupts, timer, memory,
  framebuffer). The full one comes from the `devicetree` line of the
  systemd-boot entry, with the flat `qcom-qsd8250-htc-leo.dtb` at the root of
  the card's first partition.

## Install

You need an HTC HD2 (HTC Leo) that you are ready to risk, a microSD card of
16 GB or more, a PC with Linux, and the USB cable. Back up what matters first:
**the UEFI step replaces MAGLDR and the Android in the phone's NAND.** The
generic advice of [PORT-WITH-CLAUDE.md](../../docs/PORT-WITH-CLAUDE.md) (back
up, one change at a time, ask before anything that writes to the phone) applies.

1. **HSPL.** The phone needs HSPL (a patched bootloader that accepts custom
   images). It was already on the phone used here, and this repository does not
   explain how to install it: follow the
   [HTC Leo Revival Project](https://github.com/HTC-Leo-Revival-Project) and the
   HD2 community guides. Do **not** flash a radio or an SPL for this port: a bad
   SPL flash is the one mistake that cannot be undone over USB. The bootloader
   screen of the phone used here (hold Volume Down while powering on) reads
   `PB81100 HX-BC`, `SPL-2.08.HSPL 8G XE`, `CotullaHSPL 0x50`; the PC then sees
   USB `0bb4:00ce`.
2. **EDK2 UEFI.** Download `LEOIMG.nbh` from the `alpha` release of
   [HtcHd2Pkg](https://github.com/HTC-Leo-Revival-Project/HtcHd2Pkg) and flash
   it through HSPL, as that project describes. Done once on the phone used here.
3. **Get the image.** From the Actions page of the repository, download the
   artifact `htc-leo-cheip-image` (the release variant) and check it:

   ```sh
   unzip htc-leo-cheip-image.zip          # gives htc-leo-cheip.img.xz and SHA256
   sha256sum -c SHA256
   ```

4. **Write the card.** Find the card with `lsblk` and check that the size is
   the card's: the next command erases the device you name.

   ```sh
   xzcat htc-leo-cheip.img.xz | sudo dd of=/dev/sdX bs=4M conv=fsync status=progress
   ```

   The card has two partitions: the first (FAT32, `pmOS_boot`) holds the boot
   loader, the kernel and the device tree; the second is the root file system.
5. **Wi-Fi board file and Bluetooth firmware (optional, your own phone).** Both
   are vendor files that the project cannot ship. With the card still in the
   PC, mount its second partition and run the scripts on it (they download from
   public sources, check the file on your PC and write one file each):

   ```sh
   sudo mkdir -p /mnt/hd2root && sudo mount /dev/sdX2 /mnt/hd2root
   devices/htc-leo/tools/htc-leo-wifi-install.sh --root /mnt/hd2root --dry-run
   devices/htc-leo/tools/htc-leo-wifi-install.sh --root /mnt/hd2root
   devices/htc-leo/tools/htc-leo-bt-install.sh   --root /mnt/hd2root --dry-run
   devices/htc-leo/tools/htc-leo-bt-install.sh   --root /mnt/hd2root
   sync && sudo umount /mnt/hd2root
   ```

   - Wi-Fi: the board file is cut from the public GPL source of the HD2
     community kernel, or taken with `--nvram FILE` from your own backup. The
     chip has no address of its own on this board, so the script adds a
     `macaddr=` line: a random **locally administered** address (the
     `02:` bit is set, so it cannot clash with a real maker's address) printed
     when it is made, or the one you give with `--mac`. Details in
     [WIFI.md](WIFI.md).
   - Bluetooth: the script downloads a public generic BCM4329 patch file and
     checks its format and checksum, or takes your own file with `--file`
     (the HTC one from your Android: `adb pull /system/etc/firmware/BCM4329B1.hcd`).
     The provenance and licence of the public copy are not known; your own
     file is the clean choice.
   - On a **devel** image these scripts also work over USB with
     `--iface <interface of the phone>` instead of `--root`.
6. **First start.** Plug the USB cable in **before** powering on, put the card
   in, power on. The UEFI starts systemd-boot, then Linux, then the Cheip shell.
   `hci0` (Bluetooth) is patched about 40 s after power on and `wlan0` appears
   about 70 s after. Take a hard reset by holding the power key if the phone
   freezes.

If you do not do step 5, Wi-Fi and Bluetooth stay off and everything else
works.

## Known problems and workarounds

- **Wi-Fi first start fails at boot** (`brcmf_bus_started: failed: -110`). A
  second load of the driver works, so the service `htc-leo-wifi-reload` loads it
  again once, 45 s after boot if `wlan0` is missing. The cause is not known
  (the level-interrupt patches 0010 to 0012 did not remove it). Do not unload
  and load `brcmfmac` by hand over and over: one such test ended in a kernel oops
  and a chip that did not answer until the next restart.
- **Wi-Fi channels 12 and 13 stay passive**: the kernel cannot read
  `regulatory.db` that early. Run `sudo iw reg set <country>` (not kept after a
  restart).
- **Bluetooth patch at boot**: the driver starts the chip before the root file
  system is there, so the firmware file is not found at first. The service
  `htc-leo-bt-patch` powers the chip off for 15 s and on again once. Do not use
  `btattach` on this phone (it left three processes stuck).
- **The modem can freeze the whole phone.** After `AT+CFUN?` on the AT channel,
  and after one test call to the RPC router, the phone kept answering ping while
  user space stopped (a hard reset was needed). Never close an opened modem
  channel. Do not send `AT+CFUN?` or RPC calls until the cause is found. The
  modem driver is not loaded at boot on purpose, and ModemManager must not get
  the port yet (see [TELEPHONY.md](TELEPHONY.md) sections 3, 9 and 12).
- **Reading an I2C address nobody answers** used to lock the controller
  (touch and battery gauge died until restart). Patch 0006 fixes it and was
  checked on the phone; the flag `/var/lib/cheip/no-i2cscan` still turns the
  shell's bus scan off.
- **Slow interface.** The shell draws on the CPU into the UEFI framebuffer with
  no vsync: about 12 frames per second full screen. Animations are off by
  default.
- **Only 452 MB of RAM.** Compressed swap (zram) is on; large apps will not fit.
- **Two Cheip phones on the same cable setup**: a second phone with the same
  address `172.16.42.1` takes the route. Check `ip route get 172.16.42.1` and the
  phone's kernel (`uname -r` must say 7.1.6) before running anything on a devel
  image.

## Checklist for the next steps

Release workflow (needs CI and the phone, nothing here was run):

- [ ] Run the workflow with `variant=both`; both artifacts appear, the release
  image passes the in-build check (no `devel-image` marker, no `sshd`).
- [ ] Release image on the phone: it boots to the shell; `nc -z 172.16.42.1 22`
  and `nc -z 172.16.42.1 23` from the PC both fail; `ls /var/lib/cheip/devel-image`
  says no such file.
- [ ] Devel image on the phone: `ssh cheip@172.16.42.1` works, installers work over
  USB; release image: installers work with `--root`.
- [ ] Decide when to attach the release image to a GitHub release (a tag run only
  builds the artifact).

Hardware, in the order of the generic guide:

- [ ] Screen: find why the MDP frame interrupt never arrives (`htcleo-mdp3`
  mode 1), then vsync and a real display driver.
- [ ] GPU: nothing exists; large work.
- [ ] Charging: measure a full recharge cycle; charge current control.
- [ ] Battery: calibrate the gauge's current scale and capacity curve.
- [ ] Wi-Fi: find the real cause of the first-start failure; load `regulatory.db`
  in time; remove the reload service.
- [ ] Bluetooth: device address, audio (A2DP is software on the CPU: BlueZ and
  PipeWire packages), low power mode.
- [ ] Sensors: measure the mount matrix (three poses), decide about loading the
  module at boot.
- [ ] Suspend: the real suspend steps, wake sources, modem state.
- [ ] Modem: one read-only query at a time with a SIM, find what freezes the
  phone, then ModemManager (plan in [TELEPHONY.md](TELEPHONY.md) sections 9 and 10).
- [ ] Audio: the DAL channels (not RPC), see [AUDIO.md](AUDIO.md).
- [ ] Camera and GPS: see [BLUETOOTH-GPS-CAMERA.md](BLUETOOTH-GPS-CAMERA.md).
- [ ] Kernel config: trim the debug options once the hardware work is done.
- [ ] microSD: card init `-110` and the read-only root seen once.

## References

- [akprof2000/htc-hd2-postmarketos](https://github.com/akprof2000/htc-hd2-postmarketos):
  postmarketOS on the downstream 3.0 kernel, from the card. It cannot run
  Cheip OS, but its drivers and notes help for touch, Wi-Fi and the modem.
- [HTC-Leo-Revival-Project/cLK](https://github.com/HTC-Leo-Revival-Project/cLK)
- [Issue #18](https://github.com/cheipstudio-cmyk/cheip-os/issues/18)
