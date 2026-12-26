#!/usr/bin/env python3
# aiccap.py SOURCE COUNT OUT : raw captures from the AIC8800D80, receive only. Needs /dev/aicmem (patched driver).
import os,struct,sys,time
SRC=dict(adc=(0x00f00010,2),rcadc=(0x00f10010,0),dcc=(0x11f10010,0),predgc=(0x22f10010,0),notch=(0x33f10010,0),rx=(0x44f10010,0),rcin=(0x00f50010,0),rcout=(0x11f50010,0))
f=os.open("/dev/aicmem",os.O_RDWR)
def rd(a,n=4): os.lseek(f,a,0); return os.read(f,n)
def r32(a): return struct.unpack("<I",rd(a))[0]
def w32(a,v): os.lseek(f,a,0); os.write(f,struct.pack("<I",v))
RUN={80:0x301,40:0x341,20:0x361}   # MS/s. Do not use 0x701: it hangs the chip
def capture(src,wait=0.004,rate=20):
    run=RUN[rate]
    ctl,low=SRC[src]; clk=r32(0x40330800); mux=r32(0x4034202c)
    try:
        w32(0x4034202c,(mux&~0xff)|(mux&0x70)|low); w32(0x40342000,ctl); w32(0x40330800,0x10000002)
        w32(0x40342004,run); time.sleep(wait); w32(0x40342004,run|8)
        for i in range(50):
            end=r32(0x40342228)
            if not end>>31: break
        w32(0x40342004,0)
        b=rd(0x100000,131072) if not end>>31 else b""      # never read while it records
    finally:
        w32(0x40342004,0); w32(0x40330800,clk); w32(0x40342000,0x10199); w32(0x4034202c,mux)
    return end,b
if __name__=="__main__":
    src,n,out=sys.argv[1],int(sys.argv[2]),open(sys.argv[3],"wb")
    keep=rd(0x100000,131072)          # what the chip had there, put back at the end
    ends=[]
    for i in range(n):
        end,b=capture(src,rate=int(os.environ.get("RATE","20"))); ends.append(hex(end)); out.write(struct.pack("<I",end)+b)
    if "-r" in sys.argv:
        os.lseek(f,0x100000,0); os.write(f,keep)
    print(src,"end",ends[:6],"head",b[:32].hex())
