#!/bin/sh
set -e
cd "$(dirname "$0")"
CF="-m32 -O1 -ffreestanding -fno-pic -fno-stack-protector -fno-builtin -nostdlib -static -Wall -Wno-unused-function"
gcc $CF -o avoracle rt.c win32.c loader.c -Wl,-Ttext-segment=0x08048000
