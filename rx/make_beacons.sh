#!/bin/bash
# make_beacons.sh GOGGLES_ID VTX_ID OUT : the calls for your own pair (8 hex digits each), on channel 5839 MHz: 150 searching, 138 connected (the last 32 repeat). Runs on a PC.
[ $# = 3 ] || { sed -n 2p "$0"; exit 2; }; cd "$(dirname "$0")"; o=$(realpath -m "$3"); t=$(mktemp -d); trap 'rm -r "$t"' EXIT
g++ -std=c++20 -O2 -w -Iavatar make_beacons.cpp avatar/beacongen.cpp -o "$t/mk" -lpthread && "$t/mk" 5839 11.5e6 "$1" "$2" search 0 150 2 "$t/a" && "$t/mk" 5839 11.5e6 "$1" "$2" connected 150 138 2 "$t/b" && cat "$t/a" "$t/b" > "$o" && ls -l "$o"
