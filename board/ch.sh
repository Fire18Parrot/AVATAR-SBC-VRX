#!/bin/bash
# ch.sh MHz [HT40+|HT40-] : monitor mode, receive only. "5820 HT40+" = 40 MHz wide around 5830
# down, monitor, up: the driver takes a new type only while the interface is down. [M] The first try after loading the driver can fail; callers check
# the result (type AND channel) and call again
ip link set wlan0 down; iw dev wlan0 set type monitor; ip link set wlan0 up; iw dev wlan0 set freq $1 $2 || exit 1; iw dev wlan0 info | grep channel
