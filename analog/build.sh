#!/bin/bash
# build.sh [OUT] : ana for the board (aarch64, static), built on a PC with the Android NDK. NDK=/path/to/ndk
cd "$(dirname "$0")"; N=$(ls -d "${NDK:?set NDK to the folder of the Android NDK}"/toolchains/llvm/prebuilt/*/bin | head -1)
# -ffast-math: [M] with it complex products lose their NaN checks, one of the gains in the Avatar decoder (rx/decoder.h). -mcpu=cortex-a55: code that
# runs on all eight cores. The program sits on the two A76 (board/vrx.sh); a build for those was not compared
"$N"/aarch64-linux-android34-clang++ -std=c++20 -static -O3 -mcpu=cortex-a55 -ffast-math -Wall -Wno-unknown-pragmas -I../rx -I../rx/avatar ana.cpp -o "${1:-ana}"
