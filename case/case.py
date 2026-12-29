# Case for the Radxa Cubie A7Z as goggles module. mm. The construction frame is MIRRORED (left-handed); everything is mirrored back in the export (real()). Origin: board corner next to pin 1 / antenna end; x along the 65 mm side, y from the header to the connectors, z = 0 on top of the board.
# "Mirrored": how it came to that was not written down. Everything fits together in this frame, so only the export turns it round. Sizes in
# the P table say where they come from; the rest was drawn around Radxa's 3D models of the board (V1.10, V2.00) and is a guess until somebody has
# printed it.
import cadquery as cq, json, sys
P = dict(
 heatsink=5.0, sink=15.0,   # heat sink: height above the chip, side (measured)
 fan=25.0, fan_h=7.0, fan_holes=20.0,   # fan: size, thickness (measured), hole spacing (usual for this size)
 cover_w=31.0, cover_d=34.0, cover_h=11.0,   # the goggles' fan cover: left-right, front-back, height: ESTIMATE from photos, MEASURE
 front=12.0,      # goggles' front edge to the cover's front face                    ESTIMATE, MEASURE
 play=0.25, finger=3.0, gap=3.3, hinge_r=4.5,   # hinge like the Avatar VRX / HDZero VRX (two fingers, M3 x 20); from photos
 wall=2.0, floor=1.6, lid=2.2, below=3.6, pcb=1.2)
P.update(json.loads(sys.argv[1]) if len(sys.argv) > 1 else {}); g = type('G', (), P)
# room around the board: 65 x 30 mm plus space for two lid posts at the left (x < 0) and air
X0, X1, Y0, Y1 = -6.0, 66.0, -5.0, 31.5                      # inside
# read off the board's 3D model
CX, CY = 28.2, 18.4      # middle of the chip and heat sink
# a 35 mm fan sits off the middle, or it would collide with the plugs of the button wires
FX, FY = (CX, CY) if g.fan <= 26 else (23.6, 13.2)      # middle of the fan: over the heat sink; a 35 mm one must keep clear of the button plugs on pins 29-40 (x from 41.5)
# 8.8: room for the header's pins under the fan [G]; 2.8 mm of air between heat sink and fan; 16.9: height of the plugs on the header
g.fan_bottom = max(8.8, 1.4 + g.heatsink + 2.8); ZT = max(g.fan_bottom + g.fan_h + 0.3, 16.9); ZB = -g.pcb - g.below; Z0 = ZB - g.floor
def box(x0, x1, y0, y1, z0, z1): return cq.Workplane("XY").box(x1 - x0, y1 - y0, z1 - z0, centered=False).translate((x0, y0, z0))
def cyl(x, y, z0, z1, d): return cq.Workplane("XY").circle(d / 2).extrude(z1 - z0).translate((x, y, z0))
# HOLES: from the board's 3D model. POSTS: at the end without connectors
HOLES = [(3.6, 3.6), (61.4, 3.6), (3.6, 26.5), (61.4, 26.5)]; POSTS = [(-3.0, -2.0), (-3.0, 28.1)]
o = box(X0 - g.wall, X1 + g.wall, Y0 - g.wall, Y1 + g.wall, Z0, ZT).edges("|Z").fillet(3.5).faces("<Z").edges().chamfer(0.8)
base = o.cut(box(X0, X1, Y0, Y1, ZB, ZT + 1).edges("|Z").fillet(1.5))
# 2.1 mm hole: an M2.5 screw cuts its own thread in plastic. 2.5 for M3 below
for x, y in HOLES: base = base.union(cyl(x, y, ZB - .5, -g.pcb, 5.6)).cut(cyl(x, y, ZB - .8, 1, 2.1))         # board: M2.5 x 5 into the plastic
for x, y in POSTS: base = base.union(box(X0 - .5, -0.6, y - 3.2 if y > 0 else Y0 - .5, Y1 + .5 if y > 0 else y + 3.2, ZB - .5, ZT)).cut(cyl(x, y, ZT - 14, ZT + 1, 2.5))   # lid: M3 x 10
# connectors: room for the plugs' housings
W1 = (Y1 - 1.0, Y1 + g.wall + 1)
# sizes of usual plug housings, + about 0.5 mm; not measured on particular cables
base = base.cut(box(5.6, 19.5, *W1, -2.6, 6.2)).cut(box(34.2, 62.0, *W1, -2.6, 6.2))
# microSD: end wall and a finger notch in the floor, wide enough for boards V1.1 and V2.0
base = base.cut(box(X1 - 1, X1 + g.wall + 1, 7.5, 23.2, ZB, -0.4)).cut(cq.Workplane("XY").circle(8.0).extrude(12).translate((X1 + g.wall + 1.5, 15.3, Z0 - 1)).intersect(box(50, 80, 0, 40, Z0 - 1, ZB + .01)))
# SMA: 1/4 inch bulkhead, in the top wall, antenna up; button wires: slot next to pins 29-40
# 6.5 mm hole for a 1/4 inch thread (6.35)
SX, SZ = 60.9, 7.5; base = base.cut(cq.Workplane("XZ").circle(3.25).extrude(6).translate((SX, Y0 + 2, SZ)))
base = base.cut(box(40.0, 55.5, Y0 - g.wall - 1, Y0 + 1, 2.5, 11.0))
# air out: slots on both long sides above the connectors and at the card end
for i in range(9):
    x = 6 + i * 3.8
    # 2 mm wide slots print without support
    if x < 24 or 36 < x < 38: base = base.cut(box(x, x + 2.0, Y0 - g.wall - 1, Y0 + 1, 1.5, min(13.5, ZT - 4)))
for i in range(13): x = 8 + i * 3.8; base = base.cut(box(x, x + 2.0, *W1, 8.2, min(14.8, ZT - 4)))
for i in range(5): y = 5.4 + i * 3.8; base = base.cut(box(X1 - 1, X1 + g.wall + 1, y, y + 2.0, 3.0, ZT - 7))
# the lid hooks in at one end and is screwed at the other: two screws instead of four
for i in (0, 1): y = 2.0 + i * 21; base = base.cut(box(X1 - .1, X1 + 1.2, y, y + 5.4, ZT - 5.6, ZT - 3.2))   # catches for the lid's hooks
# lid with the fan underneath
lid = box(X0 - g.wall, X1 + g.wall, Y0 - g.wall, Y1 + g.wall, ZT, ZT + g.lid).edges("|Z").fillet(3.5).faces(">Z").edges().chamfer(1.0)
lid = lid.union(box(50, X1 - 2.2, Y0 + .25, Y0 + 1.75, ZT - 2.5, ZT + .1)).union(box(50, X1 - 2.2, Y1 - 1.75, Y1 - .25, ZT - 2.5, ZT + .1))
for i in (0, 1): y = 2.2 + i * 21; lid = lid.union(box(X1 - 2.0, X1 - .25, y, y + 5, ZT - 5.2, ZT + .1)).union(cq.Workplane("XZ").polyline([(X1 - .3, ZT - 3.5), (X1 + .9, ZT - 3.5), (X1 - .3, ZT - 5.2)]).close().extrude(-5).translate((0, y, 0)))
# rings with ribs instead of one open hole: no finger in the fan
ro = g.fan / 2 - 1.3; ring = cq.Workplane("XY").circle(ro).circle(ro * .78).extrude(9).union(cq.Workplane("XY").circle(ro * .65).circle(ro * .43).extrude(9)).translate((FX, FY, ZT - 2)); spokes = box(FX - ro - .1, FX + ro + .1, FY - .9, FY + .9, ZT - 2, ZT + 7); rib = spokes
for a in (60, 120): rib = rib.union(spokes.rotate((FX, FY, 0), (FX, FY, 1), a))
lid = lid.cut(ring.cut(rib))
for a in (-1, 1):
    for b in (-1, 1): x, y = FX + a * g.fan_holes / 2, FY + b * g.fan_holes / 2; lid = lid.cut(cyl(x, y, ZT - 1, ZT + 5, 2.8)).cut(cyl(x, y, ZT + 1.3, ZT + 5, 5.4))
for x, y in POSTS: lid = lid.cut(cyl(x, y, ZT - 1, ZT + 5, 3.3)).cut(cyl(x, y, ZT + 1.2, ZT + 5, 6.0))
# hinge on the top wall (-y is up when worn), at the goggles' side; stands on the print bed
# the hinge lies flat on the print bed: the layers then run along the load, not across it
HX, HY, HZ = 30.0, Y0 - g.wall - 6.5, Z0 + 5.0; R = g.hinge_r
def finger(x, t):   # flat towards the bed, round at the end
    f = cq.Workplane("YZ").polyline([(Y0 - g.wall + 1, Z0), (HY - R + 3, Z0), (HY - R, Z0 + 3), (HY - R, HZ), (HY - R + 1.4, HZ + R - 1.4), (HY, HZ + R), (Y0 - g.wall - 1.5, HZ + R), (Y0 - g.wall + 1, HZ + R + 2.5)]).close().extrude(t)
    return f.translate((x, 0, 0)).cut(cq.Workplane("YZ").circle(1.65).extrude(t + 2).translate((x - 1, HY, HZ)))
for a in (-1, 1): base = base.union(finger(HX + a * (g.gap + g.finger) / 2 - g.finger / 2, g.finger))
# holder: presses over the goggles' fan cover. Own frame: X left-right, Y forward (0 = front face of the cover), Z up (0 = top of the cover)
w, d, h, p, t = g.cover_w + 2 * g.play, g.cover_d + 2 * g.play, g.cover_h, g.play, 2.6
# 8 mm ahead of the goggles' front edge [G], so that the box can swing
RE = g.front + 8.0; HH = 4.0 - 4.0 - 5.6                       # hinge: ahead of the cover, below its top
holder = box(-w/2 - t, w/2 + t, -d + p - t, p + t, 0, 4).edges("|Z").fillet(3.0)
for a in (-1, 1):
    # 0.35 mm ribs: they press, not the whole wall; easy to file down if the estimate is too small
    for y0, y1, yy in ((p - 7.5, p + t, 1), (-d + p - t, -d + p + 7.5, -1)):      # four corner legs: the air slots in the middle of the cover's sides stay free
        leg = box(-w/2 - t, w/2 + t, -d + p - t, p + t, -(h - 1.0), .5).edges("|Z").fillet(3.0).cut(box(-w/2, w/2, -d + p, p, -h, 1)).intersect(box(*sorted((a * (w/2 + t), a * (w/2 - 6.5))), y0, y1, -h, 1))
        rib = box(*sorted((a * (w/2 + .5), a * (w/2 - .35))), (y0 + y1)/2 - .6 - yy, (y0 + y1)/2 + .6 - yy, -(h - 2.5), .5)
        holder = holder.union(leg).union(rib)
holder = holder.cut(box(-9, 9, -d + p + 7, -8, -1, 5).edges("|Z").fillet(2))       # window in the top: less weight, screws/vents stay visible
holder = holder.union(cq.Workplane("XY").polyline([(-15, 1), (15, 1), (7.8, RE + R), (-7.8, RE + R)]).close().extrude(4))
for k in (-1, 0, 1):
    x = k * (g.finger + g.gap); ft = g.finger - (.0 if k else .0)
    f = cq.Workplane("YZ").polyline([(RE - R, 1), (RE - R, HH), (RE - R + 1.4, HH - R + 1.4), (RE, HH - R), (RE + R - 1.4, HH - R + 1.4), (RE + R, HH), (RE + R, 1)]).close().extrude(ft).translate((x - ft / 2, 0, 0))
    holder = holder.union(f)
holder = holder.cut(cq.Workplane("YZ").circle(1.65).extrude(40).translate((-20, RE, HH)))
holder = holder.union(box(-14, 14, -d + p - t - 6, -d + p - t + 1, 0, 4).edges("|Z and <Y").fillet(2)).cut(box(-11, 11, -d + p - t - 3.8, -d + p - t - .8, -1, 5))   # slot for a strap over the head
gauge = box(-w/2 - 2, w/2 + 2, -d + p - 2, p + 2, 0, 2.4).cut(box(-w/2, w/2, -d + p, p, -1, 4))
def worn(s, tilt=0):   # box from the construction frame into the holder's frame, hanging on the hinge; tilt in degrees
    s = cq.Workplane(obj=s.val().translate(cq.Vector(-HX, -HY, -HZ)).mirror('XZ')).rotate((0, 0, 0), (1, 0, 0), -90).rotate((0, 0, 0), (0, 1, 0), 180)
    return s.rotate((0, 0, 0), (1, 0, 0), tilt).translate((0, RE, HH))
def real(s): return cq.Workplane(obj=s.val().mirror("XZ"))
if __name__ == "__main__":
    # the lid and the holder are turned over for printing: flat side down
    import os; os.makedirs("out", exist_ok=True)
    for n, s, r in (("base", base, None), ("lid", lid, 180), ("holder", holder, 180), ("holder_gauge", gauge, None)):
        s = real(s) if n in ('base', 'lid') else s; k = len(s.solids().vals()); q = s.rotate((0, 0, 0), (1, 0, 0), r) if r else s; b = q.val().BoundingBox(); q = q.translate((-b.xmin, -b.ymin, -b.zmin)); print("%-10s %5.1f x %5.1f x %5.1f mm, %d body, valid %s, %.1f cm3" % (n, b.xlen, b.ylen, b.zlen, k, s.val().isValid(), s.val().Volume() / 1000))
        cq.exporters.export(q, f"out/{n}.stl", tolerance=.03, angularTolerance=.15); cq.exporters.export(q, f"out/{n}.step"); cq.exporters.export(s, f"ref/place_{n}.stl", tolerance=.03, angularTolerance=.15)
