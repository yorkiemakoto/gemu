"""Replay every P4.1 input and test the archive checks using in-memory faults."""
import copy
import json
from pathlib import Path
import struct
import subprocess
import sys
import zlib

import archive
import interval
from prepare import DATA, materialize
from verify import decode, require


def negative_tests(plan):
    raw = (zlib.decompress((DATA/"A.obs.zlib").read_bytes()) +
           zlib.decompress((DATA/"readback.zlib").read_bytes()))
    info = json.loads((DATA/"capture.json").read_text())["runs"]["A"]

    def reject(fn, *args):
        try:
            fn(*args)
        except ValueError:
            return
        raise AssertionError("accepted an invalid observation")

    for offset, value in ((4, -1), (8, -1), (12, -3), (24, -1), (28, 1), (36, 0)):
        bad = bytearray(raw)
        struct.pack_into("<i", bad, offset, value)
        reject(decode, info, "A", plan, bad)
    reject(decode, info, "A", plan, raw[:-1])
    reject(decode, info, "B", plan, raw)
    bad = copy.deepcopy(info)
    stat = bad["after"]["stat"]
    stat[-1] = stat[-1].replace("timeout 0 ", "timeout 1 ")
    reject(decode, bad, "A", plan, raw)
    data = DATA / "interval"
    info = json.loads((data/"capture.json").read_text())["runs"]["A"]
    raw = bytearray(zlib.decompress((data/"A.zlib").read_bytes()))
    raw[0] ^= 1
    reject(lambda: list(interval.rows("A", info, raw, plan)))


def replay(cli, path, c):
    key, entry = c["id"], c["entry"]
    args = [cli, "diff", path/(key+".gemutrace")]
    plain = subprocess.check_output(args)
    profile, timing = path/(key+".json"), path/(key+".jsonl")
    observed = subprocess.check_output(args + ["--profile", profile, "--timing", timing])
    require(plain == observed and b"bitwise=yes" in plain, key)
    p = json.loads(profile.read_text())
    t = json.loads(timing.read_text())
    require(p["instructions"] == t["issue_cycles"] and p["loads"] == t["loads"] and
            p["stores"] == t["stores"] and t["entry"] == entry, key)
    n = c["args"][0]
    lanes = c["groups"]*c["local"]
    work = lanes*n
    counts = {"minimal": (0, n), "chain": (lanes, lanes), "four": (lanes, lanes),
              "chase": (work, lanes), "gather": (work, lanes), "stream": (work, work),
              "pair_add": (2*n, n), "chunk_sum": (n, (n+15)//16)}
    if entry in counts:
        require((p["loads"], p["stores"]) == counts[entry], key+" memory operations")
    if entry in ("chain", "four"):
        fixed, per_trip = (30, 25) if entry == "chain" else (34, 19)
        require(p["instructions"] == c["groups"]*(fixed + per_trip*n), key+" trip count")
    if key == "q6k_gemv_17x512":
        require((p["instructions"], p["loads"], p["stores"]) == (32428, 15810, 17), key)


if __name__ == "__main__":
    cli, path = map(Path, sys.argv[1:])
    path.mkdir()
    plan = materialize(path)
    archive.verify(DATA, plan)
    negative_tests(plan)
    for case in plan["cases"]:
        replay(cli, path, case)
    print("verified", len(plan["cases"]), "bitwise replays, counters and negative tests")
