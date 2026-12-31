"""Verify the exact P2.3 client inputs, Pi output and optional offline replay."""
from pathlib import Path
import argparse
import struct
import subprocess
import tempfile

from prepare import IMAGES, digest

GUARD = 0xdeadbeef


def require(ok, why):
    if not ok:
        raise ValueError(why)


def reference(name):
    """Return grid, scalars, and (permissions, before, after) per logical BO."""
    def guarded(data, count):
        return [GUARD] + data + [GUARD]*(count-len(data)+1)

    def bo(access, output, count=384, initial=None):
        return (access, guarded(initial or [], count), guarded(output, count))

    n = 259
    grid, params = (3, 1, 1, 128), [n, 128]
    if name == "fence_probe":
        p = [3*i+1 for i in range(n)]
        q = [p[i ^ 1] if (i ^ 1) < n else p[i] for i in range(n)]
        return grid, params, [bo(1, [], 1), bo(3, p), bo(2, q)]
    if name == "atomic_hist":
        x = [(i//4) % 8 if i % 4 == 0 else 0 for i in range(1024)]
        bins = [x[:1003].count(i) for i in range(8)]
        return (8, 1, 1, 128), [1003, 128], [bo(1, [], 1024, x), bo(3, bins, 8, [0]*8)]
    if name == "exchange":
        a = [7*i+3 for i in range(384)]
        b = [a[i ^ 16]+5 for i in range(384)]
        c = [b[i ^ 64] for i in range(n)]
        return grid, params, [bo(3, a), bo(3, b), bo(2, c)]
    if name == "tickets":
        return grid, params, [bo(3, [11+n, 17+3*n], 2, [11, 17]),
                              bo(2, list(range(11, 11+n))),
                              bo(2, list(range(17, 17+3*n, 3)))]
    if name == "coords":
        xyz = [x + 256*y + 65536*z for z in range(4) for y in range(4) for x in range(16)]
        return (2, 2, 2, 32), [253, 2, 2, 8, 2, 2], [bo(2, xyz[:253], 256)]
    raise ValueError("unknown fixture")


def words(data):
    return list(struct.unpack("<%dI" % (len(data)//4), data))


def verify(path, gemu):
    data = path.read_bytes()
    version, arch, source, x, y, z, local, length, size, count, bos, bindings = words(data[8:56])
    require(data[:8] == b"GEMUTRCE" and (version, arch, source) == (1, 71, 1), "header")
    name = data[56:56+length].decode()
    pos = 56+length
    require(digest(data[pos:pos+size]) == IMAGES[name], "image digest")
    pos += size
    grid, params, buffers = reference(name)
    require((x, y, z, local) == grid and bos == bindings == len(buffers), "geometry or BO count")
    require(words(data[pos:pos+4*count]) == params, "scalars")
    pos += 4*count
    pointers = []
    for i, (access, before, _) in enumerate(buffers):
        base, size, flags = words(data[pos:pos+12])
        pos += 12
        require((base, flags) == ((i+1)*65536, access), "BO base or flags")
        require(words(data[pos:pos+size]) == before, "pre-dispatch buffer")
        pointers.extend([base+4, size-4])
        pos += size
    require(words(data[pos:pos+8*bindings+8]) == pointers + [0, 0], "bindings or completion")
    pos += 8*bindings+8

    def compare(layer, result):
        offset = 0
        for i, (access, _, expected) in enumerate(buffers):
            if not access & 2:
                continue
            got = result[offset:offset+len(expected)]
            if name == "tickets" and i > 0:
                got[1:1+params[0]] = sorted(got[1:1+params[0]])
            if got != expected:
                bad = [(j, a, b) for j, (a, b) in enumerate(zip(got, expected)) if a != b]
                raise ValueError(f"{name} {layer} BO {i} mismatches={len(bad)} {bad[:3]}")
            if name == "atomic_hist":
                require(sum(got[1:-1]) == params[0], "atomic total")
                print(layer, "bins", got[1:-1], "sum", sum(got[1:-1]))
            offset += len(expected)
        require(offset == len(result), "output size")
        print(name, layer, "words", offset, "guards=ok error=0",
              "old-value permutations" if name == "tickets" else "bitwise")

    compare("Pi", words(data[pos:]))
    if gemu:
        with tempfile.TemporaryDirectory() as temp:
            mode = "replay" if name == "tickets" else "diff"
            dumps = []
            for run, opts in enumerate([[], [], ["--reverse"]]):
                dump = Path(temp) / str(run)
                subprocess.run([gemu, mode, path, "--dump", dump] + opts, check=True)
                dumps.append(dump.read_bytes())
                compare("reverse" if opts else "GEMU", words(dumps[-1]))
            require(dumps[0] == dumps[1], "non-reproducible schedule")
            if name == "tickets":
                require(dumps[0] != dumps[2], "schedule did not change ticket order")
            if name in ("atomic_hist", "tickets"):
                # Flip only the first counter in a copy. diff must identify
                # an actual TMU writer, even for read-modify-write traffic.
                changed = bytearray(data)
                changed[pos+4] ^= 1
                damaged = Path(temp) / "changed.gemutrace"
                damaged.write_bytes(changed)
                bad = subprocess.run([gemu, "diff", damaged], capture_output=True, text=True)
                require(bad.returncode == 2 and "last GEMU writer" in bad.stderr and
                        "lane=" in bad.stderr and "pc=" in bad.stderr, "atomic diff diagnostic")


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--gemu")
    parser.add_argument("traces", type=Path, nargs="+")
    args = parser.parse_args()
    for trace in args.traces:
        verify(trace, args.gemu)
