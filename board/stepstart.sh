#!/bin/bash
# stepstart.sh : chipreset.sh in single steps with pauses, every step and the kernel log go to the caller (PC). Finds the step at which the board dies. Starts no receiver.
# The pauses are guesses, much longer than needed. [M] The fast version of this killed the board twice within one evening, this one went through every
# time we counted (3 of 3). Why is open (current peak or driver), so it has not been made faster
say() { echo "$(date +%T.%N | cut -c1-12) $(cat /sys/class/thermal/thermal_zone0/temp) $*"; }
(dmesg -w | grep -v audit | sed 's/^/   K /') & k=$!; trap 'pkill -P $k; kill $k' EXIT   # with its children, or dmesg stays forever
# 1.2 GHz: [G] the deaths came at full clock, but the notes of one of them say 1.2 GHz. panic_on_oops=0: a fault in the Wi-Fi driver must not restart
# the whole board (Radxa's default does)
case ${AVMHZ:-5839} in 5735) F=5715;; 5770) F=5750;; 5805) F=5785;; 5839) F=5820;; 5695) F=5675;; 5700) F=5680;; 5745) F=5725;; 5878) F=5860;; *) say "unknown channel $AVMHZ"; exit 2;; esac
D=/root/aic/aic8800/aic8800_fdrv/aic8800_fdrv.ko; [ $F = 5820 ] || D="/root/analog/aic8800_fdrv.ko avmhz=$F avmhz2=$((F + 20))"
W=/root/wifireset/wifireset.ko; for f in /sys/devices/system/cpu/cpufreq/policy*/scaling_max_freq; do echo ${CLK:-1200000} > $f; done; modprobe cfg80211; echo 0 > /proc/sys/kernel/panic_on_oops; say "limits set, channel ${AVMHZ:-5839}, md5 $(md5sum ${D%% *} | cut -c1-8)"; sleep 2
# wifireset.ko cuts the chip's power. It "fails" to load on purpose, hence 2>/dev/null
# off first, driver out afterwards: then the driver has nothing left to wait for [G]. [M] it once waited for ever, hence the timeout
say "chip off"; insmod $W on=0 2>/dev/null; sleep 3; say "off"; grep -q ^aic8800_fdrv /proc/modules && { say rmmod; timeout 15 rmmod aic8800_fdrv; }
# a69c = AIC's USB number
say "chip on"; insmod $W on=1 2>/dev/null; sleep 4; say "on: $(lsusb | grep a69c)"; say "driver"; insmod $D; sleep 4; say "driver loaded: $(ls /sys/class/net | paste -sd' ')"
# AVMHZ = channel of the video. The chip is tuned to the middle of a 40 MHz channel, named after its lower half F: 10 MHz above F. 5839 keeps the first
# driver; the others are no Wi-Fi channels and need the copy with parameters (analog/driver.sh). Same table: rx/avatar/chanplan.h
# or NetworkManager may take the interface out of monitor mode [G]
nmcli dev set wlan0 managed no; sleep 1; say "channel"; for i in {1..4}; do /root/ch.sh $F HT40+; sleep 2; T=$(iw dev wlan0 info | grep -E 'type|channel' | paste -sd' '); say "end: $T"
  # the exit code tells rx whether it may send
  [[ $T == *"type monitor"*"($F MHz), width: 40 MHz, center1: $((F + 10)) MHz"* ]] && exit 0; done; exit 1
