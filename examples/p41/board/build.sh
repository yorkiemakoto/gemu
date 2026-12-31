#!/usr/bin/env bash
# Reuse the staged P2.5 client objects in BOARD. All output goes to the fixtures directory.
set -eu
: "${BOARD:?}" "${RUNTIME:?}"
src=$(cd "$(dirname "$0")" && pwd)
client=$src
if [[ ${2:-} == --interval ]]; then client="$src/interval"; fi
export ARCH=aarch64 HW=raspi5 ARCH_VER=v8 ewokos="$BOARD/sdk"
export PATH="$BOARD/cross:$PATH" C_INCLUDE_PATH="$BOARD/include"
make -B -C "$1" -f "$src/Makefile" SRC="$client" run
