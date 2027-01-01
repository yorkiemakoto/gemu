"""Compile both pinned CSD loops as a stand-alone C++20 MMIO client."""
import argparse
import os
from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent / "board/driver"))
import stage


def prepare(sdk, out):
    vc = sdk / stage.VC
    stage.pinned(vc.with_suffix(".h"),
                 "0494f008d401e08244e1afc92ea4a89aa33b56c39811612f26e8eb8f2bbe953f")
    stage.stage(sdk, out)
    src = (out / vc.name).read_text()

    def section(start, end="\n}"):
        a = src.index(start)
        b = src.index(end, a)
        return src[a:b + (2 if end == "\n}" else 0)] + "\n"

    # Keep the original register definitions, cache operations, launch guard,
    # retirement check, clock and MMU fault probe. Only the MMIO pointer type
    # and ARM barriers need host equivalents.
    helpers = (section("#define V3D_HUB_OFF", "/* CSD dispatch (core0 window)")
               + section("#define KERN_N ", "static uint64_t *_kcode")
               + section("static volatile uint32_t _csd_irq_seq;", "static void g2d_csd_irq(")
               + section("static uint32_t _csd_wgs_per_sg =", "void v3d_g2d_set_csd_wgs_per_sg")
               + section("static inline volatile uint32_t *v3d_hub(", "/* ---- dma staging")
               + section("static uint32_t g2d_l2t_flend(", "/* Hull of the caller")
               + section("static int g2d_mmu_check_fault(")
               + section("static int g2d_csd_prepare_launch(")
               + section("static int g2d_csd_retired(")
               + section("static uint64_t g2d_now_ns("))
    helpers = stage.once(helpers, stage.BARRIER, "P42_DSB();")
    helpers = stage.once(helpers, '__asm__ __volatile__("dsb sy");', "P42_DSB();", 4)
    (out / "helpers.inc").write_text(stage.once(helpers, "volatile uint32_t *", "Registers ", 6))
    for mode in ("plain", "staged"):
        body = (out / (mode + ".inc")).read_text()
        body = stage.once(body, "volatile uint32_t *csd =", "Registers csd =")
        (out / (mode + ".hpp")).write_text(stage.once(body, "int v3d_g2d_run_csd(", f"int {mode}("))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("sdk", type=Path)
    parser.add_argument("build", type=Path, help="Release directory with libgemu.a")
    args = parser.parse_args()
    with TemporaryDirectory(dir=args.build.resolve()) as tmp:
        out = Path(tmp) / "driver"
        prepare(args.sdk, out)
        exe = out / "loop"
        subprocess.run([os.environ.get("CXX", "c++"), "-std=c++20", "-pthread",
                        "-I", HERE.parents[2] / "include", "-I", out,
                        HERE / "loop.cpp", args.build / "libgemu.a", "-o", exe], check=True)
        subprocess.run([exe], check=True)


if __name__ == "__main__":
    main()
