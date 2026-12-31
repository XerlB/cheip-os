# Pending kernel patches (written and built, not tried on the phone yet)

- `0075-bluetooth-hci_bcm-bcm4329-no-early-baudrate.patch`: stops the line
  discipline from sending the baud command before the HCI reset for the
  BCM4329. Applies on the pristine tree; not tried. Only needed if the first
  `-bt` boot shows `command 0xfc18 tx timeout` (see
  `../../BLUETOOTH-GPS-CAMERA.md`).

- `0091-tty-add-the-htcleo-smd-tty-modem-at-channel-driver.patch` and
  `0092-dts-htc-leo-smd-tty-node.patch`: the modem AT channel as
  `/dev/ttyHTCLEO0` (module `htcleo-smd-tty`, `CONFIG_HTCLEO_SMD_TTY=m`, line
  in `config-additions.smd-tty`). Written against the tree of image 9
  (clean tree + 0010 0011 0012 0061 0062 0074), `git apply --check` passes,
  compiles as a module with gcc 15 / W=1 / armv7. Not tried on the phone.
  Add them last, with or without 0090 (the proc_comm timeout, strongly advised
  with them: see `../../TELEPHONY.md` sections 8 to 11 before anything else). The package
  must NOT install the udev rule for ModemManager
  (`../../pkg/udev/90-htc-leo-modem.rules.not-installed`).

- `0100-dts-htc-leo-camera-description-variant.patch`: new device tree
  `qcom-qsd8250-htc-leo-cam.dts` (includes the normal one) describing the
  camera: S5K3E2FX sensor node (I2C 0x10, reset GPIO 144, 24 MHz clock, parallel
  bus pins GPIO 0..15) and the VFE node (0xa0f00000, interrupt 57), all
  disabled, no driver exists. Adds clock numbers 40 and 41 to the clock list
  of that variant only. Applies after the APKBUILD's device tree patches and
  compiles with `cpp` + `dtc`; not booted. See `../../CAMERA.md`. Not in the
  APKBUILD.

Rename a patch written here to the next free number, move it to `../` and add
it to the APKBUILD sources only after it has been tried on the phone, one
change per boot.
