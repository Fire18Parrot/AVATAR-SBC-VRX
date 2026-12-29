#!/usr/bin/env python3
"""initrd.py IN OUT : adds the boot screen to the board's start file (/boot/initrd.img-*), so that it shows before the card's file system is there.
The kernel unpacks several archives one after the other; this adds one at the end and leaves the original part as it is."""
import pathlib, sys
H = pathlib.Path(__file__).resolve().parent; T = "usr/share/plymouth/themes/avatar"
src, out = sys.argv[1:]; a = pathlib.Path(src).read_bytes()
if T.encode() in a[-200000:]: sys.exit("the boot screen is in there already: start from the original")
def entry(name, mode, data=b"", ino=[0x700000]):
    ino[0] += 1; n = name.encode() + b"\0"; v = [ino[0] if mode else 0, mode, 0, 0, 1, 0, len(data), 0, 0, 0, 0, len(n), 0]
    h = b"070701" + b"".join(b"%08X" % x for x in v) + n; pad = lambda b: b + bytes(-len(b) % 4); return pad(h) + pad(data)
b = entry(T, 0o40755) + b"".join(entry(f"{T}/{p.name}", 0o100644, p.read_bytes()) for p in sorted((H / "avatar").iterdir()))
b += entry("etc/plymouth/plymouthd.conf", 0o100644, (H / "plymouthd.conf").read_bytes()) + entry("TRAILER!!!", 0)
a += bytes(-len(a) % 4); b += bytes(-len(b) % 512); pathlib.Path(out).write_bytes(a + b); print(f"{len(b)} bytes added")
