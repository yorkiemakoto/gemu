#!/usr/bin/env bash
# Build in an isolated directory. Nothing is installed on the host.
set -euo pipefail
cd "$(dirname "$0")/../.."
root=$PWD
port=$root/ports/qemu
build=${1:-build-p4-qemu}
jobs=${JOBS:-8}
version=11.1.4
digest=2ec793f6eb71425797906837e05f7539df2ba580810d5bcfcbb06f2dc9b07458
name=qemu-$version
archive=$name.tar.xz
mkdir -p "$build"
cd "$build"
work=$PWD
mkdir -p tmp logs obj
export TMPDIR="$work/tmp" PIP_NO_CACHE_DIR=1 CCACHE_DISABLE=1
export PYTHONPATH="$work/python${PYTHONPATH:+:$PYTHONPATH}"
export PKG_CONFIG_PATH="$work/gemu${PKG_CONFIG_PATH:+:$PKG_CONFIG_PATH}"
trap 'echo "Build failed. See $work/logs" >&2' ERR

if [[ ! -e "$archive" ]]; then
    curl --fail --location --retry 2 "https://download.qemu.org/$archive" -o "$archive.part" ||
        curl --fail --location --retry 2 "https://distfiles.macports.org/qemu/$archive" -o "$archive.part"
    mv "$archive.part" "$archive"
fi
printf '%s  %s\n' "$digest" "$archive" | shasum -a 256 -c -
if [[ ! -e "$name" ]]; then
    tar xf "$archive"
    (cd "$name" && patch -p1 < "$port/$name.patch")
    cp "$port/$name.patch" "$name/.gemu-patch"
fi
if ! cmp -s "$port/$name.patch" "$name/.gemu-patch" || [[ $(cat "$name/VERSION") != "$version" ]]; then
    echo "Different or unmarked source export. Choose a fresh build directory." >&2
    exit 1
fi
cmp -s "$port/gemu-v3d.c" "$name/hw/arm/gemu-v3d.c" ||
    cp "$port/gemu-v3d.c" "$name/hw/arm/"
cmake -S "$root" -B gemu -G Ninja -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_POSITION_INDEPENDENT_CODE=ON > logs/gemu-configure.log
cmake --build gemu -j "$jobs" > logs/gemu-build.log

runtime=stdc++
if [[ $(uname -s) == Darwin ]]; then
    runtime=c++
    if [[ -z ${DTC_PREFIX:-} && -d /opt/homebrew/opt/dtc ]]; then
        DTC_PREFIX=/opt/homebrew/opt/dtc
    fi
fi
printf 'Name: gemu\nDescription: GEMU C ABI\nVersion: 0.1.0\nCflags: -I%s/include\nLibs: -L%s/gemu -lgemu -l%s\n' \
    "$root" "$work" "$runtime" > gemu/gemu.pc

if [[ ! -f obj/build.ninja ]]; then
    if ! python3 -c 'import tomllib' 2>/dev/null && ! python3 -c 'import tomli' 2>/dev/null; then
        python3 -m pip install --disable-pip-version-check --target "$work/python" tomli==2.2.1
    fi
    set --
    if [[ -n ${DTC_PREFIX:-} ]]; then
        set -- "--extra-cflags=-I$DTC_PREFIX/include" "--extra-ldflags=-L$DTC_PREFIX/lib"
    fi
    (cd obj && "../$name/configure" --target-list=aarch64-softmmu \
        --without-default-features --enable-tcg --enable-pixman --enable-fdt=system \
        --enable-trace-backends=log --disable-download --disable-werror --disable-docs \
        --disable-tools --disable-guest-agent --disable-debug-info "$@") > logs/configure.log 2>&1
fi
ninja -C obj -j "$jobs" qemu-system-aarch64 > logs/build.log 2>&1
shasum -a 256 gemu/libgemu.a obj/qemu-system-aarch64 "$root/include/gemu/timing.h" \
    "$port/gemu-v3d.c" "$port/$name.patch" > logs/link.sha256
obj/qemu-system-aarch64 --version
echo "$work/obj/qemu-system-aarch64"
