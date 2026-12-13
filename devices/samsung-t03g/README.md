# Samsung Galaxy Note II (`samsung-t03g`)

GT-N7100 (Exynos 4412, 2 GB RAM, Mali-400, 720x1280). Work in progress:
nothing has been tried on the phone yet.

- The phone has **no fastboot**: it starts from Samsung's S-Boot and is
  flashed in Download mode (Volume Down + Home + Power) with
  [Heimdall](https://glassechidna.com.au/heimdall/).
- The kernel and initramfs (`boot.img`) go to the `BOOT` partition (8 MB).
  The system lives on a microSD card (partition label `pmOS_root`).
- `EFS` (IMEI), `RADIO` and the bootloader are never written.
- The kernel is postmarketOS `linux-postmarketos-exynos4`
  ([exynos4-mainline](https://gitlab.com/exynos4-mainline/linux)). The Note 2
  comes in two screen versions; this folder uses the **S6EVR02** one
  (`exynos4412-n7100-s6evr02`). The other one is `-ea8061`: change
  `deviceinfo_dtb`. To tell them apart on Android:
  `cat /sys/class/lcd/panel/lcd_type` and `dmesg | grep "lcd panel"`.
- `device-samsung-t03g/` is the postmarketOS device package, based on
  `device-samsung-m0` (Galaxy S III) from pmaports (MIT).
- No Samsung files are in this repository.
