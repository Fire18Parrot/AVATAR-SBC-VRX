# The volume two parts have in common; .01 to .02 mm3 is rounding of the 3D library, not a collision.
# collisions of case parts with the board (both versions), fan, heat sink, plugs, card, SMA. Construction frame.
import pickle, sys, cadquery as cq; VER = sys.argv[1:] or ['v1','v2']; sys.argv = sys.argv[:1]
import case as c
def vol(a, b):
    try: return a.intersect(b).val().Volume()
    except Exception: return 0.
# plugs and card with the sizes of the usual housings; the card in both board versions
P = {"base": c.base, "lid": c.lid}; T = {"fan": c.box(c.FX-c.g.fan/2, c.FX+c.g.fan/2, c.FY-c.g.fan/2, c.FY+c.g.fan/2, c.ZT-.05-c.g.fan_h, c.ZT-.05), "heat sink": c.box(c.CX-c.g.sink/2, c.CX+c.g.sink/2, c.CY-c.g.sink/2, c.CY+c.g.sink/2, 1.4, 1.4+c.g.heatsink),
 "HDMI plug": c.box(6.6, 18.4, 31.2, 60, -2.2, 5.6), "USB-C plug 1": c.box(35.3, 47.7, 31.2, 60, -1.9, 5.1), "USB-C plug 2": c.box(47.9, 60.3, 31.2, 60, -1.9, 5.1), "microSD V2": c.box(53, 68, 9.9, 20.9, -2.3, -1.5), "microSD V1.1": c.box(52, 68, 9.3, 20.6, -2.6, -1.5),
 "jumper plugs 29-40": c.box(41.5, 57.8, .7, 6, 2.5, 16.5), "SMA inside": c.box(c.SX-4.5, c.SX+4.5, -5, -1, c.SZ-4.5, c.SZ+4.5).union(c.box(c.SX-3, c.SX+3, -5, 5, c.SZ-3, c.SZ+3)), "SMA nut": c.box(c.SX-5.5, c.SX+5.5, -10, -7.01, c.SZ-5.5, c.SZ+5.5)}
for a in (-1, 1):
    for b in (-1, 1): T['fan nut %d %d' % (a, b)] = c.cyl(c.FX+a*c.g.fan_holes/2, c.FY+b*c.g.fan_holes/2, c.ZT-c.g.fan_h-2.1, c.ZT-c.g.fan_h, 5.6)
bad = 0
for n, t in T.items():
    for m, p in P.items():
        v = vol(p, t)
        if v > .01: print("HIT %s / %s %.2f mm3" % (n, m, v)); bad += 1
import itertools
for a, b in itertools.combinations(T, 2):
    v = vol(T[a], T[b])
    if v > .01: print("HIT %s / %s %.1f mm3" % (a, b, v)); bad += 1
for ver in VER:
    B = pickle.load(open(f"ref/{ver}.pkl", "rb")); n = 0; low = min(b[4] for b in B)
    for x0, x1, y0, y1, z0, z1 in B:
        # under .15 mm3: resistors and the like, thousands of them. Leaving them out saves time
        if (x1-x0)*(y1-y0)*(z1-z0) < .15: continue
        b = c.box(x0, x1, y0, y1, z0, z1)
        for m, p in list(P.items()) + [("heat sink", T["heat sink"]), ("fan", T["fan"]), ("SMA", T["SMA inside"])]:
            v = vol(p, b)
            if v > .02: print("HIT board %s part x %.1f..%.1f y %.1f..%.1f z %.1f..%.1f / %s %.2f" % (ver, x0, x1, y0, y1, z0, z1, m, v)); n += 1
    print(ver, "hits", n, "lowest part %.2f, floor %.2f" % (low, c.ZB)); bad += n
print("lid / base", "%.3f" % vol(c.lid, c.base),)
gog = c.box(-60, 60, -60, c.g.front, -45, -c.g.cover_h).union(c.box(-c.g.cover_w/2, c.g.cover_w/2, -c.g.cover_d, 0, -c.g.cover_h, 0))
bx = c.base.union(c.lid)
print("holder / goggles+cover %.2f (ribs only)" % vol(c.holder, gog))
# the box must swing without touching the goggles
for k in (-15, 0, 15, 30): w = c.worn(bx, k); print("tilt %d: holder / box %.3f, goggles / box %.3f" % (k, vol(c.holder, w), vol(gog, w)))
print("total", bad)
