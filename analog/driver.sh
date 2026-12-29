#!/bin/bash
# driver.sh : (on the board, after driver/patch_driver.sh) a second copy of the Wi-Fi driver for analog mode, with the parameter avmhz = any 5 GHz frequency. Result: /root/analog/aic8800_fdrv.ko
# (Do not make the 5 GHz channel list longer instead: with 39 entries the board crashed when the driver was loaded.)
# a copy, so that Avatar mode never runs with a changed driver
set -e; mkdir -p /root/analog; rm -rf /root/analog/drv; cp -a /root/aic/aic8800 /root/analog/drv; cd /root/analog/drv
python3 - <<'P'
# avmhz2, the second entry, is the upper half of a 40 MHz channel: Avatar mode on channels other than 5839 (board/stepstart.sh).
# avmhz replaces the first entry of the list and leaves its length alone. 5150 .. 5970: [G] the part of the 5 GHz range that this chip is likely to tune
p="aic8800_fdrv/rwnx_main.c"; s=open(p).read(); x="static int __init rwnx_mod_init(void)\n{\n"; assert s.count(x)==1
open(p,"w").write(s.replace(x,"static int avmhz, avmhz2;\nmodule_param(avmhz, int, 0444);\nmodule_param(avmhz2, int, 0444);\n"+x+"\tif (avmhz >= 5150 && avmhz <= 5970) rwnx_5ghz_channels[0].center_freq = avmhz;\n\tif (avmhz2 >= 5150 && avmhz2 <= 5970) rwnx_5ghz_channels[1].center_freq = avmhz2;\n"))
P
make -j6 -C /lib/modules/$(uname -r)/build M=$PWD > ../build.log 2>&1; cp aic8800_fdrv/aic8800_fdrv.ko /root/analog/; rm -rf /root/analog/drv
