#!/usr/bin/env bash
# Rebuild the five actual clients. Works offline and never opens a board session.
set -euo pipefail
: "${BOARD:?}" "${RUNTIME:?}"
src=$(cd "$(dirname "$0")" && pwd)
out=$1
mkdir "$out"
out=$(cd "$out" && pwd)
# Independent local script bundles for two separate board sessions.
new_dir() {
    python3 -c 'import secrets; print("/tmp/p42_" + secrets.token_hex(5))'
}
remote=${2:-$(new_dir)}
entry_dir=${3:-$(new_dir)}
[[ $remote != "$entry_dir" ]] || { echo "Use separate fresh paths" >&2; exit 1; }
export ARCH=aarch64 HW=raspi5 ARCH_VER=v8 ewokos="$BOARD/sdk"
export PATH="$BOARD/cross:$PATH" C_INCLUDE_PATH="$BOARD/include"
python3 -B "$src/prepare.py" "$out/main"
python3 -B "$src/batch.py" "$out/main" "$remote"
python3 -B "$src/entry/build.py" "$out/entry" "$entry_dir"

for name in main AT1 BT1 AV1 entry; do
    dest="$out/$name"
    if [[ $name != entry ]]; then
        if [[ $name != main ]]; then
            mkdir "$dest"
            cp "$out"/main/{client.h,plan.h,delay.h} "$dest"
        fi
        cp "$src"/{run.c,observe.h} "$dest"
        if [[ $name != main ]]; then
            (cd "$dest" && patch -s -p1 < "$src/pilots/$name.diff")
        fi
    fi
    make -B -C "$dest" -f "$src/../../p41/board/Makefile" SRC="$dest" run
    aarch64-none-elf-objdump -d "$dest/run" > "$dest/linked.asm"
done
python3 -B "$src/linked.py" "$out"
