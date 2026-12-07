#!/usr/bin/env python3
"""Put a new device tree into a boot.img (kernel + appended DTB), keep the rest.
   repack-dtb.py <boot.img> <new.dtb> <out.img>   [extra cmdline words]  (no CI rebuild needed for DTB-only changes)"""
import struct, subprocess, sys, tempfile, os
img, dtb, out = sys.argv[1:4]
extra = sys.argv[4] if len(sys.argv) > 4 else ""   # optional extra kernel command line words
d = open(img, "rb").read()
ks, ka, rs, ra, ss, sa, ta, ps, hv = struct.unpack_from("<9I", d, 8)
cmd = (d[0x40:0x240].split(b"\0")[0] + d[0x260:0x660].split(b"\0")[0]).decode()
k = d[ps:ps + ks]
rd = d[ps + ((ks + ps - 1) // ps) * ps:][:rs]
i = k.rfind(b"\xd0\x0d\xfe\xed")
assert i > 0 and i + struct.unpack(">I", k[i + 4:i + 8])[0] == len(k), "DTB not at the end of the kernel"
t = tempfile.mkdtemp()
open(t + "/k", "wb").write(k[:i] + open(dtb, "rb").read())
open(t + "/r", "wb").write(rd)
here = os.path.dirname(os.path.abspath(__file__))
subprocess.check_call([sys.executable, "-I", here + "/../../../kernel/mkbootimg.py", "--kernel", t + "/k", "--ramdisk", t + "/r",
    "--base", "0x0", "--kernel_offset", "0x8000", "--ramdisk_offset", "0x1000000", "--second_offset", "0xf00000",
    "--tags_offset", "0x100", "--pagesize", str(ps), "--cmdline", (cmd + " " + extra).strip(), "-o", out])
print("wrote", out)
