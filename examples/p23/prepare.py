"""Produce single-entry board inputs. Preserve GPD3 verbatim, including uniforms."""
import hashlib
from pathlib import Path
import struct
import sys

OPS55 = "cc20e0edacb93aa97ac535dc00dda697e688cf65751f67ea18a5d7b3cf699df9"
WAVES = "0bc0fd3be3424d9d99968a1f1af795c16848e8a6e2f1c1558a4f246ed275d8ed"
IMAGES = {
    "fence_probe": "d58aa6b18599573ab7b6c1d1881dd357f1582c479a03c3fdd764e5dff9eaceca",
    "atomic_hist": "6e651fca57d3c31a89fdd2ba20d2b98fcec1b837156ecdd20d624cc2c3873286",
    "exchange": "408abd310e123d4d4a1dae947a39429606e3baa6a27b0f2786cde9a9ab7b6b65",
    "tickets": "2b698a88c6c8bcc163b2b6caf53e0091396f1c2f471d558dfd3b8864d2c3af88",
    "coords": "e10de1d98cba1d34567a4281a5478deb311c49d29c47e3177a4d9b9074aee7db",
}


def digest(data):
    return hashlib.sha256(data).hexdigest()


def check(image):
    value = digest(image)
    if value not in IMAGES.values():
        raise ValueError("unexpected P2.3 board input")
    return value


ORIGINALS = {
    "fence_probe": "acce173ccbd98e2a215e7a217169a75750b6f900362248f4d3f3ca94a7d1d274",
    "atomic_hist": "bbe73f881de6a5ea9069be00bedc2400839b8f4d3ac33111d699c2ef72551d33",
}


def omit_image(src, out):
    """Archive the client bytes without redistributing external kernels."""
    data = src.read_bytes()
    length, size = struct.unpack_from("<II", data, 36)
    pos = 56 + length
    name = data[56:pos].decode()
    if check(data[pos:pos+size]) != IMAGES[name] or name not in ORIGINALS:
        raise ValueError("unexpected external entry")
    (out / (name + ".g2d")).write_bytes(data[:pos] + data[pos+size:])


def restore(name, image):
    saved = Path(__file__).with_name(name + ".g2d").read_bytes()
    pos = 56 + len(name)
    record = saved[:pos] + image + saved[pos:]
    if digest(record) != ORIGINALS[name]:
        raise ValueError("Pi record digest mismatch")
    return record


def reshape(src, dst):
    # The front end only exposes launch_bounds(X). Change both declarations
    # BEFORE native compilation, keeping the sidecar offsets unchanged.
    data = bytearray(src.read_bytes())
    if digest(data) != "7edb5767f9d22181a29ff5402799944042e9990b2be80e5884070324e4fcfa80":
        raise ValueError("expected pinned waves.v3d.kmeta")
    struct.pack_into("<III", data, data.index(b"coords")+128, 8, 2, 2)
    dst.write_bytes(data.replace(b"local_size_x = 32, local_size_y = 1, local_size_z = 1",
                                 b"local_size_x =  8, local_size_y = 2, local_size_z = 2"))


def split(path, out):
    data = path.read_bytes()
    if digest(data) == OPS55:
        data = data[40:]
        indices = (1, 54)
    elif digest(data) == WAVES:
        indices = range(3)
    else:
        raise ValueError("expected pinned OPS55 or xyz.v3d")
    for i in indices:
        start = 32 + 584*i
        record = data[start:start+584]
        name = record[:128].split(b"\0")[0].decode()
        offset, length = struct.unpack_from("<II", record, 128)
        image = bytearray(data[:32] + record + data[offset:offset+length])
        struct.pack_into("<II", image, 12, len(image), 1)
        struct.pack_into("<I", image, 160, 616)
        print(name, check(image))
        (out / (name + ".v3d")).write_bytes(image)
        if name in ORIGINALS:
            (out / (name + ".gemutrace")).write_bytes(restore(name, image))


if __name__ == "__main__":
    if sys.argv[1] == "--omit-image":
        omit_image(Path(sys.argv[2]), Path(sys.argv[3]))
    elif sys.argv[1] == "--reshape":
        reshape(Path(sys.argv[2]), Path(sys.argv[3]))
    elif sys.argv[1] == "--check":
        print(check(Path(sys.argv[2]).read_bytes()))
    else:
        out = Path(sys.argv[1])
        out.mkdir(parents=True, exist_ok=True)
        for arg in sys.argv[2:]:
            split(Path(arg), out)
