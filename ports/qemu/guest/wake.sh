#!/usr/bin/env bash
# Clone a completed native-v5 export. The source image and SDK stay read-only.
set -euo pipefail
guest=$(cd "$(dirname "$0")" && pwd)
base=$(cd "${1:?pass the generated native-v5 directory with src}" && pwd)
work=${2:-build-p4-qemu/wake}
test -f "$base/src/kernel/kernel/src/proc.c"
test -f "$base/../tools/pair.gpd"
mkdir "$work"
cd "$work"
export TMPDIR="$PWD/tmp" CCACHE_DISABLE=1 CLANG_MODULE_CACHE_PATH="$PWD/tmp/modules"
export PATH="$PWD/bin:/opt/homebrew/opt/e2fsprogs/sbin:/opt/homebrew/opt/e2fsprogs/bin:/opt/homebrew/bin:$PATH"
mkdir bin headers kernel-headers tmp tools wake-v5
cp "$guest"/{guest.mk,p35pair.c,p35kuda.c,wake.patch} tools/
cp "$base/../tools/pair.gpd" tools/
cp -Rp "$base/src" wake-v5/src
cross=$(dirname "$(command -v aarch64-elf-gcc)")
for f in "$cross"/aarch64-elf-*; do
    ln -s "$f" "bin/aarch64-none-elf-${f##*aarch64-elf-}"
done
ln -s "$(aarch64-elf-gcc -print-file-name=include)/stdint-gcc.h" headers/stdint.h
ln -s ../wake-v5/src/kernel/lib/include/kprintf.h kernel-headers/stdio.h
export C_INCLUDE_PATH="$PWD/headers" CPLUS_INCLUDE_PATH="$PWD/headers"
cd wake-v5
export ewokos="$PWD/src"
mkdir logs obj kernel system
trap 'echo "Inspect $PWD/logs" >&2' ERR
(cd src && patch -f -p1 < ../../tools/wake.patch) >logs/patch.log
C_INCLUDE_PATH="$C_INCLUDE_PATH:$PWD/../kernel-headers" make -C src/porting.qemu/kernel \
    -j "${JOBS:-6}" CCACHE= ARCH=aarch64 QEMU_MEM=2048 >logs/kernel.log 2>&1
make -C src -f ../../tools/guest.mk -j "${JOBS:-6}" CCACHE= all >logs/guest.log 2>&1
make -C src/porting.qemu/system CCACHE= ARCH=aarch64 FS=ext3 sd >logs/disk.log 2>&1
cp src/porting.qemu/kernel/kernel8.{elf,img} kernel/
cp src/porting.qemu/system/root_aarch64.img system/
chmod a-w kernel/* system/*
disk=system/root_aarch64.img
for name in /bin/p35pair /bin/p35kuda /drivers/virt/g2dd /lib/kuda/ops.v3d /lib/kuda/pair.gpd; do
    debugfs -R "cat $name" "$disk" 2>>logs/disk.log | cmp - "src/porting.qemu/system/build_aarch64$name"
    if [[ $name != /drivers/virt/g2dd ]]; then
        cmp "$base/src/porting.qemu/system/build_aarch64$name" "src/porting.qemu/system/build_aarch64$name"
    fi
done
aarch64-elf-nm -S kernel/kernel8.elf | grep ' p4_log$' >symbols
aarch64-elf-nm -S src/porting.qemu/system/build_aarch64/drivers/virt/g2dd | grep ' _csd_irq_seq$' >>symbols
shasum -a 256 kernel/kernel8.{elf,img} "$disk" symbols ../tools/wake.patch >SHA256SUMS
cat symbols SHA256SUMS
