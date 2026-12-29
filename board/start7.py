# start7.py : puts chip7 into the chip and starts it (then run rx)
exec(open("/root/chip.py").read()); load("/root/chip7.bin")
# 0x10000001: bit 28 keeps the block that sends awake, 1 = 40 MHz wide [M]. With 2 in there the packet left at half speed. The pause is a guess, it was
# never tried shorter
w32(0x40330800,0x10000001); time.sleep(.02)
# [M] No waiting before sending: without these three the beacon came up to 2 ms late and the VTX often did not accept us. First: no random waiting time.
# The other two raise the "channel is busy" limits from -62 to +20 dBm, so nothing counts as busy
# WARNING: this receiver does not listen before it sends. Know what that means where you live
for a,v in ((0x4032020c,0x0002f001),(0x4033b3ac,0x1a314314),(0x4033b3d4,0x1a314014)): w32(a,v)
# only to see in the log that this is the firmware whose watchdogs chip7.c feeds
print("watchdog load/value/control", [hex(r32(0x40104000+4*k)) for k in range(3)])
# PREWAIT: extra seconds before the takeover, for tests. It showed that the chip stopped 16 s after the takeover and not after the first beacon: that
# is how the watchdog was found
time.sleep(float(os.environ.get("PREWAIT","0")))
# 61 before 60: 60 never returns. GAIN = entry of the firmware's gain table to begin with, SHIFT = factor 2^n for the 8-bit samples; [M] every setting
# that worked here used 3; rx then sets the gain by itself
start(61,int(os.environ.get("GAIN","08"),16)); time.sleep(.05); start(60,int(os.environ.get("SHIFT","3")))
