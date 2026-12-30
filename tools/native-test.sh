#!/bin/bash
set -eu
cd "$(dirname "$0")/.."
arch=${1:-x86_64}
. "${AIROS_SDK:-/data1/airos/sdk}/$arch/env.sh"
headers=$SYSROOT/boot/system/develop/headers
mkdir -p "build/$arch"
"${CROSS}g++" --sysroot="$SYSROOT" -specs="$UNWIND_SPECS" -std=c++17 -Wno-multichar \
  -I"$headers/private/bluetooth" -Isrc tests/Native.cpp src/ble/Passkey.cpp src/ble/Bond.cpp \
  -lbe -lbluetooth -lnetwork -llocalestub -pthread -o "build/$arch/Native"
