#!/usr/bin/env bash
# Rebuild both native objects in a new directory. Do not install them.
set -euo pipefail
: "${BOARD:?absolute path to the staged P2.5 board kit}"
out=$1
here=$(cd "$(dirname "$0")" && pwd)
sdk="$BOARD/sdk"
libs="$sdk/hardwares/raspi5/system/libs"
python3 -B "$here/stage.py" "$sdk" "$out"
for name in g2dd v3d_g2d; do
    "$BOARD/cross/aarch64-none-elf-gcc" -include unistd.h -Wall -Wextra -Werror \
        -Wno-unused-parameter -march=armv8-a -mno-outline-atomics -fPIC -std=c99 \
        -D__ewokos__=1 -DARCH_BOOST -O2 -I"$BOARD/include" \
        -I"$sdk/system/build_aarch64/raspi5/include" -I"$libs/bsp/include" \
        -I"$libs/arch_bcm2712/include" -I"$libs/videocore/src" -I"$libs/videocore/include" \
        -I"$sdk/system/platform/aarch64/include/aarch64" -I"$sdk/system/gui/libs/graph/include" \
        -c "$out/$name.c" -o "$out/$name.o"
done
"$BOARD/cross/aarch64-none-elf-ld" -r "$out/g2dd.o" "$out/v3d_g2d.o" -o "$out/p42.o"
"$BOARD/cross/aarch64-none-elf-objdump" -d "$out/p42.o" > "$out/driver.asm"
grep -q '<p42_current>:' "$out/driver.asm"
grep -q '<v3d_g2d_run_csd>:' "$out/driver.asm"
# Host-only test, with the actual CSD body and scripted boundaries.
"${CC:-cc}" -std=c11 -O1 -Wall -Wextra -Werror -Wno-unused-parameter -pthread \
    -fsanitize=address,undefined -fno-omit-frame-pointer -I"$out" \
    "$here/fixture.c" -o "$out/fixture"
"$out/fixture" > "$out/fixture.log"
python3 -B "$here/decode.py" --fixture "$out/fixture.log"
