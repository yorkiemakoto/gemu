#!/usr/bin/env bash
# Export only the matching SHM runtime, BSP and wire header. No SDK install.
set -euo pipefail
: "${EWOKOS:?set EWOKOS to the EwokOS Git checkout}"
out=${1:-build-p24-sdk}
rev=eaf3e9feac1b2521d320e4f9edb3dc04fc890a9b
# Same SHM ABI, including the upstream uniform canvas capacity fix.
hw=b8c3cae8c23c21749759ca6288a5639648493967
projects=$(git -C "$EWOKOS" rev-parse "$rev:projects")
mkdir "$out"
git -C "$EWOKOS" archive "$rev" system/gui/libs/g2dclient/include | tar -xf - -C "$out"
git -C "${HARDWARES:-$EWOKOS/hardwares}" archive "$hw" \
    raspi5/system/libs/kuda | tar -xf - -C "$out"
git -C "${PROJECTS:-$EWOKOS/projects}" archive "$projects" \
    kuda/libs/kuda/include kuda/libs/kuda/src | tar -xf - -C "$out"
printf '%s\n' "$rev" "$hw" "$projects" | tee "$out/revisions"
