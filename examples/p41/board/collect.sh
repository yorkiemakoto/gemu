#!/usr/bin/env bash
# For an authorized board with an existing trusted host key and OpenSSH login.
set -euo pipefail
: "${PI_HOST:?}" "${PI_ALIAS:?}"
[[ $PI_HOST =~ ^[a-zA-Z0-9_.-]+$ && $PI_HOST != -* ]]
[[ $PI_ALIAS =~ ^[a-zA-Z0-9_.-]+$ && $PI_ALIAS != -* ]]
src=$(cd "$(dirname "$0")" && pwd)
fixtures=$1
dest=$2
check=verify.py
if [[ ${3:-} == --interval ]]; then check=interval.py; fi
mkdir "$dest"
opts=(-o HostName="$PI_HOST" -o HostKeyAlias="$PI_ALIAS" -o StrictHostKeyChecking=yes
      -o UpdateHostKeys=no -o ForwardAgent=no -o ClearAllForwardings=yes -o ConnectTimeout=7
      -o NumberOfPasswordPrompts=1)
if [[ -n ${PI_SSH_CONFIG:-} ]]; then opts+=(-F "$PI_SSH_CONFIG"); fi
target="${PI_USER:-root}@$PI_HOST"
board() { ssh -T "${opts[@]}" "$target" "$1"; }
installed() { board 'md5sum /lib/kuda/ops.v3d' | grep '^3884187bdc95da5209a11bdf05ee8a5a '; }
board 'uname -a' | grep 'raspberry-pi5-2g' > "$dest/board.log"
before=$(installed)
echo "$before" >> "$dest/board.log"
dir="/tmp/p41_$(python3 -B -c 'import secrets;print(secrets.token_hex(4))')"
[[ $dir =~ ^/tmp/p41_[a-f0-9]{8}$ ]]
board "mkdir -v $dir" | grep 'created directory' > /dev/null
cleanup() {
    board "rm -f $dir/run $dir/p41.v3d $dir/payload $dir/out" || true
    board "rm -dv $dir" | grep 'removed directory' > /dev/null || {
        echo "Check private temporary directory $dir" >&2
        exit 1
    }
    [[ $before == "$(installed)" ]] || exit 1
    echo "removed directory, installed image unchanged" | tee -a "$dest/board.log"
}
trap cleanup EXIT
verify() {
    local sum
    sum=$(md5 -q "$1")
    board "md5sum $dir/$2" | grep "^$sum " > /dev/null
    echo "$sum ${1##*/}" | tee -a "$dest/board.log"
}
snapshot() {
    board 'devcmd /dev/cpu info' | python3 -B "$src/environment.py" > "$dest/$1.json"
    board 'devcmd /dev/g2d stat' | grep -E '^(cl_|v3d dispatch )' > "$dest/$1.stat"
}
for file in run p41.v3d payload; do
    scp -q "${opts[@]}" "$fixtures/$file" "$target:$dir/$file"
    verify "$fixtures/$file" "$file"
done
for id in A B C; do
    snapshot "$id-before"
    board "cd $dir; $dir/run $id" > "$dest/$id.log" || grep -q '^PASS ' "$dest/$id.log" || {
        cat "$dest/$id.log"
        exit 1
    }
    cat "$dest/$id.log"
    snapshot "$id-after"
    scp -q "${opts[@]}" "$target:$dir/out" "$dest/$id.out"
    verify "$dest/$id.out" out
    board "rm -f $dir/out"
    grep -q '^PASS ' "$dest/$id.log"
    python3 -B "$src/$check" "$dest" "$id"
done
