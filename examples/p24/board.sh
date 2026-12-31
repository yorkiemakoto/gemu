#!/usr/bin/env bash
# Use only an operator-authorized board and its existing OpenSSH host key.
set -euo pipefail
: "${PI_HOST:?set PI_HOST to the authorized board address}"
: "${PI_ALIAS:?set PI_ALIAS to its known_hosts alias}"
inputs=${1:?pass the prepared input directory}
clients=${2:-build-p24-board}
[[ $PI_HOST =~ ^[a-zA-Z0-9_.-]+$ && $PI_HOST != -* ]]
client=kuda_check
launches=15
if [[ ${3:-} == --batch ]]; then
    client=kuda_batch
    launches=16
    python3 -B "$(dirname "$0")/../p25/cases.py" "$inputs"
else
    [[ -x $clients/kuda_graph ]]
    python3 -B "$(dirname "$0")/verify.py" --inputs "$inputs"
fi
[[ -x $clients/$client ]]
opts=(-o HostName="$PI_HOST" -o HostKeyAlias="$PI_ALIAS" -o StrictHostKeyChecking=yes
      -o UpdateHostKeys=no -o ForwardAgent=no -o ClearAllForwardings=yes -o ConnectTimeout=7)
if [[ -n ${PI_SSH_CONFIG:-} ]]; then opts+=(-F "$PI_SSH_CONFIG"); fi
target="${PI_USER:-root}@$PI_HOST"
board() { ssh -T "${opts[@]}" "$target" "$1"; }
board 'uname -a' | grep 'raspberry-pi5-2g'
before=$(board 'md5sum /lib/kuda/ops.v3d' | grep '/lib/kuda/ops.v3d')
out=$(mktemp -d "$inputs/pi-XXXXXX")
dir="/tmp/gemu_${out##*-}"
[[ $dir =~ ^/tmp/gemu_[a-zA-Z0-9]{6}$ ]]
echo "local=$out remote=$dir"
board "mkdir -v $dir" | grep 'created directory'
cleanup() {
    # Keep remote command lines short on the EwokOS shell.
    board "rm -f $dir/kuda_check $dir/kuda_graph $dir/ops.v3d" || true
    board "rm -f $dir/probes.v3d $dir/input.bin $dir/output.bin" || true
    board "rm -dv $dir" | grep 'removed directory' || {
        echo "Check temporary directory $dir" >&2
        exit 1
    }
    [[ $before == "$(board 'md5sum /lib/kuda/ops.v3d' | grep '/lib/kuda/ops.v3d')" ]] || exit 1
    echo "installed image unchanged"
}
trap cleanup EXIT
upload() {
    scp -q "${opts[@]}" "$1" "$target:$dir/$2"
    board "md5sum $dir/$2" | grep "$(md5 -q "$1")"
}
if [[ $client == kuda_check ]]; then upload "$clients/kuda_graph" kuda_graph; fi
upload "$clients/$client" kuda_check
for file in ops.v3d probes.v3d input.bin; do upload "$inputs/$file" "$file"; done
if [[ $client == kuda_check ]]; then
    board "cd $dir; $dir/kuda_graph $dir/ops.v3d" > "$out/graph.log" || grep -q '^RASPI5_V3D_GRAPH_OK' "$out/graph.log"
    cat "$out/graph.log"
    grep -q '^RASPI5_V3D_GRAPH_OK' "$out/graph.log"
fi
board "cd $dir; $dir/kuda_check" > "$out/check.log" || grep -q '^PASS ' "$out/check.log"
cat "$out/check.log"
grep -q "^PASS launches=$launches fallback=none" "$out/check.log"
scp -q "${opts[@]}" "$target:$dir/output.bin" "$out/output.bin"
board "md5sum $dir/output.bin" | grep "$(md5 -q "$out/output.bin")"
if [[ $client == kuda_check ]]; then python3 -B "$(dirname "$0")/verify.py" "$inputs" --pi "$out"; fi
