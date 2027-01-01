"""Independent pre-read experiment. The original data and estimators are read-only."""
import hashlib
import importlib.util
import json
from pathlib import Path
import struct
import sys
import zlib

HERE = Path(__file__).resolve().parent


def module(name):
    spec = importlib.util.spec_from_file_location("p42_"+name, HERE.parent/(name+".py"))
    m = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(m)
    return m


base = module("verify")
DATA = base.DATA / "entry"
DESIGN = json.loads((HERE/"design.json").read_text())
PAIR = struct.Struct("<6I")
require, sha = base.require, base.sha


def decode(key, info, raw):
    seq = list(base.schedule(key))
    handles, _ = base.check_log(key, info, seq, entry=True)
    require(info["window"] == PAIR.size and key in DESIGN["sequence"], "unexpected entry process")
    pos = PAIR.size*len(seq)
    rows, last = [], 0
    for j, (i, r, rnd, _, _, _) in enumerate(seq):
        c = base.CASES[i]
        wire, idx, h, *rc, a, n = base.OBS.unpack_from(raw, pos)
        pos += base.OBS.size
        require((wire, idx, h) == (r, i, handles[c["entry"]]) and rc == [0]*5,
                "status, job or handle")
        require(last <= a and n and a+n < 2**32, "call times")
        row = dict(run=key[0], id=c["id"], mode="steady", probe=key[2] == "1", seq=j,
                   round=rnd, warmup=rnd <= 0, delay_us=0, hz=54000000, start=a, end=a+n,
                   common=info["common"])
        pre = PAIR.unpack_from(raw, j*PAIR.size)
        if not row["probe"]:
            require(not any(pre), "unexpected entry measurement in control")
        else:
            require(last <= pre[1], "pre-read overlaps preceding call")
        base.clock_pair(row, pre, "pre", 0)
        last = a+n
        rows.append(row)
    for c in base.CASES:
        end = pos+c["output_bytes"]
        require(sha(raw[pos:end]) == c["output_sha256"], "entry readback "+c["id"])
        pos = end
    require(pos == len(raw), "extra bytes")
    return rows


def records(path=DATA):
    if path == DATA:
        base.verify_pins()
    meta = json.loads((path/"capture.json").read_text())
    for file, digest in ((base.DATA/"capture.json", DESIGN["original_sha256"]),
                         (HERE.parents[1]/"replication.json", DESIGN["replication_sha256"]),
                         (base.P41/"plan.json", DESIGN["plan_sha256"]),
                         (HERE/"design.json", meta["design_sha256"]),
                         (HERE/"build.py", meta["build_sha256"])):
        require(sha(file.read_bytes()) == digest, "wrong source "+file.name)
    require(meta["files"]["p41.v3d"] == base.PLAN["image_sha256"] and
            meta["files"]["payload"] == base.PLAN["payload_sha256"] and
            list(meta["runs"]) == DESIGN["sequence"], "entry inputs and schedule")
    results = zlib.decompress((path/"readback.zlib").read_bytes())
    rows = []
    for key, info in meta["runs"].items():
        raw = zlib.decompress((path/(key+".obs.zlib")).read_bytes()) + results
        require(sha(raw) == info["raw_sha256"] and hashlib.md5(raw).hexdigest() == info["md5"],
                "bad entry transfer "+key)
        rows.extend(decode(key, info, raw))
    return rows


def save(logs, path):
    archive = module("archive")
    files = logs/"jobs"
    path.mkdir()
    meta = dict(runs={}, files={}, design_sha256=sha((HERE/"design.json").read_bytes()),
                build_sha256=sha((HERE/"build.py").read_bytes()))
    for name in ("p41.v3d", "payload", "run", "run.c", "client.h", "plan.h"):
        data = (files/name).read_bytes()
        if name in ("p41.v3d", "payload", "run"):
            require(data == (files/(name+".back")).read_bytes(), "upload "+name)
        meta["files"][name] = sha(data)
    lines = (logs/"series.log").read_text().splitlines()
    common = None
    for key in DESIGN["sequence"]:
        info = archive.parse(key, lines[lines.index("BEGIN_"+key)+1:lines.index("END_"+key)])
        raw = (files/key).read_bytes()
        rows = decode(key, info, raw)
        info["raw_sha256"] = sha(raw)
        meta["runs"][key] = info
        pos = len(rows)*(PAIR.size+base.OBS.size)
        require(common is None or common == raw[pos:], "divergent results")
        common = raw[pos:]
        (path/(key+".obs.zlib")).write_bytes(zlib.compress(raw[:pos], 9))
    (path/"readback.zlib").write_bytes(zlib.compress(common, 9))
    (path/"capture.json").write_text(json.dumps(meta, indent=2)+"\n")


if __name__ == "__main__":
    dest = DATA
    if len(sys.argv) > 1:
        src, dest = map(Path, sys.argv[1:])
        save(src, dest)
    rows = records(dest)
    print(len(rows), "entry calls,", sum(not r["warmup"] and r["probe"] for r in rows),
          "steady pre-read")
