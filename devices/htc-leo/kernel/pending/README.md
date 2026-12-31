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

- `0100-dts-htc-leo-adreno-200-gpu-node-disabled.patch`: the device-tree node
  of the Adreno 200 (registers `0xa0000000`, interrupt 20) with the two GPU
  clock ids (55 IMEM, 56 GRP) added to `qcom,clk-ids`. The node stays
  `disabled`: the msm driver writes a GPU register while probing, so the power
  rail (no driver yet) and the clocks must be on first. Compile-checked with
  dtc and `git apply --check` on the image-9 tree, not tried on the phone. Read
  `../../GPU.md` (steps 5 to 7) before enabling anything. No firmware file
  goes into git.

Rename a patch written here to the next free number, move it to `../` and add
it to the APKBUILD sources only after it has been tried on the phone, one
change per boot.
