#!/usr/bin/env python3
"""Compile four unmodified EwokOS KUDA GPU sources and check GEMU without a GPU."""
import argparse
import hashlib
import json
from pathlib import Path
import shutil
import struct
import subprocess
import tempfile

from generate import compile_source

# ewokos.projects 128b333046a28672a6a1e30501b762fe83446be0. Match the source bytes
# so a different checkout can also be used. Never define KUDA_SIM.
SOURCES = {
    "vec_add": "a044df411519639bc472587423cfc9189a7442748152bda49adf206dec6591e9",
    "vec_mul": "1b5dee08e83182e3b6c5bc1a4f9f244c023ebf2bdf6cabcfb0f61145e5523313",
    "scale_f32": "8c31b5ef9fc953e8d6b4815ffadbedc61995624a70f051824856fb330892666c",
    "gemm": "33eb038ed6d791540b787d8da7d511115ec45c5036ebd81d51b2cfacba6d903e",
}
A, B, C, D = 0x1ffffffe0, 0x3fffff000, 0x5fffffff0, 0x800000000
GUARD = 0x7fa56789


def bits(value):
    return struct.unpack("<I", struct.pack("<f", value))[0]


def checked(condition, message):
    if not condition:
        raise RuntimeError(message)


class Check:
    def __init__(self, cli, arch, folder):
        self.cli, self.arch, self.folder = cli, arch, folder
        self.lanes = 64 if arch == "gfx900" else 32
        self.count = self.outputs = 0

    def run(self, name, size, options, expected, stores, packets=None):
        image = self.folder / name
        dump = self.folder / f"{self.count}.bin"
        cmd = [self.cli, "run", image, "--backend", self.arch, "--entry", name,
               "--local", "128", "--size", str(size), "--dump", dump, "--model", "--json"]
        row = json.loads(subprocess.check_output(cmd + options, timeout=15))
        label = f"{self.arch}/{name} run {self.count}"
        checked(row["stores"] == stores, label + " store count")
        if packets is not None:
            checked(row["store_packets"] == packets, label + " wrong transfer width")
        checked(dump.read_bytes() == struct.pack(f"<{len(expected)}I", *expected),
                label + " differing input, output or guard word")
        self.count += 1
        self.outputs += stores

    def manual(self, name, size, args, inputs, dest, values, fill=GUARD, packets=None):
        options, expected = [], []
        for arg in args:
            options += ["--arg", str(arg)]
        # Check all input bytes as well as both guards. scale_f32 changes its
        # first argument in place, so its guards start with the same fill.
        for addr, n, value in inputs:
            word = bits(value)
            options += ["--buffer", f"{addr}:{n}:{word}"]
            expected.extend([word] * n)
        options += ["--buffer", f"{dest-32}:{len(values)+21}:{fill}"]
        expected.extend([fill] * 8 + list(map(bits, values)) + [fill] * 13)
        self.run(name, size, options, expected, len(values), packets)

    def vectors(self, name):
        mul = name == "vec_mul"
        for n in (1003, 1024):
            # Recreate the CLI inputs independently for the nonuniform runs.
            expected = []
            for i in range(n):
                x, y = (i % 61 - 30) / 4, (13 * i % 47 - 23) / 8
                expected.append(bits(x * y if mul else x + y))
            self.run(name, n, ["--check", "fmul" if mul else "fadd"], expected, n)
        # Keep N and grid fixed. Only the first pointer changes alignment.
        # One group must loop, carrying addresses past a 32-bit boundary.
        for offset in (0, 4):
            n = 1024
            self.manual(name, 128, [A + offset, B, C, n],
                        [(A + offset, n, 3), (B, n, 2)], C, [6 if mul else 5] * n,
                        packets=n // (self.lanes * (1 if offset else 4)))

    def scale(self):
        for n in (1, 31, 32, 33, 63, 64, 65, 127, 128, 129, 1003):
            self.manual("scale_f32", n, [A, D, n], [(D, 1, -2.5)], A, [-7.5] * n, bits(3))

    def matrices(self):
        for rows, cols, k in ((1, 1, 0), (3, 7, 1), (7, 19, 5), (17, 59, 13)):
            for bias in (False, True):
                # Split mappings by row or column to vary the data. All
                # intermediate results are exactly representable as FP32.
                x = [(i - 3) / 4 for i in range(rows)]
                y = [(j % 5 + 1) / 2 for j in range(k)]
                z = [(j - 5) / 8 if bias else 0 for j in range(cols)]
                inputs = [(A + 4*i*k, k, v) for i, v in enumerate(x) if k]
                inputs += [(B + 4*j*cols, cols, v) for j, v in enumerate(y)]
                inputs += [(D + 4*j, 1, v) for j, v in enumerate(z) if bias]
                values = [v * sum(y) + b for v in x for b in z]
                self.manual("gemm", rows * cols, [A, B, D if bias else 0, C, rows, cols, k],
                            inputs, C, values)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("gemu", type=Path)
    parser.add_argument("projects", type=Path, help="local ewokos.projects checkout")
    parser.add_argument("--clang", default="clang++", help="Clang with NVPTX and AMDGPU")
    args = parser.parse_args()
    clang = shutil.which(args.clang)
    if not clang:
        parser.error("supply --clang /path/to/clang++")
    clang = Path(clang).absolute()
    src = args.projects.resolve() / "kuda/libs/kuda/ops"
    for name, digest in SOURCES.items():
        path = src / (name + ".cu")
        checked(hashlib.sha256(path.read_bytes()).hexdigest() == digest, f"unexpected source {name}")
    print(subprocess.check_output([clang, "--version"], text=True).splitlines()[0])
    for arch in ("ptx", "gfx900", "gfx1030"):
        with tempfile.TemporaryDirectory() as folder:
            client = Check(args.gemu.resolve(), arch, Path(folder))
            for name in SOURCES:
                compile_source(clang, "sm_87" if arch == "ptx" else arch, src / (name + ".cu"),
                               client.folder / name)
            client.vectors("vec_add")
            client.vectors("vec_mul")
            client.scale()
            client.matrices()
            print(f"PASS {arch} sources=4 dispatches={client.count} outputs={client.outputs} "
                  "guards_per_dispatch=21 bitwise=yes")


if __name__ == "__main__":
    main()
