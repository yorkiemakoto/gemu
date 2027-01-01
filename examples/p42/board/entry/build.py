"""Create a standalone, entry-only translation unit from the frozen board sources."""
from pathlib import Path
import hashlib
import json
import re
import subprocess
import sys

HERE = Path(__file__).resolve().parent
BOARD = HERE.parent
DESIGN = json.loads((HERE/"design.json").read_text())


def build(out, remote):
    if not re.fullmatch(r"/tmp/p42_[0-9a-f]{10}", remote):
        raise ValueError("use a new board path")
    subprocess.run([sys.executable, "-B", str(BOARD/"prepare.py"), str(out)], check=True)
    original = (BOARD/"run.c").read_text()
    probe = (BOARD/"observe.h").read_text()

    def cut(text, first, last):
        a = text.index(first)
        return text[a:text.index(last, a)]

    # Copy the original guard checks, clock pairing and CL timer exactly.
    client = cut(original, "#include <stdio.h>", '#include "delay.h"')
    client += cut(probe, "struct clock_pair", "/* Each change retains")
    client += """
static struct clock_pair windows[COUNT(samples)];
static unsigned instrument, common;
static uint64_t base_us;
"""
    client += cut(probe, "static inline uint64_t counter", "/* Keep one fixed")
    client += cut(probe, "static int clocks(", "static int enter(")
    client += """
static int enter(unsigned i) { return instrument ? clocks(windows+i) : 0; }
static int leave(unsigned i) { return 0; }
"""
    client += cut(original, "static int anchor", "static int spin")
    client += cut(original, "static int measure", "    if (instrument) CHECK(start_observer")
    client += cut(original, "        for (int r=-1", "    } else {\n        unsigned seen")
    client += cut(original[original.index("    if (instrument) CHECK(stop_observer"):],
                  "    for (unsigned i=0; i<NSLOTS", "    if (path[1]")
    client += cut(original, "    REQUIRE(fwrite(windows", "    clock_only =")
    client += cut(original, "    uint32_t hz = kernel_tic", "    if (clock_only) {")
    client += cut(original, "        CHECK(kuInit", '    }\n    printf("%s", messages)')
    client += cut(original, '    printf("%s", messages)', "    if (clock_only) printf")
    client += original[original.index('    else printf("PASS CL='):].replace("else printf", "printf")
    client = client.replace('strchr("SITC", key[1])', "key[1] == 'S'").replace("common, page,", "common, 0u,")
    if re.search("SYS_MEM|observe|read_status|pthread|read_cfg|read_int|read_l2|clock_only", client):
        raise ValueError("unexpected observer code")
    (out/"run.c").write_text(client)
    script = ["cd "+remote]
    for key in DESIGN["sequence"]:
        script.extend(["echo BEGIN_"+key, "devcmd /dev/cpu info", "devcmd /dev/g2d stat",
                       remote+"/run "+key, "devcmd /dev/g2d stat", "devcmd /dev/cpu info",
                       "md5sum "+key, "echo END_"+key])
    (out/"series").write_text("\n".join(script)+"\n")
    files = ["run", "payload", "p41.v3d", "series"]
    put = ["mkdir "+remote, "cd "+remote]
    for name in files:
        put.extend(["put "+name, "get "+name+" "+name+".back"])
    (out/"upload").write_text("\n".join(put)+"\n")
    (out/"fetch").write_text("cd "+remote+"\n"+"".join("get "+s+"\n" for s in DESIGN["sequence"]))
    (out/"remove").write_text("".join("rm "+remote+"/"+s+"\n" for s in DESIGN["sequence"]+files)
                              +"rmdir "+remote+"\n")
    print("entry source", hashlib.sha256(client.encode()).hexdigest())


if __name__ == "__main__":
    build(Path(sys.argv[1]), sys.argv[2])
