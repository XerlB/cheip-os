import os, sys, time, select, termios
p = sys.argv[1]
fd = os.open(p, os.O_RDWR | os.O_NOCTTY)
def rd(t):
    out=b''
    end=time.time()+t
    while time.time()<end:
        r,_,_=select.select([fd],[],[],0.05)
        if r: out+=os.read(fd,512)
    return out
print("urc:", rd(1.0))
for cmd in sys.argv[2:]:
    os.write(fd,(cmd+"\r").encode())
    print(repr(cmd), "->", rd(0.6))
