#!/bin/bash
# ch.sh MHz [HT40+|HT40-] : monitor mode, receive only. "5820 HT40+" = 40 MHz wide around 5830
ip link set wlan0 down; iw dev wlan0 set type monitor; ip link set wlan0 up; iw dev wlan0 set freq $1 $2 || exit 1; iw dev wlan0 info | grep channel
