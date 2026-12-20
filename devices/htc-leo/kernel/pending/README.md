# Pending kernel patches (written and built, not tried on the phone yet)

None for now. Rename a patch written here to the next free number, move it to
`../` and add it to the APKBUILD sources only after it has been tried on the
phone, one change per boot.

(0008 and 0009, the microp backlight, moved to `../`: the driver builds
without warnings, and its three commands were checked by hand on the phone.
They are in the image to be tried; if the backlight misbehaves, take them out
of the APKBUILD and put them back here.)
