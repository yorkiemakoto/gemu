"""Build P2.4 inputs in a private directory. Never change a GPD3 byte."""
import hashlib
from pathlib import Path
import struct
import sys

OPS39 = "00586f9d0213b47cfc0e86036f38fc6fb0f651b6ea1ac40bc3657e967a570498"
OPS55 = "cc20e0edacb93aa97ac535dc00dda697e688cf65751f67ea18a5d7b3cf699df9"
WAVES = "cfac71111349823c32157587e27fabaa0c058d79b4e18cbe73f3fe6d2a0ac489"
KERNELS = "fe39a8d83c9af81efedf8ea607664246ef9e35a8d382c7c6570529cf5eb1f014"
SAMPLES = Path(__file__).resolve().parents[1] / "v3d/kernels.v3d"


def digest(data):
    return hashlib.sha256(data).hexdigest()


def checked(path, expected):
    data = path.read_bytes()
    if digest(data) != expected:
        raise ValueError(f"unexpected digest for {path.name}")
    return data


def entries(data, stride):
    if data[:4] == b"KFAT":
        data = data[40:]  # single arch=71 in each pinned external file
    if data[:4] != b"KVD7":
        raise ValueError("expected a KVD7 module")
    for i in range(struct.unpack_from("<I", data, 16)[0]):
        start = 32 + i * stride
        record = data[start:start+stride]
        offset, size = struct.unpack_from("<II", record, 128)
        yield record[:128].split(b"\0")[0].decode(), record, data[offset:offset+size]


def repackage(selected):
    """The SHM BSP has four pointer ordinal slots. Remove four unused bytes."""
    table = bytearray(struct.pack("<8I", 0x3744564b, 1, 32, 0, len(selected), 0, 0, 0))
    table.extend(bytes(len(selected) * 580))
    for i, (record, blob) in enumerate(selected):
        if len(record) != 584 or struct.unpack_from("<H", record, 166)[0] > 4:
            raise ValueError("entry does not fit SHM BSP")
        start = 32 + i * 580
        table[start:start+580] = record[:450] + record[454:]
        table.extend(bytes(-len(table) % 8))
        struct.pack_into("<I", table, start + 128, len(table))
        table.extend(blob)
    struct.pack_into("<I", table, 12, len(table))
    if [blob for _, _, blob in entries(table, 580)] != [blob for _, blob in selected]:
        raise ValueError("GPD3 changed during repack")
    return table


def convert(src, dst, names):
    """Select entries of a trusted, modern 584-byte raw kudacc sidecar."""
    data = src.read_bytes()
    if len(data) < 32 or struct.unpack_from("<4sIII", data) != (b"KVD7", 1, 32, len(data)):
        raise ValueError("expected a raw KVD7 v1 image")
    count = struct.unpack_from("<I", data, 16)[0]
    if not 1 <= count <= 128:
        raise ValueError("invalid kernel count")
    end = 32 + count * 584
    selected = {}
    for name, record, blob in entries(data, 584):
        start, size = struct.unpack_from("<II", record, 128)
        if start != ((end + 7) & ~7) or len(blob) != size or blob[:4] != b"GPD3":
            raise ValueError("expected current 584-byte KVD7 records")
        end = start + size
        if not names or name in names:
            selected[name] = (record, blob)
    if end != len(data) or set(names) - selected.keys():
        raise ValueError("trailing bytes or missing kernel")
    result = repackage(list(selected.values()))
    with dst.open("xb") as out:
        out.write(result)
    print("SHM", len(selected), digest(result))


def prepare(out, ops39, ops55, waves, sample=b""):
    from reference import fixtures
    legacy = checked(ops39, OPS39)
    sources = [(checked(SAMPLES, KERNELS), {"chunk_sum"}),
               (checked(ops55, OPS55), {"argmax_f32_parts", "atomic_hist"}),
               (checked(waves, WAVES), {"exchange", "tickets"} if sample else {"exchange"})]
    selected = [(record, blob) for data, names in sources
                for name, record, blob in entries(data, 584) if name in names]
    if len(selected) != (5 if sample else 4):
        raise ValueError("missing probe")
    inputs, _ = fixtures(sample)
    out.mkdir()
    for name, data in [("ops.v3d", legacy), ("probes.v3d", repackage(selected)),
                       ("input.bin", inputs)]:
        (out / name).write_bytes(data)
        print(name, len(data), digest(data))


if __name__ == "__main__":
    if sys.argv[1:2] == ["--shm"] and len(sys.argv) >= 4:
        convert(Path(sys.argv[2]), Path(sys.argv[3]), sys.argv[4:])
    elif len(sys.argv) == 5:
        prepare(*map(Path, sys.argv[1:]))
    else:
        sys.exit("usage: prepare.py NEW_DIR OPS39 OPS55 WAVES | --shm RAW584 NEW_FILE [ENTRY ...]")
