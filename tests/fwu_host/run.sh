#!/bin/sh
# Builds and runs the firmware update host tests (C unit tests for receiver and
# bootloader installer + PC tool tests
# incl. end-to-end against the device simulator). Run inside WSL/Linux:
#   sh tests/fwu_host/run.sh
set -e
cd "$(dirname "$0")"
SRC=../../apps/metering_demo/src
BL=../../apps/metering_demo/bootloader
mkdir -p build
CFLAGS="-std=c99 -Wall -Wextra -Werror -g -I$SRC -I$BL -I."
gcc $CFLAGS -o build/test_fwu test_fwu.c fake_flash.c $SRC/fwu_proto.c $SRC/fwu_sha256.c
gcc $CFLAGS -o build/fwu_sim fwu_sim.c fake_flash.c $BL/bl_install.c $SRC/fwu_proto.c $SRC/fwu_sha256.c
gcc $CFLAGS -o build/test_bl test_bl.c fake_flash.c $BL/bl_install.c $SRC/fwu_proto.c $SRC/fwu_sha256.c
./build/test_fwu
./build/test_bl
python3 -m unittest -v test_fwupdate_tool test_mergehex 2>&1
