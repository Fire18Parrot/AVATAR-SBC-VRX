#!/bin/bash
# build.sh NAME : NAME.c -> NAME.bin for 0x19f800
arm-none-eabi-gcc -mcpu=cortex-m4 -mthumb -O2 -ffreestanding -nostdlib -fno-toplevel-reorder -Wall -T chip.ld -o $1.elf $1.c && arm-none-eabi-objcopy -O binary $1.elf $1.bin && ls -l $1.bin
