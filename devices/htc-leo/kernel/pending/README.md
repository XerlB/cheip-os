# Pending kernel patches (written and built, not tried on the phone yet)

(0091 and 0092, the modem tty driver, were tried on image 12 and moved to `../`.)

- `0075-bluetooth-hci_bcm-bcm4329-no-early-baudrate.patch`: stops the line
  discipline from sending the baud command before the HCI reset for the
  BCM4329. Applies on the pristine tree; not tried. Only needed if the first
  `-bt` boot shows `command 0xfc18 tx timeout` (see
  `../../BLUETOOTH-GPS-CAMERA.md`).

Rename a patch written here to the next free number, move it to `../` and add
it to the APKBUILD sources only after it has been tried on the phone, one
change per boot.
