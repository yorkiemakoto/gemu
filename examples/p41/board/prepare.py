"""Reproduce a P4.1 host fixture or the matching board input, without a compiler."""
import argparse
from functools import lru_cache
import json
from pathlib import Path
import struct
import sys

from plan import RUNS, ROUNDS, order, workloads

HERE = Path(__file__).resolve().parent
DATA = HERE.parent / "data"
sys.path.insert(0, str(HERE.parents[1]))
from p24.prepare import checked, digest, entries
from p24.reference import fixtures

IMAGE = "bd3f002f14a0cafb4894ba713c37b4ff2ee0a495fa9ba161934ca8c82ebbcc06"
BURSTS = ("q6k_gemv_17x512", "pair_add_1003", "stream_n128", "gather_w1024")
GUARD = struct.pack("<I", 0xdeadbeef)


def pack(values, fmt="I"):
    return struct.pack("<%d%s" % (len(values), fmt), *values)


def fnv(blob):
    h = 2166136261
    for byte in blob:
        h = (h ^ byte) * 16777619 & 0xffffffff
    return h


def signal(n, seed):
    return [((i * seed + 3) % 43 - 21) / 16 for i in range(n)]


def quantized(rows, depth):
    # Generate the logical weights first. Only the input encoder needs to
    # understand the packed Q6_K byte layout. The oracle dots the raw values.
    vector = signal(depth, 31)
    data, result = bytearray(), []
    for row in range(rows):
        weights = []
        for b in range(depth // 256):
            scale = (0.5, 0.25, 1.0)[(row + b) % 3]
            scales = [((row + i*3 + b) % 15) - 7 for i in range(16)]
            block = bytearray(192)
            for i in range(256):
                q = (row*7 + i*17 + b*3) % 64
                weights.append((q - 32) * scales[i//16] * scale)
                block[i//128*64 + i%64] |= (q & 15) << (4 * (i//64 % 2))
                block[128 + i//128*32 + i%32] |= (q >> 4) << (2 * (i//32 % 4))
            data.extend(block + struct.pack("<16be", *scales, scale))
        result.append(sum(x*y for x, y in zip(weights, vector)))
    return [bytes(data), pack(vector, "f")], pack(result, "f")


@lru_cache(None)
def series(n):
    return [(i * 37 + 11) % 997 for i in range(n)]


def oracle(c):
    entry, args, width = c["entry"], c["args"], c["words"]
    n, lanes = args[0], c["groups"] * c["local"]
    if entry == "minimal":
        return [], pack(range(n))
    if entry == "q6k_gemv":
        return quantized(*args)
    if entry in ("pair_add", "chunk_sum"):
        x = signal(n, 7)
        if entry == "pair_add":
            y = signal(n, 17)
            return [pack(x, "f"), pack(y, "f")], pack([a+b for a, b in zip(x, y)], "f")
        return [pack(x, "f")], pack([sum(x[i:i+16]) for i in range(0, n, 16)], "f")
    if entry == "chase":
        x = [(5 * i + 1) % width for i in range(width)]
        # Closed form for n LCG steps, including division before reduction.
        factor = 5 ** n
        return [pack(x)], pack([(i*factor + (factor-1)//4) % width for i in range(lanes)])
    if entry in ("chain", "four"):
        x = series(1024)
        result = []
        for v in x[:lanes]:
            values = [v] if entry == "chain" else [v + i for i in range(4)]
            for _ in range(n):
                for k, inc in enumerate((1, 3, 5, 7)):
                    index = k % len(values)
                    values[index] = (args[1] * values[index] + inc) % 65536
            result.append(sum(values))
        return [pack(x)], pack(result)
    x = series(131072)
    if entry == "gather":
        sums = [0] * lanes
        for i in range(n * lanes):
            sums[i % lanes] += x[i * args[2] % width]
        return [pack(x)], pack(sums)
    if entry == "stream":
        if width % lanes:
            raise ValueError("ambiguous writers")
        # Last writer per index, independent of the kernel's order.
        total = n * lanes
        return [pack(x)], pack([x[i] + (i + (total-1-i)//width*width)//lanes
                                 for i in range(min(total, width))])
    raise ValueError(entry)


def buffers(c):
    inputs, out = oracle(c)
    offsets = [64] * (len(inputs)+1)
    capacity = {"minimal": 16, "chain": 1024, "four": 1024,
                "chase": 16, "stream": 131072, "gather": 32768}.get(c["entry"], len(out)//4)
    lengths = [len(x) + 128 for x in inputs] + [capacity*4 + 128]
    if c["entry"] == "chase":
        lengths[0] = 131072*4 + 128
    if c["id"] == "q6k_gemv_17x512":
        offsets, lengths = [4, 8, 12], [8448] * 3

    def frame(i, data):
        pad = lengths[i] - offsets[i] - len(data)
        if pad < 4 or pad % 4:
            raise ValueError("guard overflow")
        return GUARD * (offsets[i]//4) + data + GUARD * (pad//4)

    before = [frame(i, v) for i, v in enumerate(inputs + [b""])]
    after = before[:-1] + [frame(-1, out)]
    if c["id"] == "q6k_gemv_17x512":
        raw, cases = fixtures()
        if (b"".join(before) != raw[-4*8448:-8448] or
                b"".join(after) != cases[-1][-1][:-8448]):
            raise ValueError("P2.5 inputs or result changed")
    return offsets, before, after, out


def trace(c, image, offsets, before, after):
    name = c["entry"].encode()
    n = len(before)
    data = bytearray(b"GEMUTRCE" + pack([1, 71, 2, c["groups"], 1, 1, c["local"],
                     len(name), len(image), len(c["uniforms"]), n, n]))
    data.extend(name + image + pack(c["uniforms"]))
    for i, buf in enumerate(before, 1):
        data.extend(pack([i << 20, len(buf), 3]) + buf)
    for i, (buf, offset) in enumerate(zip(before, offsets), 1):
        data.extend(pack([(i << 20) + offset, len(buf) - offset]))
    return bytes(data) + bytes(8) + b"".join(after)


def materialize(out, freeze=False):
    image = checked(DATA / "p41.v3d", IMAGE)
    kernels = {}
    for name, _, blob in entries(image, 580):
        count = struct.unpack_from("<I", blob, 608)[0]
        code = blob[684:684+count*4]
        kernels[name] = dict(blob_sha256=digest(blob), qpu_sha256=digest(code),
                             instructions=count//2, size=len(blob), fnv=fnv(blob))
    cases = workloads()
    ids = [c["id"] for c in cases]
    slots, indices, payload = [], {}, bytearray()
    for c in cases:
        offsets, before, after, result = buffers(c)
        data = trace(c, image, offsets, before, after)
        c.update(buffers=[], output_bytes=len(result), trace_sha256=digest(data),
                 output_sha256=digest(result), qpu_sha256=kernels[c["entry"]]["qpu_sha256"])
        for i, (offset, buf) in enumerate(zip(offsets, before)):
            key = (i, len(buf))
            if key not in slots:
                slots.append(key)
            sha = digest(buf)
            if sha not in indices:
                indices[sha] = len(payload)
                payload.extend(buf)
            c["buffers"].append(dict(offset=offset, size=len(buf), slot=slots.index(key),
                                     input_sha256=sha, start=indices[sha]))
        if out:
            (out / (c["id"] + ".gemutrace")).write_bytes(data)
    plan = dict(image_sha256=IMAGE, payload_sha256=digest(payload), kernels=kernels,
                runs=list(RUNS), rounds=ROUNDS, bursts=list(BURSTS), cases=cases)
    if freeze:
        with (DATA / "plan.json").open("x") as file:
            json.dump(plan, file, indent=2)
            file.write("\n")
    if plan != json.loads((DATA / "plan.json").read_text()):
        raise ValueError("fixture or plan mismatch")
    if out:
        (out / "payload").write_bytes(payload)
        (out / "p41.v3d").write_bytes(image)
        header(out, plan, ids, slots, len(payload))
    return plan


def header(out, plan, ids, slots, size):
    cases = plan["cases"]

    def row(seq):
        return "{" + ", ".join(map(str, seq)) + "}"

    with (out / "plan.h").open("w") as file:
        def emit(line):
            print(line, file=file)

        emit("enum { CASES=%d, ROUNDS=%d, PAYLOAD=%d, NSLOTS=%d, RUNS=%d };" %
             (len(ids), ROUNDS, size, len(slots), len(RUNS)))
        emit("static const unsigned capacity[] = %s;" % row(n for _, n in slots))
        emit("static const struct config cases[] = {")
        for c in cases:
            k = plan["kernels"][c["entry"]]
            buffers = [row(b[key] for key in ("slot", "start", "offset")) for b in c["buffers"]]
            emit(row([json.dumps(c["entry"]), c["groups"], c["local"], k["size"],
                      str(k["fnv"])+"u", len(buffers), row(buffers), len(c["args"]),
                      len(c["uniforms"]), row(c["uniforms"]), c["output_bytes"]]) + ",")
        emit("};")
        emit("static const unsigned bursts[] = %s;" % row(ids.index(name) for name in BURSTS))
        emit("static const unsigned schedule[RUNS][ROUNDS+2][CASES] = {")
        for run in RUNS:
            emit("{")
            for r in range(-1, ROUNDS + 1):
                emit(row(order(run, r, cases)) + ",")
            emit("},")
        emit("};")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("out", type=Path)
    parser.add_argument("--freeze", action="store_true", help="write a NEW manifest")
    args = parser.parse_args()
    args.out.mkdir()
    plan = materialize(args.out, args.freeze)
    print(len(plan["cases"]), "traces", plan["image_sha256"])
