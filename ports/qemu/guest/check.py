#!/usr/bin/env python3
"""Check the v5 payload from the actual root disks, ignoring ext3 UUIDs and times."""
import argparse
import hashlib
from pathlib import Path
import shutil
import subprocess

COMMON = {
    "kernel/kernel8.img": "0089a822c452cba4db1ee54e61be1f625917bbeb9c73603d9cf7ee7472f224b8",
    "kernel/kernel8.elf": "78c76315dbcff3d03f822ae1557b624a10aad891039e02acadc5e3912f400688",
    "/bin/p35pair": "ee8ad502b488226a38212a8a345ffbf0d38ecc8a6998ad99ed0b69c1e09d1298",
    "/bin/p35kuda": "b8479f535b6f0ff242d1ec846ad241afcb0dc55ef9fb925023c81ed4d4bdd424",
    "/lib/kuda/ops.v3d": "917fe6ee6a0fe3b98da3ff3505e70b7c635820d36768af2ec2abc129bff1d6cc",
    "/lib/kuda/pair.gpd": "8423b10d7cb913c161d76a5b4c2e688897e998f5ae0e4e675fbb8cd11827f81c",
    "/etc/cap.json": "3106a80ac60e9902692d25f79d0f7631559ddfbb705316c2e1169f162ef0c464",
    "/etc/init.rd": "38a394dbb7e397f20a7d4c7a8ed5ae334f8e8a9a8c3b0cf95ae68e92ed8bb82d",
}
DAEMONS = {
    "native-v5": "2bc15bbbef0e445ece8b23c6b2801cef06f8cfe7dc3b9b40a9a1a12adea43c28",
    "masked-v5": "23665e986545cb9fe2d31915c419b182c947b0d287f7907c1256c8b1d78fd7fc",
    "second-v5": "c2ea087c5949ba2c31049a97f138595d98695a96f2681c1157a62b850d4596ee",
}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("build", type=Path)
    root = parser.parse_args().build
    tool = shutil.which("debugfs") or "/opt/homebrew/opt/e2fsprogs/sbin/debugfs"
    for profile, daemon in DAEMONS.items():
        tree = root / profile
        disk = tree / "system/root_aarch64.img"
        for path, digest in {**COMMON, "/drivers/virt/g2dd": daemon}.items():
            if path.startswith("/"):
                data = subprocess.run([tool, "-R", "cat " + path, disk], check=True,
                                      capture_output=True, timeout=30).stdout
            else:
                data = (tree / path).read_bytes()
            observed = hashlib.sha256(data).hexdigest()
            if observed != digest:
                raise SystemExit(f"{profile} {path}: {observed}, expected {digest}")
        print(f"PASS {profile} kernel, ELF, two clients, two blobs, cap, init, g2dd")


if __name__ == "__main__":
    main()
