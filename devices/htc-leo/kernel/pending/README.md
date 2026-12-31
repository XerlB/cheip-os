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

Rename a patch written here to the next free number, move it to `../` and add
it to the APKBUILD sources only after it has been tried on the phone, one
change per boot.

- `0013-brcmfmac-poll-the-dongle-while-a-control-frame-is-in-flight.patch`
  and `0014-dts-htc-leo-wifi-sdio-cmd-pad-8ma-and-longer-power-on-delay.patch`:
  the Wi-Fi first-start analysis of 31 December (see `../../WIFI.md`, section
  "Why the first start fails"). 0013 polls the dongle while a control frame
  is in flight and waits for the backplane clock by polling; two module
  parameters (`ctl_poll_ms`, `ht_pend`) give back the stock behaviour. It
  compiled for armv7 (phone config, gcc 15, W=1, no warning); 0014 passes
  `dtc` together with the whole device-tree chain. Neither was run on the
  phone. Both apply on the pristine tree in the number order. Move them to
  `../` and add them to the APKBUILD (with `sha512sum`) once tried.
