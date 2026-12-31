"""Save or verify raw board evidence. The three identical readbacks share one file."""
import argparse
from hashlib import md5
import json
from pathlib import Path
import zlib

from prepare import DATA, HERE, ROUNDS, RUNS, digest, materialize
from verify import decode, record, require, table


def fingerprint(path):
    return digest(path.read_bytes())


def transfers(lines):
    require("raspberry-pi5-2g" in lines[0] and
            lines[1] == "3884187bdc95da5209a11bdf05ee8a5a  /lib/kuda/ops.v3d" and
            lines[-1] == "removed directory, installed image unchanged", "board identity/cleanup")
    return {name: value for value, name in (line.split() for line in lines[2:-1])}


def save(live, fixtures, out, plan):
    out.mkdir()
    log = (live / "board.log").read_text().splitlines()
    sums = transfers(log)
    files = ("run", "payload", "p41.v3d")
    for f in files:
        require(md5((fixtures / f).read_bytes()).hexdigest() == sums[f], "transfer " + f)
    require(fingerprint(fixtures/"p41.v3d") == plan["image_sha256"] and
            fingerprint(fixtures/"payload") == plan["payload_sha256"], "wrong inputs")
    meta = dict(board=log, runs={}, plan_sha256=fingerprint(DATA/"plan.json"),
                sha256={f: fingerprint(fixtures / f) for f in files + ("plan.h",)},
                source_sha256={f: fingerprint(HERE / f) for f in ("run.c", "probe.cu", "Makefile")})
    common = None
    records = []
    for run in RUNS:
        raw = (live / (run+".out")).read_bytes()
        require(md5(raw).hexdigest() == sums[run+".out"], "readback transfer")
        info = record(live, run)
        rows, obs = decode(info, run, plan, raw)
        info["raw_sha256"] = digest(raw)
        meta["runs"][run] = info
        (out / (run+".obs.zlib")).write_bytes(zlib.compress(obs, 9))
        results = raw[len(obs):]
        require(common is None or results == common, "different readbacks")
        common = results
        records.extend(rows)
    (out / "readback.zlib").write_bytes(zlib.compress(common, 9))
    (out / "capture.json").write_text(json.dumps(meta, indent=2)+"\n")
    for name, text in tables(records):
        (out / name).write_text(text)


def tables(rows):
    yield "samples.csv", table(row for row in rows if 1 <= row[1] <= ROUNDS)
    yield "startup.csv", table(row for row in rows if row[1] <= 0)
    yield "bursts.csv", table(row for row in rows if row[1] > ROUNDS)


def verify(path, plan):
    if path == DATA:
        files = json.loads((DATA / "provenance.json").read_text())["files"]
        for name, sha in files.items():
            require(fingerprint(DATA / name) == sha, "archive digest " + name)
    meta = json.loads((path / "capture.json").read_text())
    require(meta["plan_sha256"] == fingerprint(DATA / "plan.json") and
            meta["sha256"]["p41.v3d"] == plan["image_sha256"] and
            meta["sha256"]["payload"] == plan["payload_sha256"], "wrong plan")
    sums = transfers(meta["board"])
    common = zlib.decompress((path / "readback.zlib").read_bytes())
    records = []
    for run in RUNS:
        info = meta["runs"][run]
        raw = zlib.decompress((path / (run+".obs.zlib")).read_bytes()) + common
        require(digest(raw) == info["raw_sha256"] and
                md5(raw).hexdigest() == sums[run+".out"], "wrong raw file")
        rows, _ = decode(info, run, plan, raw)
        records.extend(rows)
    for name, text in tables(records):
        require(text == (path / name).read_text(), "table mismatch " + name)
    print("verified", len(records), "calls,", len(common), "readback bytes per run")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--save", type=Path, nargs=3, metavar=("LIVE", "FIXTURES", "NEW_DIR"))
    args = parser.parse_args()
    plan = materialize(None)
    if args.save:
        save(*args.save, plan)
    verify(args.save[2] if args.save else DATA, plan)
