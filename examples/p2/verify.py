#!/usr/bin/env python3
"""Independently verify the Pi fixture and GEMU replay, then test a one-bit diff."""

import hashlib
from pathlib import Path
import struct
import subprocess
import sys
import tempfile

HERE = Path(__file__).resolve().parent
N, WORDS = 1003, 1024
GUARD = bytes.fromhex("efbeadde")
IMAGE_SHA = "fe39a8d83c9af81efedf8ea607664246ef9e35a8d382c7c6570529cf5eb1f014"


def require(condition, message):
    if not condition:
        raise SystemExit(message)


def verify_record(data):
    image = (HERE.parent / "v3d/kernels.v3d").read_bytes()
    require(hashlib.sha256(image).hexdigest() == IMAGE_SHA, "unexpected kudacc image")
    header = struct.pack("<8s12I", b"GEMUTRCE", 1, 71, 1, 8, 1, 1, 128, 8, len(image), 2, 3, 3)
    prefix = header + b"pair_add" + image + struct.pack("<II", N, 128)
    require(data.startswith(prefix), "wrong source, stage, geometry or uniforms")
    pos = len(prefix)
    buffers = []
    for i, permissions in enumerate([1, 1, 2]):
        base = (i + 1) * 65536
        require(struct.unpack_from("<3I", data, pos) == (base, WORDS*4, permissions),
                f"BO {i} metadata mismatch")
        pos += 12
        buffers.append(data[pos:pos+WORDS*4])
        pos += WORDS*4
    bindings = (65540, 4092, 131072, 4096, 196608, 4096)
    require(struct.unpack_from("<8I", data, pos) == bindings + (0, 0),
            "wrong binding, dispatch or completion status")
    expected = data[pos+32:]
    require(len(expected) == WORDS*4, "invalid Pi output length")
    a, b, initial = buffers
    require(initial == GUARD*WORDS and a[:4] == GUARD and
            a[(N+1)*4:] == GUARD*(WORDS-N-1) and b[N*4:] == GUARD*(WORDS-N),
            "unexpected pre-dispatch state")
    reference = bytearray(initial)
    for i in range(N):
        x = struct.unpack_from("<f", a, (i+1)*4)[0]
        y = struct.unpack_from("<f", b, i*4)[0]
        require(x == (i%127-63)/4 and y == (i%37-18)/8, f"input mismatch at {i}")
        # These binary fractions sum exactly in double. Round once to binary32.
        struct.pack_into("<f", reference, 4*i, x+y)
    return expected, reference


def main():
    if len(sys.argv) not in (2, 3):
        raise SystemExit("usage: verify.py GEMU [pi.gemutrace]")
    cli = sys.argv[1]
    trace = Path(sys.argv[2]) if len(sys.argv) == 3 else HERE / "pi.gemutrace"
    data = trace.read_bytes()
    pi, cpu = verify_record(data)
    with tempfile.TemporaryDirectory() as directory:
        dump = Path(directory) / "actual.bin"
        subprocess.run([cli, "replay", trace, "--dump", dump], check=True)
        actual = dump.read_bytes()
        require(len(actual) == len(pi), "unexpected GEMU output size")
        streams = [struct.unpack("<1024I", buf) for buf in (pi, cpu, actual)]
        for i, (p, c, g) in enumerate(zip(*streams)):
            require(p == c == g, f"index={i} Pi={p} CPU={c} GEMU={g}")
        subprocess.run([cli, "diff", trace], check=True)
        print(f"Pi=CPU=GEMU bitwise={N} unchanged_guards={WORDS-N} "
              f"output_sha256={hashlib.sha256(actual).hexdigest()}", flush=True)
        # Only flip the low bit of expected word 997 in an independent copy.
        damaged = bytearray(data)
        damaged[-4*(WORDS-997)] ^= 1
        copy = Path(directory) / "changed.gemutrace"
        copy.write_bytes(damaged)
        other = Path(directory) / "other.bin"
        run = subprocess.run([cli, "diff", copy, "--dump", other], capture_output=True, text=True)
        print(run.stderr, end="")
        require(run.returncode == 2 and "bo=2 index=997 expected=" in run.stderr and
                "thread=997 group=7 wave=6 lane=5 pc=" in run.stderr and
                "store address=0x40004f94" in run.stderr, "wrong diff diagnostic")
        require(other.read_bytes() == actual and trace.read_bytes() == data,
                "expected data reached replay or original capture changed")
        print("negative_exit=2 replay_unchanged=yes original_unchanged=yes")


if __name__ == "__main__":
    main()
