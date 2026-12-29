#!/bin/bash
# build.sh : the screen program, built on the board. Needs: gcc pkg-config libcedarc-dev libdrm-dev libcairo2-dev libfreetype-dev
# -rdynamic: the vendor's libraries must find our cdc_malloc before their own (see view.c). TINA_LINUX_SUPPORT=1: [G] picks the layout of the vendor's
# structures; tested that way, how the library itself was built is not known
cd "$(dirname "$0")" && gcc -O2 -g -rdynamic -DTINA_LINUX_SUPPORT=1 $(pkg-config --cflags cairo freetype2 libdrm) view.c menu.c -o view -lvdecoder -lMemAdapter -lVE -lvideoengine -lpthread -lm $(pkg-config --libs cairo freetype2 libdrm) && gcc -O2 joystick.c -o joystick -lm && echo built
