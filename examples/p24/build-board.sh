#!/usr/bin/env bash
set -euo pipefail
src=$(cd "$(dirname "$0")" && pwd)
out=${1:-build-p24-board}
runtime=$(cd "${2:-build-p24-sdk}" && pwd)
bash "$src/../p2/build-board.sh" "$out" --sdk-only
out=$(cd "$out" && pwd)
export ewokos="$out/sdk" ARCH=aarch64 HW=raspi5 ARCH_VER=v8
export PATH="$out/cross:$PATH" C_INCLUDE_PATH="$out/include"
make -C "$out" -f "$src/Makefile" -j6 SRC="$src" RUNTIME="$runtime" "${3:-all}"
