#!/bin/sh
# Needs arm-none-eabi-gcc. Produces demo/banana.nds.
set -e
cd "$(dirname "$0")"
F="-O2 -ffreestanding -nostdlib -mthumb-interwork -Wall"
arm-none-eabi-gcc $F -mcpu=arm946e-s -marm -Wl,-T,link.ld,--defsym,LOADADDR_BASE=0x02000000,--defsym,STACK=0x03002F00 crt.s arm9.c -lgcc -o arm9.elf
arm-none-eabi-gcc $F -mcpu=arm7tdmi -marm -Wl,-T,link.ld,--defsym,LOADADDR_BASE=0x037F8000,--defsym,STACK=0x0380FD80 crt.s arm7.c -lgcc -o arm7.elf
arm-none-eabi-objcopy -O binary arm9.elf arm9.bin
arm-none-eabi-objcopy -O binary arm7.elf arm7.bin
python3 mknds.py arm9.bin arm7.bin banana.nds
rm arm9.elf arm7.elf arm9.bin arm7.bin
