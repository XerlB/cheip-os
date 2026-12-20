# Pending kernel patches (written and built, not tried on the phone yet)

Not in the APKBUILD. Rename one to the next free number, move it to `../` and
add it to the APKBUILD sources only after it has been tried on the phone, one
change per boot.

The backlight already works as the UEFI leaves it (lit): this only adds
switching it off and dimming.

- `0008` + `0009`: LCD backlight through the microp chip (10 levels, and a real
  "off"). The chip answers at I2C 0x66 as the bootloader leaves it, so the node
  has no reset line. Checked by hand on the phone (`i2cw 0 0x66 ...`): manual
  mode (`0x23 1 0`), level 0 (`0x22 0x00`), then `0x26 0` turns the light off
  completely; `0x26 0` alone only dims it and leaves the chip in automatic
  mode; `0x23 1 0`, `0x22 0x90`, `0x26 1` brings it back to full. The driver
  does exactly that. Needs `CONFIG_BACKLIGHT_HTCLEO_MICROP=y` in
  `config-additions`. When it loads the shell finds
  `/sys/class/backlight/htcleo-microp` and gets a real screen-off and dimming.
