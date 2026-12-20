# Pending kernel patches (written and built, not tried on the phone yet)

The backlight already works as the UEFI leaves it (lit): this only adds
switching it off and dimming.

Not in the APKBUILD. Rename it to the next free number, move it to `../` and add it to the APKBUILD sources only
after it has been tried on the phone, one change per boot.

- `0008` + `0009`: LCD backlight through the microp chip (on/off and 10 levels).
  The microp did not answer a plain read at 0x66 in the shell's bus scan: it is
  probably still in reset, GPIO 91 (`reset-gpios` of the node). Needs
  `CONFIG_BACKLIGHT_HTCLEO_MICROP=y` in `config-additions`. When it works the
  shell finds `/sys/class/backlight/htcleo-microp` and gets real brightness and
  a real screen-off.
