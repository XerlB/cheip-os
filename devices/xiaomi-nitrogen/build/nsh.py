#!/usr/bin/env python3
"""Run one command in the phone's postmarketOS debug shell (telnet 172.16.42.1)
and print its output.   nsh.py 'dmesg | tail -20'"""
import socket, sys, time, uuid

def run(cmd, host="172.16.42.1", timeout=20):
    s = socket.create_connection((host, 23), timeout=5)
    s.settimeout(1)
    mark = uuid.uuid4().hex
    def drain(wait):
        out, end = b"", time.time() + wait
        while time.time() < end:
            try:
                d = s.recv(65536)
                if not d: break
                out += d; end = time.time() + wait
            except socket.timeout:
                if out: break
        return out
    drain(1.0)
    # the marker is typed split in two, so the echo of our own line never contains it whole
    s.sendall(f"({cmd}) 2>&1; echo {mark[:12]}\"\"{mark[12:]}\n".encode())
    buf, end = b"", time.time() + timeout
    while time.time() < end and not buf.rstrip().endswith(mark.encode()):
        try:
            d = s.recv(65536)
            if not d: break
            buf += d
        except socket.timeout:
            pass
    s.close()
    text = buf.decode(errors="replace").replace("\r", "")
    body = text.rsplit(mark, 1)[0]
    # drop the echoed command line (everything up to our marker echo)
    i = body.find(mark[:12] + '""')
    if i >= 0:
        body = body[body.find("\n", i) + 1:]
    return body

if __name__ == "__main__":
    sys.stdout.write(run(sys.argv[1]))
