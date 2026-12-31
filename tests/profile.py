"""Check the profiler against hand counts and an independent LRU stack."""
from collections import Counter
import csv
import json
from pathlib import Path
import struct
import subprocess
import sys
import tempfile

examples = Path(__file__).resolve().parents[1] / "examples"


def check(test, message):
    if not test:
        raise ValueError(message)


def invoke(*args, code=0):
    r = subprocess.run([cli, *args], capture_output=True)
    check(r.returncode == code, (args, r.returncode, r.stderr[-300:]))
    return r.stdout, r.stderr


def independent(profile, rows):
    # A literal most-recent-first stack. Rank counts distinct other lines.
    stack, histogram, pcs = [], Counter(), Counter()
    for row in rows:
        address = int(row["address"])
        line = address // profile["line_size"]
        if line in stack:
            histogram[str(stack.index(line))] += 1
            stack.remove(line)
        stack.insert(0, line)
        pcs[row["pc"], row["op"]] += 1
    check(histogram == profile["reuse_distance"], "stack distance")
    check(len(stack) == profile["cold"] == profile["unique_lines"], "cold lines")
    check(len({r["address"] for r in rows}) == profile["unique_addresses"], "addresses")
    for op in ("load", "store", "atomic"):
        n = sum(r["op"] == op for r in rows)
        check(profile[op+"s"] == n and profile[op+"_bytes"] == 4*n, op)
        for pc, info in profile["pcs"].items():
            check(info[op+"s"] == pcs[pc, op], (op, pc))
    for key in ("instructions", "branches", "alu_slots", "active_lanes",
                "arithmetic_slots", "arithmetic_lanes"):
        check(profile[key] == sum(pc[key] for pc in profile["pcs"].values()), key)
    check(profile["lane_capacity"] == 16*profile["alu_slots"], "capacity")
    u = profile["active_lanes"] / (profile["lane_capacity"] or 1)
    check(abs(profile["utilization"]-u) < 1e-10, "utilization")


def profiled(*args, line=64):
    with tempfile.TemporaryDirectory() as folder:
        path = Path(folder)
        csv_path, stats = path / "events", path / "profile"
        before, after = [], []
        if args[0] in ("replay", "diff"):
            before = ["--dump", path / "a"]
            after = ["--dump", path / "b"]
        expected = invoke(*args, *before)
        check(invoke(*args, *after, "--profile", stats, "--events", csv_path,
                     "--line-size", str(line)) == expected, "changed output or trace")
        if before:
            check(before[-1].read_bytes() == after[-1].read_bytes(), "changed replay")
        profiles = [json.loads(s) for s in stats.read_text().splitlines()]
        with csv_path.open() as f:
            events = list(csv.DictReader(f))
        for n, profile in enumerate(profiles, 1):
            check(profile["dispatch"] == n and profile["line_size"] == line, "configuration")
            independent(profile, [e for e in events if int(e["dispatch"]) == n])
        return profiles, events


def micro(code, uniforms, buffer, local=16, line=64):
    sw, nop = 0x38203186bb03f000, 0x38003186bb03f000
    words = code + [sw, sw, nop, sw, nop, nop]
    with tempfile.TemporaryDirectory() as tmp:
        raw = Path(tmp) / "kernel"
        raw.write_bytes(struct.pack("<%dQ" % len(words), *words))
        options = [x for v in uniforms for x in ("--uniform", hex(v))]
        profiles, rows = profiled("v3d", "run", raw, *options, "--local", str(local),
                                  "--buffer", buffer, line=line)
        return profiles[0], rows


def test():
    lanes = ["v3d", "run", examples / "v3d/lanes.bin", "--uniform", "4096", "--buffer", "4096:16"]
    for n in (15, 16, 17):
        (p,), rows = profiled(*lanes, "--local", str(n))
        waves = (n+15)//16
        check(len(rows) == n == p["stores"] and p["instructions"] == 11*waves, "tail")
        check(p["active_lanes"] == n*4 and p["arithmetic_lanes"] == n, "dual issue")
        check(p["pcs"]["1"]["alu_slots"] == 2*waves, "slot count")
        check(p["reuse_distance"] == {"0": n-1}, "one line")
    eidx, shift, response = 0x39816184bb03f002, 0x39e021867c03f102, 0x38833186bb03f000
    push, write = 0x39e07186b703f100, 0x3800318bf903f103
    p, rows = micro([eidx, shift, push, write, 0x3808318c3803f146],
                    [0x4000], "0x4000:1")
    check(p["stores"] == 1 and rows[0]["lane"] == "0" and
          p["pcs"]["4"]["active_lanes"] == 1, "masked store")
    p, _ = micro([eidx, push, 0x39d80248f9103083], [0], "0x4000:1")
    check(p["pcs"]["2"]["active_lanes"] == 16, "complementary predicates")
    p, rows = micro([eidx, shift, 0x3800318d3803f146, response, 0x38837186bb03f000],
                    [0x403c, 0xfffffffa], "0x403c:2", 1)
    check(p["cold"] == p["loads"] == 2 and p["load_bytes"] == 8, "cross-line vector")
    p, rows = micro([eidx, 0x3800318df903f143, response], [0x1000, 0xffffffc7], "4096:1", 17)
    check(p["atomics"] == 17 and p["stores"] == p["loads"] == 0, "RMW double count")
    check([int(r["old"]) for r in rows] == list(range(17)), "atomic order")
    for sequence in ([0, 0, 1, 0, 2, 1, 2], [(i*i+17*i) % 83 for i in range(600)]):
        p, _ = micro([eidx, 0x3800318cf903f143, response] * len(sequence),
                     [0x4000+i*16 for i in sequence], "0x4000:400", 1, 16)
        if len(sequence) == 7:
            check(p["cold"] == 3 and p["reuse_distance"] == {"0": 1, "1": 2, "2": 1},
                  "A A B A C B C")
    nop = 0x38003186bb03f000
    p, _ = micro([0x39c02185f903f0c3, 0x39e061853c03f141,
                  0x02ffffddff001000, nop, nop, nop], [], "4096:1")
    check(p["instructions"] == 22 and p["branches"] == 3, "taken and untaken")
    for opts in ([], ["--reverse"]):
        (p,), rows = profiled("replay", examples / "p23/tickets.gemutrace", "--trace", *opts)
        check(p["atomics"] == 518 and p["stores"] == 518, "tickets")
        check(p["schedule"] == ("reverse64" if opts else "forward8"), "schedule")
    (p,), _ = profiled("diff", examples / "p2/pi.gemutrace", line=32)
    check((p["instructions"], p["loads"], p["stores"]) == (2099, 2006, 1003), "pair_add")
    profiles, _ = profiled("v3d", "run", examples / "v3d/kernels.v3d",
                           "--entry", "chunk_sum", "--check", "sum")
    check(len(profiles) == 3 and all(p["cold"] for p in profiles), "pass boundaries")
    with tempfile.TemporaryDirectory() as tmp:
        f = Path(tmp) / "profile"
        for n in ("0", "3", "12", "8192", "16x"):
            invoke(*lanes, "--profile", f, "--line-size", n, code=1)
        invoke(*lanes, "--line-size", "16", code=1)
        f.write_text("keep")
        invoke(*lanes, "--events", f, code=1)
        check(f.read_text() == "keep", "clobbered event file")


if __name__ == "__main__":
    cli = Path(sys.argv[1]).resolve()
    test()
