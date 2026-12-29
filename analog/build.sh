#!/bin/bash
# build.sh [OUT] : ana for the board (aarch64, static), built on a PC with the Android NDK. NDK=/path/to/ndk
cd "$(dirname "$0")"; N=$(ls -d "${NDK:?set NDK to the folder of the Android NDK}"/toolchains/llvm/prebuilt/*/bin | head -1)
"$N"/aarch64-linux-android34-clang++ -std=c++20 -static -O3 -mcpu=cortex-a55 -ffast-math -Wall -Wno-unknown-pragmas -I../rx -I../rx/avatar ana.cpp -o "${1:-ana}"
