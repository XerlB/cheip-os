# Pending kernel patches (written and built, not tried on the phone yet)

(0091 and 0092, the modem tty driver, were tried on image 12 and moved to `../`.)

**Image 16 (1 Jan 2027) took 0076, 0077 (wake-up alarm, module, node on), 0083 (VIC fix for the MDP interrupt), 0084 (mdp3 diagnostics), 0085 and 0086 (SD clock kept on) out of this folder, before being tried: the freeze study showed the SD clock path is the cause, and every card write costs the owner a round. Each has an observable in `../../README.md` test list; if one misbehaves, move it back. The descriptions below still apply.**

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

- `0076-soc-qcom-add-a-wake-up-alarm-for-suspend-to-idle.patch` and
  `0077-dts-htc-leo-wake-up-alarm-node-disabled.patch`: a wake-up alarm for
  suspend-to-idle (the match register of the DG timer, interrupt 8, marked as a
  wake-up interrupt) and the counter that tells how long the phone slept. The
  phone has no clock chip, so without it nothing ends a sleep but the power key.
  `CONFIG_QCOM_HTCLEO_WAKEALARM` is `default n` (build it as `=m`), the device
  tree node is `status = "disabled"`: the patches change nothing until both are
  switched on. Compiles with gcc 14, `W=1`, no warning; `git apply` passes on the
  tree with 0010 to 0092; not tried on the phone. Needs 0070 to 0072 for the
  node's neighbourhood. First test is outside suspend, see
  `../../POWER.md` section 8, step 6.
- `0082` to `0086` (study of 31 December, see `../../DISPLAY-STORAGE.md`):
  `0082` (device tree) and `0083` (driver) are two alternative fixes for the
  MDP interrupt that the VIC never enables (use one); `0084` is the
  htcleo-mdp3 diagnostics and timer fallback (needs 0080); `0085` and `0086`
  are the SD host clock retry and the `htc,keep-clock-on` option (0086 only
  if the sysfs test `power/control = on` helped). All apply on the full
  APKBUILD chain with `git apply` and compile (W=1, gcc 15); none was tried
  on the phone. `../../tools/htc-leo-dtb-add-mdp-irq.sh` makes the 0082
  change on a copy of a dtb for a test without a new kernel.
- `0100-dts-htc-leo-adreno-200-gpu-node-disabled.patch`: the device-tree node
  of the Adreno 200 (registers `0xa0000000`, interrupt 20) with the two GPU
  clock ids (55 IMEM, 56 GRP) added to `qcom,clk-ids`. The node stays
  `disabled`: the msm driver writes a GPU register while probing, so the power
  rail (no driver yet) and the clocks must be on first. Compile-checked with
  dtc and `git apply --check` on the image-9 tree, not tried on the phone. Read
  `../../GPU.md` (steps 5 to 7) before enabling anything. No firmware file
  goes into git.
- `0101-dts-htc-leo-camera-description-variant.patch`: new device tree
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


- `0014-dts-htc-leo-wifi-sdio-cmd-pad-8ma-and-longer-power-on-delay.patch`:
  the SDIO command pad at 8 mA (as the downstream board code) and a longer
  power-on delay for the Wi-Fi chip. Not thought to be the cause of the first
  start failure (see `../../WIFI.md`); `0013` (now in the patch chain) is.
