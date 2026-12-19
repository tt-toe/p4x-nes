#!/bin/sh
# Host unit tests of the front end (README, "Host unit tests"). Run from the repository root.
set -e
mkdir -p tests/build/lzma
LZMA_DEFS="-DZ7_PPMD_SUPPORT -DZ7_EXTRACT_ONLY -DZ7_CRC_NUM_TABLES=1"
for f in components/lzma_sdk/src/*.c; do
    gcc -O2 $LZMA_DEFS -c "$f" -o "tests/build/lzma/$(basename "$f" .c).o"
done
g++ -std=c++17 -Wall -Wextra -Werror -DHOST_UNIT_TEST $LZMA_DEFS -Imain -Icomponents/lzma_sdk/src \
    tests/test_host.cpp \
    main/hw/faces_gb.cpp \
    main/hw/usb_gamepad.cpp \
    main/emu/nes_scaler.cpp \
    main/emu/nes_dip.cpp \
    main/emu/nes_files.cpp \
    main/emu/rom_archive.cpp \
    main/ui/rom_browser.cpp \
    main/ui/virtual_pad.cpp \
    tests/build/lzma/*.o \
    -o tests/build/test_host
./tests/build/test_host
