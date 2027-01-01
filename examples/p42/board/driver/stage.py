"""Stage only the pinned native translation units. Do not modify an SDK checkout."""
from hashlib import sha256
from pathlib import Path
import argparse
import shutil

HERE = Path(__file__).resolve().parent
VC = "hardwares/raspi5/system/libs/videocore/src/v3d_g2d.c"
G2D = "system/gui/drivers/g2dd/g2dd.c"
SIGN = "int v3d_g2d_run_csd("
BARRIER = '__asm__ __volatile__("dsb sy" ::: "memory");'


def pinned(path, digest):
    data = path.read_bytes()
    if sha256(data).hexdigest() != digest:
        raise ValueError("unrecognized native source " + path.name)
    return data.decode()


def once(s, old, new, n=1):
    if s.count(old) != n:
        raise ValueError("unexpected source anchor "+old)
    return s.replace(old, new)


def instrument(body):
    body = once(body, "    g2d_run_lock();", """    struct p42_record *p42 = p42_current();
    uint64_t p42_attempt = 0;
    g2d_run_lock();
    if (p42) p42->lock = p42_read(p42);""")
    body = once(body, "    t1 = g2d_now_ns();",
                "    t1 = g2d_now_ns();\n    if (p42) p42->pre_end = p42_read(p42);")
    body = once(body, "    csd[0] = cfg[0];", """    if (p42) {
        p42->irq = use_irq;
        p42->cfg_before = p42_read(p42);
    }
    csd[0] = cfg[0];""")
    body = once(body, "    done = 0;", "    if (p42) p42->cfg_after = p42_read(p42);\n    done = 0;")
    body = once(body, "            uint32_t status;", """            uint32_t status;
            p42_attempt = p42_read(p42);
            if (p42) ++p42->polls;""", 2)
    for condition, reason, n in (("_csd_irq_seq != seq0", "P42_SEQ", 1),
                                 ("v3d_core()[INT_STS / 4] & INT_CSD_DONE", "P42_LATCH", 2),
                                 ("seen_busy", "P42_IDLE", 1)):
        line = "if ("+condition+") {\n                done = 1;"
        body = once(body, line, line+"\n                p42_done(p42, "+reason+");", n)
    body = once(body, "                done = 1;\n                missed = waited;",
                """                done = 1;
                p42_done(p42, seen_busy ? P42_IDLE : P42_RETIRED);
                missed = waited;""")
    for start in ("if (!seen_busy && !waited", "uint64_t elapsed ="):
        body = once(body, "            "+start,
                    "            if (p42) p42->last_before = p42_attempt;\n            "+start)
    body = once(body, "            proc_block_timeout(CSD_IRQ_TOKEN, CSD_IRQ_WAIT_SLICE_US);",
                """            uint64_t p42_wait_begin = p42_read(p42);
            proc_block_timeout(CSD_IRQ_TOKEN, CSD_IRQ_WAIT_SLICE_US);
            p42_wait(p42, p42_wait_begin, 1);""")
    body = once(body, "elapsed >= 50000ull)\n                usleep(500);\n            else",
                """elapsed >= 50000ull) {
                uint64_t p42_wait_begin = p42_read(p42);
                usleep(500);
                p42_wait(p42, p42_wait_begin, 0);
            } else""")
    body = once(body, "            /* CSD_DONE is only a notification;",
                """            p42_done(p42, seen_busy ? P42_LATE_IDLE : P42_LATE_RETIRED);
            /* CSD_DONE is only a notification;""")
    body = once(body, "    if (flags & V3D_G2D_MAINT_POST) {",
                """    if (flags & V3D_G2D_MAINT_POST) {
        if (p42) p42->post_begin = p42_read(p42);""")
    return once(body, "            uint64_t t3 = g2d_now_ns();",
                """            if (p42) p42->post_end = p42_read(p42);
            uint64_t t3 = g2d_now_ns();""")


def stage(sdk, out):
    vc = pinned(sdk/VC, "71acbdf7465b9d4a1a5b7b73c70b257d8e05d36f7372d7cff129c9cf1fb93d55")
    daemon = pinned(sdk/G2D, "1febab121461f7e9198c837b2c7921435c21e497339c3f16ee3b78ece0dd2c84")
    start = vc.index(SIGN)
    end = vc.index("\n}", start)+2
    original = vc[start:end]
    staged = instrument(original)
    vc = vc[:start]+'#include "p42.h"\n'+staged+vc[end:]
    daemon = once(daemon, "static int g2d_dev_cntl(",
                  '#include "handler.h"\nstatic int g2d_dev_cntl(')
    daemon = once(daemon, "\tint slot = cmd;", """\tint slot = cmd;
\tstruct p42_record trace = {0};
\tif (cmd == G2D_DEV_CNTL_CL_DISPATCH) p42_begin(&trace);""")
    daemon = once(daemon, "\treturn res;\n}\n\nint main(",
                  """\tif (cmd == G2D_DEV_CNTL_CL_DISPATCH) p42_finish(&trace, res);
\treturn res;
}

int main(""")
    daemon = once(daemon, "\tif(bsp_g2d_init() != 0)",
                  "\tp42_ready = !pthread_key_create(&p42_slot, NULL);\n\tif(bsp_g2d_init() != 0)")
    out.mkdir()
    for name in ("handler.h", "p42.h"):
        shutil.copyfile(HERE/name, out/name)
    # Import the real types and register constants for the host differential test.
    h = pinned((sdk/VC).with_suffix(".h"),
               "0494f008d401e08244e1afc92ea4a89aa33b56c39811612f26e8eb8f2bbe953f")
    h = once(h, "#include <ewoksys/ewokdef.h>", "typedef uintptr_t ewokos_addr_t;")
    defs = [line for line in vc.replace("\\\n", " ").splitlines()
            if line.startswith(("#define CSD_", "#define V3D_CSD_", "#define V3D_CORE0_OFF",
                                "#define INT_"))]
    (out/"host.h").write_text(h+"\n"+"\n".join(defs)+"\n")
    (out/"g2dd.c").write_text(daemon)
    (out/"v3d_g2d.c").write_text(vc)
    for name, fn in (("plain", original), ("staged", staged)):
        (out/(name+".inc")).write_text(fn.replace(BARRIER, "P42_DSB();")+"\n")


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("sdk", type=Path)
    p.add_argument("out", type=Path)
    a = p.parse_args()
    stage(a.sdk, a.out)
