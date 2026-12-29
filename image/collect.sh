#!/bin/bash
# collect.sh > FILES.tar : on a board where the receiver runs, the files an image needs. No IDs, settings, recordings or logs.
# a list of names and not whole folders: what is not named cannot slip into a public image
cd / && exec tar c --owner=0 --group=0 root/{rx,vrx.sh,stepstart.sh,ch.sh,start7.py,chip.py,chip7.bin,tables.bin} root/hw/{view,joystick} root/vrx/{fonts,osd} root/analog/{ana,vcodec,achip.bin,chan.sh,aic8800_fdrv.ko} root/wifireset/wifireset.ko root/aic/aic8800/aic8800_fdrv/aic8800_fdrv.ko
