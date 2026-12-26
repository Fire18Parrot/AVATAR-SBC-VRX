import os,struct,fcntl,time
f=os.open("/dev/aicmem",os.O_RDWR)
def rd(a,n=4): os.lseek(f,a,0); return os.read(f,n)
def r32(a): return struct.unpack("<I",rd(a))[0]
def wr(a,b): os.lseek(f,a,0); os.write(f,b+b"\0"*(-len(b)%4))
def w32(a,v): wr(a,struct.pack("<I",v))
def call(c,a=0):
    b=bytearray(struct.pack("<II",c,a)); fcntl.ioctl(f,0xC008A101,b); return struct.unpack("<II",b)[1]
def load(name):
    b=open(name,"rb").read(); wr(0x19f800,b); assert rd(0x19f800,(len(b)+3)&~3)[:len(b)]==b
    assert r32(0x159d3c)==0x402; w32(0x159d40,0x19f801)
def start(c,a=0): fcntl.ioctl(f,0xC008A102,bytearray(struct.pack("<II",c,a)))
