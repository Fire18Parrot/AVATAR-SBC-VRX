# Turns Radxa's STEP file of the board into a list of boxes for check.py, in the frame of case.py. The files themselves are Radxa's and are not in this
# repository.
import cadquery as cq, sys, pickle
# the board itself: the one part thinner than 2 mm and longer than 50
f, n = sys.argv[1:3]; s = cq.importers.importStep(f); sol = s.solids().vals(); B = [o.BoundingBox() for o in sol]; p = [b for b in B if b.zlen < 2 and b.ylen > 50][0]
t = lambda b: (b.ymin - p.ymin, b.ymax - p.ymin, b.xmin - p.xmin, b.xmax - p.xmin, b.zmin - p.zmax, b.zmax - p.zmax)
# every part as its surrounding box: coarse, but on the safe side for collisions
pickle.dump([t(b) for b in B], open(f"ref/{n}.pkl", "wb"))
c = cq.Compound.makeCompound(sol); c = c.translate(cq.Vector(-p.xmin, -p.ymin, -p.zmax)); c = c.mirror("XY") if 0 else c
c.exportStl(f"ref/{n}.stl", .08, .4)
