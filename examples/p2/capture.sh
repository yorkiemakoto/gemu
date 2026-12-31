#!/usr/bin/env bash
# Use the operator's OpenSSH configuration and an already trusted Pi host key.
set -euo pipefail
: "${PI_HOST:?set PI_HOST to the authorized board address}"
: "${PI_ALIAS:?set PI_ALIAS to its known_hosts alias}"
client=${1:-build-board/capture}
image="$(dirname "$0")/../v3d/kernels.v3d"
digest=fe39a8d83c9af81efedf8ea607664246ef9e35a8d382c7c6570529cf5eb1f014
if [[ $# == 2 ]]; then
    image=$2
    digest=$(python3 "$(dirname "$0")/../p23/prepare.py" --check "$image")
fi
[[ -x $client && $PI_HOST =~ ^[a-zA-Z0-9_.-]+$ && $PI_HOST != -* ]]
[[ $(shasum -a 256 "$image" | cut -d ' ' -f1) == "$digest" ]]
opts=(-o HostName="$PI_HOST" -o HostKeyAlias="$PI_ALIAS" -o StrictHostKeyChecking=yes
      -o UpdateHostKeys=no -o ForwardAgent=no -o ClearAllForwardings=yes -o ConnectTimeout=7)
if [[ -n ${PI_SSH_CONFIG:-} ]]; then opts+=(-F "$PI_SSH_CONFIG"); fi
target="${PI_USER:-root}@$PI_HOST"
board() { ssh -T "${opts[@]}" "$target" "$1"; }
board 'uname -a' | grep 'raspberry-pi5-2g'
mkdir -p build-board
out=$(mktemp -d build-board/run-XXXXXX)
dir="/tmp/gemu_${out##*-}"
[[ $dir =~ ^/tmp/gemu_[a-zA-Z0-9]{6}$ ]]
echo "local=$out remote=$dir"
board "mkdir -v $dir" | grep 'created directory'
cleanup() {
    board "rm -f $dir/capture $dir/kernels.v3d $dir/pi.gemutrace" || true
    board "rm -dv $dir" | grep 'removed directory' || {
        echo "Check temporary directory $dir" >&2
        exit 1
    }
}
trap cleanup EXIT
upload() {
    scp -q "${opts[@]}" "$1" "$target:$dir/$2"
    board "md5sum $dir/$2" | grep "$(md5 -q "$1")"
}
upload "$client" capture
upload "$image" kernels.v3d
board "cd $dir; $dir/capture" > "$out/dispatch.log" || grep -q '^PASS ' "$out/dispatch.log"
cat "$out/dispatch.log"
grep -q '^PASS synchronous_dispatch=1 fallback=none' "$out/dispatch.log"
scp -q "${opts[@]}" "$target:$dir/pi.gemutrace" "$out/pi.gemutrace"
board "md5sum $dir/pi.gemutrace" | grep "$(md5 -q "$out/pi.gemutrace")"
shasum -a 256 "$out/pi.gemutrace"
