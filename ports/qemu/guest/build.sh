#!/usr/bin/env bash
# Rebuild the P3.5 GUI, CPU control and strict IRQ guests from pinned sources.
set -euo pipefail
cd "$(dirname "$0")/../../.."
guest="$PWD/ports/qemu/guest"
capture="$PWD/examples/p2/pi.gemutrace"
work=${1:-build-p3-qemu/ewokos}
jobs=${JOBS:-6}
osrev=178b1911af6651810a220025f62b33b7297523a8
hwrev=1229431940b49153f078760d7c0d7958a06dd439
projrev=b3adf51aa4e58af81725299dcc07ff1f01dd1637

# Use only fresh exports. Existing trees, including user checkouts, are read-only.
mkdir -p "$(dirname "$work")"
mkdir "$work"
cd "$work"
work=$PWD
mkdir bin headers kernel-headers logs tmp tools
cp "$guest"/{guest.mk,p35pair.c,p35kuda.c} tools/
export TMPDIR="$work/tmp" CCACHE_DISABLE=1 CLANG_MODULE_CACHE_PATH="$work/tmp/modules"
export PATH="$work/bin:/opt/homebrew/opt/e2fsprogs/sbin:/opt/homebrew/opt/e2fsprogs/bin:/opt/homebrew/bin:$PATH"
unset ewokos
trap 'echo "Build failed. Inspect $work/logs and $work/*/logs." >&2' ERR

source_tree() {
    local name=$1 revision=$2 repo=$3
    if [[ -z $repo ]]; then
        repo="$work/$name.git"
        git init -q --bare "$repo" || return 1
        git -C "$repo" fetch --no-tags --depth=1 "https://github.com/MisaZhu/$name.git" \
            "$revision" || return 1
    fi
    git -C "$repo" cat-file -e "$revision^{commit}" || return 1
    (cd "$repo" && pwd)
}
os=$(source_tree ewokos "$osrev" "${EWOKOS_DIR:-}")
hw=$(source_tree ewokos.hardwares "$hwrev" "${HARDWARES_DIR:-}")
proj=$(source_tree ewokos.projects "$projrev" "${PROJECTS_DIR:-}")
[[ $(git -C "$os" rev-parse "$osrev:hardwares") == "$hwrev" ]]
[[ $(git -C "$os" rev-parse "$osrev:projects") == "$projrev" ]]
cross=$(dirname "$(command -v aarch64-elf-gcc)")
for f in "$cross"/aarch64-elf-*; do
    ln -s "$f" "bin/aarch64-none-elf-${f##*aarch64-elf-}"
done
ln -s "$(aarch64-elf-gcc -print-file-name=include)/stdint-gcc.h" headers/stdint.h
ln -s ../gui/src/kernel/lib/include/kprintf.h kernel-headers/stdio.h
export C_INCLUDE_PATH="$work/headers" CPLUS_INCLUDE_PATH="$work/headers"
{
    echo "$osrev $hwrev $projrev"
    uname -smr
    make --version
    aarch64-none-elf-gcc --version
    aarch64-none-elf-ld --version
    mke2fs -V 2>&1
    python3 --version
} >logs/versions.txt

make_kernel() {
    C_INCLUDE_PATH="$work/headers:$work/kernel-headers" make -C src/porting.qemu/kernel \
        -j "$jobs" CCACHE= ARCH=aarch64 QEMU_MEM=2048 >logs/kernel.log 2>&1
}
make_disk() {
    make -C src/porting.qemu/system CCACHE= ARCH=aarch64 FS=ext3 sd >logs/disk.log 2>&1
    mkdir kernel system
    cp -p src/porting.qemu/kernel/kernel8.{img,elf} kernel/
    cp -p src/porting.qemu/system/root_aarch64.img system/
    chmod a-w kernel/* system/*
    shasum -a 256 kernel/kernel8.{elf,img} system/root_aarch64.img >SHA256SUMS
    cat SHA256SUMS
}

echo "Building stock GUI"
mkdir -p gui/{src,logs}
git -C "$os" archive "$osrev" | tar xf - -C gui/src
(
    cd gui
    make_kernel
    # Build socket before vncd, even when QEMU runs without a network device.
    make -C src/porting.qemu/system -j "$jobs" CCACHE= ARCH=aarch64 basic_sys >logs/basic.log 2>&1
    make -C src/system/network/libs -j "$jobs" CCACHE= ARCH=aarch64 HW=virt socket >logs/socket.log 2>&1
    make -C src/porting.qemu/system -j "$jobs" CCACHE= ARCH=aarch64 gui >logs/gui.log 2>&1
    make_disk
)

echo "Adding stock KUDA clients to a separate CPU control"
mkdir -p control/logs
cp -Rp gui/src control/src
git -C "$hw" archive "$hwrev" raspi5 | tar xf - -C control/src/hardwares
git -C "$proj" archive "$projrev" make.inc kuda/libs/kuda kuda/scripts kudacc \
    opengl/libs/gles/pglcompiler | tar xf - -C control/src/projects
(
    cd control
    export ewokos="$PWD/src"
    make -C src/hardwares/raspi5/system/libs/kuda -j "$jobs" CCACHE= ARCH=aarch64 HW=virt \
        all test >logs/kuda.log 2>&1
    sdk=src/system/build_aarch64/virt/rootfs
    dest=src/porting.qemu/system/build_aarch64
    mkdir -p "$dest/lib/kuda"
    cp "$sdk/bin/kuda_vec_add" "$sdk/bin/kuda_graph" "$dest/bin/"
    cp "$sdk/lib/kuda/ops.v3d" "$dest/lib/kuda/"
    printf '%s  %s\n' 917fe6ee6a0fe3b98da3ff3505e70b7c635820d36768af2ec2abc129bff1d6cc \
        "$dest/lib/kuda/ops.v3d" | shasum -a 256 -c -
    make_disk
)

# Extract the original GPD3 kernel only. The guest receives no golden data.
python3 -c 'import pathlib,hashlib,sys
raw=pathlib.Path(sys.argv[1]).read_bytes()
if hashlib.sha256(raw).hexdigest()!="c023e4948da69a86a6c87e2aab5602d678bc6225c619cb83f9e6b55b9a4ec043":
    sys.exit("unexpected P2 G2D capture")
pathlib.Path("tools/pair.gpd").write_bytes(raw[64+2368:64+2368+1012])' "$capture"

for profile in native-v5 masked-v5 second-v5; do
    echo "Building $profile"
    mkdir -p "$profile"/{logs,obj}
    cp -Rp control/src "$profile/src"
    (
        cd "$profile"
        export ewokos="$PWD/src"
        (cd src && patch -f -p1 < "$guest/guest.patch") >logs/patch.log
        flags=
        if [[ "$profile" != native-v5 ]]; then
            flags=-DP35_MASK_TEST
        fi
        if [[ "$profile" == second-v5 ]]; then
            (cd src && patch -f -p1 < "$guest/mask-second.patch") >>logs/patch.log
        fi
        make_kernel
        make -C src -f ../../tools/guest.mk -j "$jobs" CCACHE= TEST_FLAGS="$flags" \
            all >logs/guest.log 2>&1
        dest=src/porting.qemu/system/build_aarch64
        cp src/porting.qemu/system/etc/basic/{cap.json,init.rd} "$dest/etc/"
        cp ../tools/pair.gpd "$dest/lib/kuda/"
        make_disk
    )
done
echo "Guest profiles in $work"
