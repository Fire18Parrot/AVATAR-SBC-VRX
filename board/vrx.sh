#!/bin/bash
# vrx.sh [SECONDS] : the whole receiver: radio -> picture and menu. Starts again when something ends; carries out what the menu asks for (/dev/shm/avcmd).
exec 9> /dev/shm/vrx.lock; flock -n 9 || { echo 'vrx.sh is running already'; exit 1; }   # two at once hang the video engine
plymouth quit 2>/dev/null   # the boot screen gives the display free
systemctl stop kmsconvt@tty1.service 2>/dev/null; echo 0 > /sys/class/graphics/fbcon/cursor_blink 2>/dev/null; cd /dev/shm; rm -f avcmd; end=$((SECONDS + ${1:-100000000}))
stop() { pkill -x rx; pkill -x ana; for i in {1..30}; do pgrep -x view > /dev/null || break; sleep 0.1; done; pkill -x view; sleep 1; while pgrep -x 'stepstart.sh|chan.sh' > /dev/null; do sleep 0.5; done; }   # view ends by itself when rx is gone, and gives its memory back. Two chip starts at once could kill the board: wait for one that still runs
modprobe ledtrig-pattern 2>/dev/null; trap 'stop; echo heartbeat > /sys/class/leds/radxa:green:user/trigger; [ -n "$j" ] && kill $j; pkill -x joystick; exit' TERM INT
[ -f /root/vrx/joystick ] && { (while sleep 1; do [ -p /dev/shm/avkeys ] && /root/hw/joystick; done) > /dev/null 2>&1 9>&- & j=$!; }   # OSD joystick of a camera, after 'joystick learn'
for f in /sys/devices/system/cpu/cpufreq/policy*/scaling_max_freq; do echo ${CLK:-1200000} > $f; done   # the board died twice in a fast chip start at full clock (cause open)
n=0; while ((SECONDS < end)); do t=$SECONDS   # rx puts the menu on the screen first, then starts the radio chip
  [ -f rx.log ] && mv rx.log rx.old.log; [ -f view.log ] && mv view.log view.old.log
  if grep -qs '^mode 1$' /root/vrx/conf; then CHIPSTART="/root/analog/chan.sh" VIEW="exec env ANALOG=1 taskset -c 0-5 /root/hw/view 5 >> /dev/shm/view.log 2>&1" taskset -c 6,7 /root/analog/ana $((end - SECONDS)) > rx.log 2>&1 9>&- & p=$!    # analog video: set in the menu
  else CHIPSTART="/root/stepstart.sh > /dev/shm/step.log 2>&1" VIEW="exec /root/hw/view 5 >> /dev/shm/view.log 2>&1" /root/rx $((end - SECONDS)) /root/tables.bin ${LINK:-/root/vrx/link} 8 > rx.log 2>&1 9>&- & p=$!; fi
  while kill -0 $p 2>/dev/null; do sleep 0.5; [ -f avcmd ] || continue; c=$(cat avcmd); rm -f avcmd; case $c in restart) n=0; stop;; reboot) stop; systemctl reboot; exit;; off) stop; systemctl poweroff; exit;; esac; done
  wait $p; stop; sleep 1; ((SECONDS - t > 60)) && n=0; ((++n >= 5)) && sleep 20   # never give up, but do not hurry when it fails again and again
done
