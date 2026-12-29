#!/bin/bash
# build.sh NAME : NAME.c -> NAME.bin for 0x19f800
# cortex-m4: [C] the firmware is Thumb-2 code with FPU. The exact core is not known; the M4's instructions work [M]
# -fno-toplevel-reorder keeps entry() where the file has it; chip.ld puts it first
# chip7.bin lies in the repository: with other options it changes without a change in chip7.c
arm-none-eabi-gcc -mcpu=cortex-m4 -mthumb -O2 -ffreestanding -nostdlib -fno-toplevel-reorder -Wall -T chip.ld -o $1.elf $1.c && arm-none-eabi-objcopy -O binary $1.elf $1.bin && ls -l $1.bin
