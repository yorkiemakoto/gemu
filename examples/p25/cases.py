"""Pinned workloads, including the actual SHM layout of the P2.4 client."""
from pathlib import Path
import struct
import sys

P24 = Path(__file__).resolve().parents[1] / "p24"
sys.path.insert(0, str(P24))
from prepare import OPS39, checked, digest, entries, prepare
from reference import fixtures, WORDS
from verify import require, fnv

PROBES = "ac5ecf990250f268271848741b281c743099a0374333490abffda21595c89673"
SIZE = WORDS * 4
FRAME = SIZE * 4
# Fresh input frame or dependency on the preceding dispatch, actual SSBO
# ordinals (4 = null placeholder), uniform words and FP32 output regions.
PLAN = [
    (True,  "012",  [1003, 8, 128], (2, 1003)),
    (False, "212",  [1003, 8, 128], (2, 1003)),
    (False, "023",  [1003, 8, 128], (3, 1003)),
    (True,  "01",   [1003, 128], (1, 63)),
    (False, "12",   [63, 128], (2, 4)),
    (False, "23",   [4, 128], (3, 1)),
    (True,  "0123", [131, 11, 2, 128, 0], (3, 131)),
    (False, "0143", [131, 11, 2, 128, 4], (3, 131)),
    (True,  "0123", [17, 9, 11, 128, 0], (3, 153)),
    (True,  "01",   [2049, 256], None),
    (True,  "01",   [1003, 128], None),
    (True,  "012",  [259, 128], None),
    (True,  "01",   [1, 256, 128], (1, 256)),
    (True,  "01",   [1, 256, 128], (1, 256)),
    (True,  "012",  [259, 128], None),
    (True,  "012",  [17, 512, 1, 128], (2, 17)),
]


def load(path):
    sample = checked_sample(path)
    inputs, cases = fixtures(sample)
    require((path / "input.bin").read_bytes() == inputs, "stale or corrupt input")
    require(len(cases) == len(PLAN), "incomplete workload plan")
    images = {}
    for file, sha in [("ops.v3d", OPS39), ("probes.v3d", PROBES)]:
        image = checked(path / file, sha)
        for name, _, blob in entries(image, 580):
            images[name] = image, blob
    return sample, inputs, cases, images


def checked_sample(path):
    sample = bytes.fromhex((path / "sample").read_text().strip())
    require(len(sample) == 16, "invalid sample tag")
    return sample


def generate(path, ops39, ops55, waves):
    import secrets
    sample = secrets.token_bytes(16)
    prepare(path, ops39, ops55, waves, sample)
    (path / "sample").write_text(sample.hex() + "\n")
    load(path)


def pack(*words):
    return struct.pack("<%dI" % len(words), *words)


def span(i):
    return (i+1)*4 if i < 4 else 0, SIZE if i < 4 else 256


def trace(case, plan, image, before, after):
    """Reconstruct a v1 host fixture with the observed CL layout and readback."""
    name, groups, local, _ = case
    _, args, uniforms, _ = plan
    buffers = 4 + int("4" in args)
    result = bytearray(b"GEMUTRCE" + pack(1, 71, 2, groups, 1, 1, local,
                       len(name), len(image), len(uniforms), buffers, len(args)))
    result.extend(name.encode() + image + pack(*uniforms))
    for i in range(4):
        result.extend(pack((i+1)*65536, SIZE, 3) + before[i*SIZE:(i+1)*SIZE])
    if buffers == 5:
        # Masked null SSBO aliases uniform SHM. Only the live prefix is known.
        result.extend(pack(5*65536, 256, 1) + pack(*uniforms).ljust(256, b"\0"))
    for i in map(int, args):
        offset, size = span(i)
        result.extend(pack((i+1)*65536+offset, size-offset))
    result.extend(pack(0, 0) + after)
    return result


if __name__ == "__main__":
    if len(sys.argv) == 2:
        load(Path(sys.argv[1]))
    elif len(sys.argv) == 5:
        generate(*map(Path, sys.argv[1:]))
    else:
        sys.exit("usage: cases.py DIR [OPS39 OPS55 WAVES]")
