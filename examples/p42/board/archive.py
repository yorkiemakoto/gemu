"""Pack sanitized logs, wire records and de-duplicated real readbacks offline."""
import argparse
import hashlib
import json
from pathlib import Path
import re
import zlib

HERE = Path(__file__).resolve().parent
PLAN = HERE.parents[1] / "p41/data/plan.json"
DESIGN = json.loads((HERE/"design.json").read_text())
PILOTS = ("AT1", "BT1", "CT1", "AV1")


def sha(data):
    return hashlib.sha256(data).hexdigest()


def parse(key, lines):
    def one(prefix):
        item, = [s for s in lines if s.startswith(prefix)]
        return item

    header = one("capture=")
    match = re.fullmatch(r"capture=(\w+) common=([01]) page=(\d+) window=(\d+)", header)
    if not match or match[1] != key:
        raise ValueError("wrong capture "+key)
    stats = [[s for s in section if s.startswith(("cl_", "v3d dispatch "))]
             for section in (lines[:lines.index(header)], lines[lines.index(header)+1:])]
    cpu = [json.loads(line[4:]) for line in lines if line.startswith("cpu ")]
    md5, = [line.split()[0] for line in lines if re.fullmatch("[a-f0-9]{32}  "+key, line)]
    log = [s for s in lines if s.startswith(("run=", "clock=", "timer ", "upload ", "PASS "))]
    entry = dict(log=log, before=dict(stat=stats[0]), after=dict(stat=stats[1]),
                 md5=md5, common=bool(int(match[2])), page=int(match[3]), window=int(match[4]))
    if cpu:
        entry["before"]["cpu"], entry["after"]["cpu"] = cpu
    if key[1] == "C":
        entry["ticks"] = [[int(n) for n in s.split()[1:]] for s in lines if s.startswith("tick ")]
    if key == "BT1":
        entry["transitions"] = [s for s in lines if s.startswith("events ")]
    if any(s.startswith("FAIL ") for s in lines):
        raise ValueError("failed process "+key)
    return entry


def save(logs, files, out):
    out.mkdir()
    series = (logs/"series.log").read_text().splitlines()
    stages = {}
    for key in DESIGN["sequence"]:
        stages[key] = series[series.index("BEGIN_"+key)+1:series.index("END_"+key)]
    for key, name in zip(PILOTS, ("trial", "trial2", "ct", "av")):
        stages[key] = (logs/(name+".log")).read_text().splitlines()
        if key == "AV1" and series[0].endswith("  AV1"):
            stages[key].append(series[0])
    meta = dict(runs={}, plan_sha256=sha(PLAN.read_bytes()), files={}, source={})
    for name in ("p41.v3d", "payload", "plan.h", "delay.h", "client.h", "run"):
        data = (files/name).read_bytes()
        meta["files"][name] = dict(sha256=sha(data), md5=hashlib.md5(data).hexdigest())
    for name in ("run.c", "observe.h", "prepare.py", "design.json", "criteria.json", "criteria2.json"):
        meta["source"][name] = sha((HERE/name).read_bytes())
    tails = {}
    for key in (*PILOTS, *DESIGN["sequence"]):
        info = parse(key, stages[key])
        raw = (files/key).read_bytes()
        if hashlib.md5(raw).hexdigest() != info["md5"]:
            raise ValueError("transfer "+key)
        count = int(info["log"][-1].split()[1].split("=")[1])
        extra = 16 if key in ("CT1", "AV1") else 0
        off = (count+extra)*info["window"] + count*40
        body, results = raw[:off], raw[off:]
        info["raw_sha256"] = sha(raw)
        if results:
            digest = sha(results)
            if digest not in tails:
                tails[digest] = key+".result.zlib"
                (out/tails[digest]).write_bytes(zlib.compress(results, 9))
            info["readback"] = tails[digest]
        (out/(key+".obs.zlib")).write_bytes(zlib.compress(body, 9))
        meta["runs"][key] = info
    (out/"capture.json").write_text(json.dumps(meta, indent=2)+"\n")


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    for name in ("logs", "files", "out"):
        p.add_argument(name, type=Path)
    a = p.parse_args()
    save(a.logs, a.files, a.out)
