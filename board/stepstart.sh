#!/bin/bash
# stepstart.sh : chipreset.sh in single steps with pauses, every step and the kernel log go to the caller (PC). Finds the step at which the board dies. Starts no receiver.
# The pauses are guesses, much longer than needed. [M] The fast version of this killed the board twice within one evening, this one went through every
# time we counted (3 of 3). Why is open (current peak or driver), so it has not been made faster
say() { echo "$(date +%T.%N | cut -c1-12) $(cat /sys/class/thermal/thermal_zone0/temp) $*"; }
(dmesg -w | grep -v audit | sed 's/^/   K /') & k=$!; trap 'pkill -P $k; kill $k' EXIT   # with its children, or dmesg stays forever
# 1.2 GHz: [G] the deaths came at full clock, but the notes of one of them say 1.2 GHz. panic_on_oops=0: a fault in the Wi-Fi driver must not restart
# the whole board (Radxa's default does)
W=/root/wifireset/wifireset.ko; for f in /sys/devices/system/cpu/cpufreq/policy*/scaling_max_freq; do echo ${CLK:-1200000} > $f; done; modprobe cfg80211; echo 0 > /proc/sys/kernel/panic_on_oops; say "limits set, md5 $(md5sum /root/aic/aic8800/aic8800_fdrv/aic8800_fdrv.ko | cut -c1-8)"; sleep 2
# wifireset.ko cuts the chip's power. It "fails" to load on purpose, hence 2>/dev/null
# off first, driver out afterwards: then the driver has nothing left to wait for [G]. [M] it once waited for ever, hence the timeout
say "chip off"; insmod $W on=0 2>/dev/null; sleep 3; say "off"; grep -q ^aic8800_fdrv /proc/modules && { say rmmod; timeout 15 rmmod aic8800_fdrv; }
# a69c = AIC's USB number
say "chip on"; insmod $W on=1 2>/dev/null; sleep 4; say "on: $(lsusb | grep a69c)"; say "driver"; insmod /root/aic/aic8800/aic8800_fdrv/aic8800_fdrv.ko; sleep 4; say "driver loaded: $(ls /sys/class/net | paste -sd' ')"
# or NetworkManager may take the interface out of monitor mode [G]
nmcli dev set wlan0 managed no; sleep 1; say "channel"; /root/ch.sh 5820 HT40+; sleep 2; say "end: $(iw dev wlan0 info | grep -E 'type|channel' | paste -sd' ')"
