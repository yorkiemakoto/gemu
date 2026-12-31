#!/usr/bin/env python3
"""Run fresh EwokOS snapshots and check trace evidence, including negative cases."""
import argparse
import hashlib
from pathlib import Path
import signal
import sys

from boot import boot, stop
from timing import add_options, selected
from verify import check, verify


def fingerprint(tree):
    lines = []
    for name in ("kernel/kernel8.img", "system/root_aarch64.img"):
        h = hashlib.sha256()
        with (tree / name).open("rb") as f:
            for chunk in iter(lambda: f.read(1 << 20), b""):
                h.update(chunk)
        lines.append(f"{h.hexdigest()}  {name}\n")
    return "".join(lines)


def main():
    if not __debug__:
        sys.exit("run without Python -O")
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("image", type=Path)
    parser.add_argument("--build", type=Path, default=Path("build-p4-qemu"))
    modes = {"pair": ["on", "off", "default"], "cpu": ["default"],
             "smoke": ["on", "default"], "kuda": ["on", "off", "default"],
             "masked": ["on"], "bounds": ["on"], "pair-v2": ["on", "off", "default"],
             "kuda-masked": ["on"], "kuda-second": ["on"], "all": ["on", "off", "default"]}
    parser.add_argument("--test", choices=modes, default="pair")
    parser.add_argument("--timeout", type=int, default=90)
    add_options(parser)
    args = parser.parse_args()
    timing = selected(parser, args)
    build = args.build.resolve()
    tree = args.image.resolve()
    before = fingerprint(tree)
    print(before, end="")
    manifest = tree / "SHA256SUMS"
    if manifest.is_file():
        for line in before.splitlines():
            check(line in manifest.read_text().splitlines(), f"image differs: {line}")
    for mode in modes[args.test]:
        run = boot(build, tree, args.test, mode, args.timeout, timing)
        (run / "SHA256SUMS").write_text(before)
        kind = args.test
        if mode != "on":
            kind = {"pair": "off", "pair-v2": "off-v2", "kuda": "kuda-off",
                    "all": "all-off"}.get(kind, kind)
        verify(run, kind, build / "gemu/gemu", timing if mode == "on" else None)
    if args.test == "kuda":
        run = boot(build, tree, "force-cpu", "on", args.timeout, timing)
        (run / "SHA256SUMS").write_text(before)
        verify(run, "force-cpu", build / "gemu/gemu")
    check(fingerprint(tree) == before, "kernel or root image changed")
    print("PASS unchanged kernel and disk")


if __name__ == "__main__":
    signal.signal(signal.SIGTERM, stop)
    main()
