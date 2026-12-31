#!/usr/bin/env bash
# Build a standalone client against the SDK matching the tested g2dd ABI.
set -euo pipefail
: "${EWOKOS:?set EWOKOS to the EwokOS Git checkout}"
src=$(cd "$(dirname "$0")" && pwd)
out=${1:-build-board}
mkdir -p "$out"
out=$(cd "$out" && pwd)
rev=eaf3e9feac1b2521d320e4f9edb3dc04fc890a9b
hw=$(git -C "$EWOKOS" rev-parse "$rev:hardwares")
export ewokos="$out/sdk" ARCH=aarch64 HW=raspi5 ARCH_VER=v8
if [[ ! -f "$out/.ready" ]]; then
  mkdir -p "$ewokos/hardwares" "$out/cross" "$out/include"
  git -C "$EWOKOS" archive "$rev" kernel system tools | tar -xf - -C "$ewokos"
  git -C "${HARDWARES:-$EWOKOS/hardwares}" archive "$hw" raspi5 | tar -xf - -C "$ewokos/hardwares"
  for t in gcc ld ar as objdump; do
    ln -sf "$(command -v aarch64-elf-$t)" "$out/cross/aarch64-none-elf-$t"
  done
  ln -sf "$(aarch64-elf-gcc -print-file-name=include)/stdint-gcc.h" "$out/include/stdint.h"
fi
export PATH="$out/cross:$PATH" C_INCLUDE_PATH="$out/include"
if [[ ! -f "$out/.ready" ]]; then
  make -C "$ewokos/hardwares/raspi5/system" kernel_heads ewok_heads
  for d in system/basic/libc system/basic/libs/openlibm system/basic/libs/tinyjson \
           system/network/libs/socket system/gui/libs/g2dclient; do
    make -C "$ewokos/$d" -j6
  done
  touch "$out/.ready"
fi
if [[ ${2:-} == --sdk-only ]]; then exit 0; fi
cp "${2:-$src/capture.c}" "$out/capture.c"
cp "$src/segment.h" "$src/g2d_trace.h" "$src/Makefile" "$out/"
make -C "$out" capture
