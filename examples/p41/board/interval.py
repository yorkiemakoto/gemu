"""Independent, fixed inter-call interval test. Never read by the calibration."""
from collections import defaultdict
import csv
from hashlib import md5
import json
from pathlib import Path
from statistics import median, quantiles
import struct
import sys
import zlib

from archive import fingerprint, transfers
from prepare import DATA, HERE, RUNS, digest, materialize
from verify import OBS, decode, record, require

IDS = ("q6k_gemv_17x512", "minimal_0", "chain_2048")
US = (0, 100, 250, 400, 600, 750, 1000)
WAIT = struct.Struct("<3I")
FIELDS = ("run", "round", "block", "within", "id", "target_us", "first", "change",
          "warmup", "wait_ticks", "gap_ticks", "cl_ticks", "period_ticks", "hz")


def blocks(run, plan):
    ids = [c["id"] for c in plan["cases"]]
    for r in range(1, 4):
        def key(pair):
            name, us = pair
            return digest(("delay-v1/%s/%d/%s/%d" % (run, r, name, us)).encode())
        for name, us in sorted(((name, us) for name in IDS for us in US), key=key):
            yield r, ids.index(name), us


def prepare(out, plan):
    with (out / "delay.h").open("x") as f:
        print("static const unsigned blocks[RUNS][63][2] = {", file=f)
        for run in RUNS:
            print("{" + ",".join("{%d,%d}" % (i, t) for _, i, t in blocks(run, plan)) + "},", file=f)
        print("};", file=f)


def rows(run, info, raw, plan):
    seq, wanted, seen = [], [], set()
    for number, (r, index, us) in enumerate(blocks(run, plan), 1):
        for j in range(8):
            wanted.append((r, number, j, us, index not in seen))
            seq.append((us if index in seen else -1, index))
            seen.add(index)
    size = WAIT.size * len(seq)
    data, records = decode(info, run, plan, raw[size:], seq)
    previous, last = None, None
    for k, (_, _, name, ticks, hz) in enumerate(data):
        r, number, j, us, first = wanted[k]
        target, begin, end = WAIT.unpack_from(raw, k*WAIT.size)
        start = OBS.unpack_from(records, k*OBS.size)[-2]
        require(hz == 54000000 and target == us and (previous or 0) <= begin <= end <= start
                and end-begin >= us*54, "invalid interval")
        gap = start-previous if previous is not None else None
        yield (run, r, number, j, name, us, int(first), int(last != name), int(j == 0),
               end-begin, gap, ticks, gap+ticks if gap is not None else None, hz)
        previous, last = start + ticks, name


def save(live, fixtures, out, plan):
    out.mkdir()
    log = (live / "board.log").read_text().splitlines()
    sums = transfers(log)
    meta = dict(board=log, runs={}, sha256={}, source=fingerprint(HERE/"interval/run.c"))
    for f in ("run", "p41.v3d", "payload", "plan.h", "delay.h"):
        data = (fixtures/f).read_bytes()
        if f in sums:
            require(md5(data).hexdigest() == sums[f], "bad transfer")
        meta["sha256"][f] = digest(data)
    for run in RUNS:
        info = record(live, run)
        raw = (live/(run+".out")).read_bytes()
        list(rows(run, info, raw, plan))
        info["raw_sha256"] = digest(raw)
        (out/(run+".zlib")).write_bytes(zlib.compress(raw, 9))
        meta["runs"][run] = info
    (out/"capture.json").write_text(json.dumps(meta, indent=2)+"\n")


def report(path, plan, out=None):
    meta = json.loads((path/"capture.json").read_text())
    sums = transfers(meta["board"])
    require(meta["sha256"]["p41.v3d"] == plan["image_sha256"] and
            meta["sha256"]["payload"] == plan["payload_sha256"], "interval stimuli")
    records = []
    for run in RUNS:
        raw = zlib.decompress((path/(run+".zlib")).read_bytes())
        info = meta["runs"][run]
        require(digest(raw) == info["raw_sha256"] and
                md5(raw).hexdigest() == sums[run+".out"], "interval archive")
        records.extend(rows(run, info, raw, plan))
    if out:
        with out.open("x", newline="") as f:
            writer = csv.writer(f, lineterminator="\n")
            writer.writerow(FIELDS)
            writer.writerows(records)
    print(len(records), "calls including warmups")
    print("case target gap CL(Q1 median Q3) period A B C near_1x/2x/3x/4x total/63")
    groups = defaultdict(list)
    for row in records:
        if not row[8]:
            groups[row[4], row[5]].append(row)
    for name in IDS:
        for us in US:
            group = groups[name, us]
            require(len(group) == 63, "missing interval")
            cl = [r[11]/54 for r in group]
            q1, _, q3 = quantiles(cl, method="inclusive")
            periods = [r[12]/54 for r in group]
            hits = [sum(abs(p-978*i) <= 10 for p in periods) for i in range(1, 5)]
            stats = [median(r[10]/54 for r in group), q1, median(cl), q3, median(periods)]
            stats += [median(r[11]/54 for r in group if r[0] == run) for run in RUNS]
            print(name, us, *(f"{v:.2f}" for v in stats), "/".join(map(str, hits)), sum(hits))


if __name__ == "__main__":
    args = sys.argv[1:]
    plan = json.loads((DATA/"plan.json").read_text())
    if args[:1] == ["--prepare"]:
        out = Path(args[1])
        out.mkdir()
        prepare(out, materialize(out))
    elif args[:1] == ["--save"]:
        live, fixtures, out = map(Path, args[1:])
        save(live, fixtures, out, plan)
        report(out, plan)
    elif args[:1] == ["--report"]:
        report(DATA/"interval", plan, Path(args[1]) if len(args) == 2 else None)
    else:
        live, run = Path(args[0]), args[1]
        print("verified", run, len(list(rows(run, record(live, run),
                                          (live/(run+".out")).read_bytes(), plan))), "intervals")
