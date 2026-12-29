#!/bin/bash
# preview.sh BACKGROUND.png OUTDIR : draws every page of the menu on a PC, with made-up values. Needs cairo and freetype.
# -w: warnings are looked at when the real program is built
cd "$(dirname "$0")" && t=$(mktemp -d) && trap 'rm -r "$t"' EXIT && gcc -O2 -w menutest.c menu.c -o "$t/m" $(pkg-config --cflags --libs cairo freetype2) -lm && "$t/m" "$1" "$2"
