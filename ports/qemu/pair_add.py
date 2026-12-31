"""Read the pinned Pi 5 G2D record without linking GEMU or calling replay."""
import hashlib
from pathlib import Path
import struct

TRACE = Path(__file__).resolve().parents[2] / "examples/p2/pi.gemutrace"
SHA256 = "c023e4948da69a86a6c87e2aab5602d678bc6225c619cb83f9e6b55b9a4ec043"
GUARD = struct.pack("<I", 0xdeadbeef)
N = 1003


def fixture():
    """Return QPU bytes, uniform prefix, initial buffers and historical result."""
    raw = TRACE.read_bytes()
    if hashlib.sha256(raw).hexdigest() != SHA256:
        raise ValueError("unexpected Pi G2D fixture")
    # Fixed GEMUTRCE v1 layout, KVD7 first entry, GPD3 QPU words.
    header = struct.unpack_from("<8s12I8s", raw)
    assert header == (b"GEMUTRCE", 1, 71, 1, 8, 1, 1, 128, 8, 7508, 2, 3, 3, b"pair_add")
    image = raw[64:64 + header[9]]
    assert image[:4] == b"KVD7" and image[32:41] == b"pair_add\0"
    blob = image[struct.unpack_from("<I", image, 32 + 128)[0]:]
    words, uniforms = struct.unpack_from("<II", blob, 608)
    assert (words, uniforms) == (66, 8) and blob[636:638] == b"\4\0"
    code = blob[684:684 + 4 * words]
    # Two constants, two parameters in reverse order, one constant, three SSBOs.
    assert struct.unpack_from("<16I", blob, 684 + len(code)) == (
        0, 0, 1, 1, 0, 19, 19, 19, 65535, 25, 1, 0, 12, 0, 1, 2)
    pos = 64 + len(image)
    count, local = struct.unpack_from("<II", raw, pos)
    assert (count, local) == (N, 128)
    pos += 8
    buffers = []
    for i, mode in enumerate((1, 1, 2), 1):
        assert struct.unpack_from("<III", raw, pos) == (i << 16, 4096, mode)
        buffers.append(raw[pos + 12:pos + 4108])
        pos += 4108
    assert struct.unpack_from("<8I", raw, pos) == (
        0x10004, 4092, 0x20000, 4096, 0x30000, 4096, 0, 0)
    assert buffers[2] == GUARD * 1024
    return code, (65535, 25, local, count, 12), buffers, raw[pos + 32:]


def reference(a, b):
    """Binary64 addition rounded to FP32, with the original A+4 binding."""
    x = struct.unpack_from(f"<{N}f", a, 4)
    y = struct.unpack_from(f"<{N}f", b)
    return struct.pack(f"<{N}f", *(i + j for i, j in zip(x, y))) + GUARD * (1024 - N)
