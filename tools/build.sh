#!/bin/bash
set -eu
cd "$(dirname "$0")/.."
arch=${1:-x86_64}
. "${AIROS_SDK:-/data1/airos/sdk}/$arch/env.sh"
out=$PWD/build/$arch
mkdir -p "$out"
headers=$SYSROOT/boot/system/develop/headers
export CXX="${CROSS}g++"
make -j6 BUILD="$out" HEADERS="$headers" FLAGS="--sysroot=$SYSROOT -specs=$UNWIND_SPECS" \
  RC="$TOOLS/rc/rc" XRES="$TOOLS/xres" STRIP="${CROSS}strip" MIMESET=true
