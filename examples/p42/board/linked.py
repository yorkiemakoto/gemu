"""Check the pinned linked AArch64 binaries and their fixed-address MMIO leaves."""
import hashlib
import json
from pathlib import Path
import re
import sys

DATA = Path(__file__).resolve().parents[1] / "data"
LOCATIONS = dict(status=0x900, int=0x50, l2=0x30, cfg4=0x968, cfg5=0x96c, cfg6=0x970)


def check(root):
    for name, digest in json.loads((DATA/"provenance.json").read_text())["clients"].items():
        folder = root/name
        if hashlib.sha256((folder/"run").read_bytes()).hexdigest() != digest:
            raise ValueError("changed linked client "+name)
        asm = (folder/"linked.asm").read_text()
        for reg, off in LOCATIONS.items():
            m = re.search(r"^[0-9a-f]+ <read_"+reg+r">:\n((?:[^\n]+\n)+)", asm, re.M)
            if name == "entry":
                if m:
                    raise ValueError("unexpected register reader")
                continue
            words = [int(w, 16) for w in re.findall(r"^\s*[0-9a-f]+:\s*([0-9a-f]{8})\s", m[1], re.M)]
            # MOVZ x0,#off; MOVK x0,#0x10,LSL#32; LDR w0,[x0]; RET.
            if words != [0xd2800000 | (off << 5), 0xf2c00200, 0xb9400000, 0xd65f03c0]:
                raise ValueError("unexpected instructions "+name+"/"+reg)
        print("verified", name, digest)


if __name__ == "__main__":
    check(Path(sys.argv[1]))
