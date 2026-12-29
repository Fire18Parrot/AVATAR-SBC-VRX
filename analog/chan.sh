#!/bin/bash
# chan.sh MHz : radio chip off and on, tuned to any 5 GHz frequency, with the receive-only analog program in it. Uses its own copy of the driver (parameter avmhz). About 8 s. Nobody may have /dev/aicraw open.
exec >> /dev/shm/step.log 2>&1; echo "$(date +%T) analog $1 MHz"; W=/root/wifireset/wifireset.ko
for f in /sys/devices/system/cpu/cpufreq/policy*/scaling_max_freq; do echo ${CLK:-1200000} > $f; done; modprobe cfg80211; echo 0 > /proc/sys/kernel/panic_on_oops
insmod $W on=0 2>/dev/null; for i in {1..20}; do lsusb | grep -q a69c || break; sleep .2; done; sleep .5; grep -q ^aic8800_fdrv /proc/modules && timeout 15 rmmod aic8800_fdrv
insmod $W on=1 2>/dev/null; for i in {1..40}; do lsusb | grep -q a69c:8d81 && break; sleep .2; done; sleep 1
insmod /root/analog/aic8800_fdrv.ko avmhz=$1 || exit 1; for i in {1..20}; do [ -d /sys/class/net/wlan0 ] && break; sleep .2; done; nmcli dev set wlan0 managed no; sleep .5
for i in {1..8}; do /root/ch.sh $1; iw dev wlan0 info | grep -q "type monitor" && iw dev wlan0 info | grep -q "($1 MHz)" && break; sleep 1; done
iw dev wlan0 info | grep -q "($1 MHz)" || exit 2; python3 -c 'exec(open("/root/chip.py").read()); load("/root/analog/achip.bin"); w32(0x40330800,0x10000002); time.sleep(.02); start(60,3)'
