# The PC-side of our programs in the Wi-Fi chip, run on the board as root: read and write the chip's memory, load a program, start it.
# Needs /dev/aicmem (driver/aicmem.c). Labels as in docs/RESEARCH.md: [M] measured, [C] read from the firmware, [G] a guess.
# No functions beyond this on purpose: start7.py and analog/chan.sh run this file with exec() and use its names directly.
import os,struct,fcntl,time
f=os.open("/dev/aicmem",os.O_RDWR)
# file position = chip address, so a seek is the address
def rd(a,n=4): os.lseek(f,a,0); return os.read(f,n)
def r32(a): return struct.unpack("<I",rd(a))[0]
# padded to whole words: the driver takes nothing else
def wr(a,b): os.lseek(f,a,0); os.write(f,b+b"\0"*(-len(b)%4))
def w32(a,v): wr(a,struct.pack("<I",v))
# 0xC008A101 / A102: our own ioctl numbers, defined in driver/aicmem.c. Message 0x402 is used because [M] the running firmware only echoes its two
# words, so taking its handler over costs nothing
def call(c,a=0):
    b=bytearray(struct.pack("<II",c,a)); fcntl.ioctl(f,0xC008A101,b); return struct.unpack("<II",b)[1]
# 0x19f800: [M] nothing of the running firmware was disturbed there. The program may have 4 KB (chip.ld)
# read back and compared before it is started: a crash of the chip has taken the whole board down with it [M]
def load(name):
    b=open(name,"rb").read(); wr(0x19f800,b); assert rd(0x19f800,(len(b)+3)&~3)[:len(b)]==b
    # [C] the firmware's message table: 0x159d3c holds the number (0x402), 0x159d40 the handler. The assert catches another firmware version, where
    # these addresses are something else. +1 = Thumb code, as the ARM manual asks for
    assert r32(0x159d3c)==0x402; w32(0x159d40,0x19f801)
# for programs that never return: waiting for an answer would end in a timeout of the driver
def start(c,a=0): fcntl.ioctl(f,0xC008A102,bytearray(struct.pack("<II",c,a)))
