#!/bin/bash
# stepstart.sh : chipreset.sh in single steps with pauses, every step and the kernel log go to the caller (PC). Finds the step at which the board dies. Starts no receiver.
say() { echo "$(date +%T.%N | cut -c1-12) $(cat /sys/class/thermal/thermal_zone0/temp) $*"; }
(dmesg -w | grep -v audit | sed 's/^/   K /') & k=$!; trap 'pkill -P $k; kill $k' EXIT   # with its children, or dmesg stays forever
W=/root/wifireset/wifireset.ko; for f in /sys/devices/system/cpu/cpufreq/policy*/scaling_max_freq; do echo ${CLK:-1200000} > $f; done; modprobe cfg80211; echo 0 > /proc/sys/kernel/panic_on_oops; say "limits set, md5 $(md5sum /root/aic/aic8800/aic8800_fdrv/aic8800_fdrv.ko | cut -c1-8)"; sleep 2
say "chip off"; insmod $W on=0 2>/dev/null; sleep 3; say "off"; grep -q ^aic8800_fdrv /proc/modules && { say rmmod; timeout 15 rmmod aic8800_fdrv; }
say "chip on"; insmod $W on=1 2>/dev/null; sleep 4; say "on: $(lsusb | grep a69c)"; say "driver"; insmod /root/aic/aic8800/aic8800_fdrv/aic8800_fdrv.ko; sleep 4; say "driver loaded: $(ls /sys/class/net | paste -sd' ')"
nmcli dev set wlan0 managed no; sleep 1; say "channel"; /root/ch.sh 5820 HT40+; sleep 2; say "end: $(iw dev wlan0 info | grep -E 'type|channel' | paste -sd' ')"
