#!/usr/bin/env python3
"""freezewatch-recv: PC side of freezewatch (see ../FREEZE.md).

Listens for the UDP lines of freezewatch on the phone and writes them to a log
file with the PC clock in front. At the same time it looks at the phone from
outside, so the log shows WHEN each service died and in which order:

  PING   one ICMP echo per second (through the system 'ping')
  TCP    a TCP connect to the ssh port: the kernel answers it, user space is
         not needed (SYN accepted = the network stack is alive)
  BANNER the same connection, then waits for "SSH-2.0-..." : that needs a
         forked sshd, so it fails when user space is stuck (this is exactly
         "banner exchange timed out")
  SILENT no heartbeat line for more than 3 s

Every line is flushed and fsync'ed: the file survives a crash of the PC.
Run it BEFORE the risky step and leave it running.

    python3 -I freezewatch-recv.py --listen 0.0.0.0:9999 --phone 172.16.42.1 --log freeze-$(date +%H%M%S).log

No password is used and nothing is sent to the phone except ping and the TCP
connection to the ssh port (closed at once after the banner).
"""
import argparse
import os
import socket
import subprocess
import sys
import threading
import time

lock = threading.Lock()
logf = None
last_hb = [time.time()]


def out(tag, text):
    line = "%s %-6s %s" % (time.strftime("%H:%M:%S") + ".%03d" % (int(time.time() * 1000) % 1000), tag, text)
    with lock:
        print(line, flush=True)
        if logf:
            logf.write(line + "\n")
            logf.flush()
            try:
                os.fsync(logf.fileno())
            except OSError:
                pass


def ping_loop(host):
    state = None
    while True:
        r = subprocess.run(["ping", "-c", "1", "-W", "1", host], stdout=subprocess.DEVNULL,
                           stderr=subprocess.DEVNULL)
        now = r.returncode == 0
        if now != state:
            out("PING", "answers" if now else "NO ANSWER")
            state = now
        time.sleep(1)


def tcp_loop(host, port, every):
    st_c = st_b = None
    while True:
        t0 = time.time()
        connected = banner = False
        try:
            s = socket.create_connection((host, port), timeout=3)
            connected = True
            s.settimeout(3)
            try:
                data = s.recv(64)
                banner = data.startswith(b"SSH-")
            except OSError:
                banner = False
            s.close()
        except OSError:
            pass
        dt = time.time() - t0
        if connected != st_c:
            out("TCP", "port %d accepts connections" % port if connected else "port %d NOT reachable" % port)
            st_c = connected
        if banner != st_b:
            out("BANNER", "ssh banner received (%.1f s)" % dt if banner else "NO ssh banner within 3 s (user space stuck?)")
            st_b = banner
        time.sleep(every)


def silent_loop():
    state = False
    while True:
        late = time.time() - last_hb[0] > 3
        if late != state:
            out("SILENT" if late else "BACK", "no heartbeat line for more than 3 s" if late else "heartbeat lines again")
            state = late
        time.sleep(0.5)


def main():
    global logf
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--listen", default="0.0.0.0:9999", help="IP:PORT to listen on (default 0.0.0.0:9999)")
    ap.add_argument("--phone", help="phone IP: also run the ping, TCP and banner checks (172.16.42.1)")
    ap.add_argument("--port", type=int, default=22)
    ap.add_argument("--tcp-every", type=float, default=5.0, help="seconds between ssh banner checks (default 5)")
    ap.add_argument("--log", default="freezewatch.log")
    a = ap.parse_args()
    ip, port = a.listen.rsplit(":", 1)
    sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    sock.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    sock.bind((ip, int(port)))
    logf = open(a.log, "a", encoding="utf-8", errors="replace")
    out("INFO", "listening on %s, log %s" % (a.listen, a.log))
    threading.Thread(target=silent_loop, daemon=True).start()
    if a.phone:
        threading.Thread(target=ping_loop, args=(a.phone,), daemon=True).start()
        threading.Thread(target=tcp_loop, args=(a.phone, a.port, a.tcp_every), daemon=True).start()
    try:
        while True:
            data, _ = sock.recvfrom(4096)
            last_hb[0] = time.time()
            out("PHONE", data.decode("utf-8", "replace").rstrip("\n"))
    except KeyboardInterrupt:
        out("INFO", "stopped")


if __name__ == "__main__":
    sys.exit(main())
