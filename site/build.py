"""Build the static site and the unmodified GEMU CLI for WebAssembly."""

import argparse
from pathlib import Path
import shutil
import subprocess

SITE = Path(__file__).resolve().parent
ROOT = SITE.parent
PROGRAMS = (
    "examples/compute/shared.ptx",
    "examples/compute/shared-gfx900.elf",
    "examples/compute/shared-gfx1030.elf",
    "examples/v3d/kernels.v3d",
    "examples/p2/pi.gemutrace",
)


def run(*args):
    subprocess.run(args, cwd=ROOT, check=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("build", type=Path, help="out-of-tree build directory")
    args = parser.parse_args()
    build = args.build.resolve()
    public = build / "public"
    if build == ROOT or SITE == build or SITE in build.parents:
        parser.error("choose a separate build directory, e.g. build-web")
    if public.exists():
        parser.error(f"{public} already exists. Use a fresh output directory.")
    core = build / "core"
    run("emcmake", "cmake", "-S", ".", "-B", core, "-G", "Ninja",
        "-DBUILD_TESTING=OFF", "-DCMAKE_BUILD_TYPE=MinSizeRel",
        "-DCMAKE_CXX_FLAGS=-fexceptions -flto")
    run("cmake", "--build", core, "--target", "gemu_lib", "--parallel", "4")

    # Keep program paths identical to the native CLI, including on project Pages.
    files = [arg for p in PROGRAMS for arg in ("--embed-file", p)]
    run("em++", "-std=c++20", "-Oz", "-flto", "-fexceptions", "-Iinclude", "-Isrc",
        *sorted((ROOT / "cli").glob("*.cpp")), core / "libgemu.a", *files,
        "-sMODULARIZE=1", "-sENVIRONMENT=worker,node", "-sINVOKE_RUN=0",
        "-sEXPORTED_RUNTIME_METHODS=callMain,FS", "-sALLOW_MEMORY_GROWTH=1",
        "-sDYNAMIC_EXECUTION=0", "-o", build / "gemu.mjs")
    shutil.copytree(SITE / "public", public, ignore=shutil.ignore_patterns(".*"))
    for ext in ("mjs", "wasm"):
        shutil.copyfile(build / f"gemu.{ext}", public / f"gemu.{ext}")
    run("node", SITE / "render-docs.mjs", public)
    print(f"Publish only {public}")


if __name__ == "__main__":
    main()
