#!/usr/bin/env python3
"""draw.py : draws the pictures of the boot screen into avatar/. Needs ImageMagick; uses the menu's font."""
import subprocess, pathlib
H = pathlib.Path(__file__).resolve().parent; O = H / "avatar"; F = str(H.parent / "view/fonts/Exo2-Italic.ttf")
def m(*a): subprocess.run(["magick", *map(str, a)], check=True)
# badge as in the flight display: white, leaning, with a cut-out A; the name below
def text(t, size, color, stroke): return ["(", "-background", "none", "-font", F, "-pointsize", size, "-fill", color, "-stroke", color, "-strokewidth", stroke, f"label:{t}", "-trim", "+repage", ")"]
# all sizes by eye [G]. Transparent, so that it fits any background
m("-size", "900x420", "xc:none", "-fill", "white", "-draw", "polygon 350,10 610,10 550,230 290,230", *text("A", 190, "black", 13), "-gravity", "North", "-geometry", "+0+52", "-composite",
  *text("AVATAR-SBC-VRX", 76, "white", 2), "-gravity", "North", "-geometry", "+0+300", "-composite", "-define", "png:color-type=6", "-strip", O / "logo.png")
for i in range(5):                                     # the signal bars, same lean
    # the bars' lean is that of the badge: 60 sideways on 220
    h = 22 + i * 14; w = 20; s = round(h * 60 / 220); W = w + s
    for n, c in ("on", "#ffcc00"), ("off", "#3a3d40"):
        m("-size", f"{W}x{h}", "xc:none", "-fill", c, "-draw", f"polygon {s},0 {W-1},0 {w-1},{h-1} 0,{h-1}", "-define", "png:color-type=6", "-strip", O / f"{n}{i}.png")
