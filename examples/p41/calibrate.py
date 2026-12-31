"""Fit or independently score synchronous Pi 5 call estimates offline."""
import argparse
import csv
import hashlib
import json
import math
from pathlib import Path
import re
from statistics import mean, median
import struct
import subprocess

from fit import train
from board.plan import ROUNDS, RUNS, workloads

STEADY = range(1, ROUNDS + 1)
BURST = range(ROUNDS + 2, 2 * ROUNDS + 2)
PHASES = {"first": (-1,), "steady": STEADY, "burst": BURST}


def require(ok, why):
    if not ok:
        raise ValueError(why)


def sha(data):
    return hashlib.sha256(data).hexdigest()


def save(path, obj):
    path.write_text(json.dumps(obj, indent=2, allow_nan=False) + "\n")


def observations(path, cases, rounds, fitting=False):
    missing = {(key, run, r) for key in cases for run in RUNS for r in rounds}
    samples = {key: [] for key, c in cases.items() if not fitting or c["split"] == "train"}
    with path.open(newline="") as f:
        reader = csv.DictReader(f)
        require(reader.fieldnames == ["run", "round", "id", "ticks", "hz"], "unexpected columns")
        for row in reader:
            key, run, r = row["id"], row["run"], int(row["round"])
            require(None not in row and (key, run, r) in missing, "duplicate or unexpected sample")
            missing.remove((key, run, r))
            if key not in samples:
                continue  # Only check the schedule. Do not parse holdout timings during fitting.
            ticks = int(row["ticks"])
            require(0 < ticks < 2**32 and int(row["hz"]) == 54000000, "invalid timer sample")
            samples[key].append((run, r, ticks))
    require(not missing, "incomplete sample matrix")
    return {k: sorted(v) for k, v in samples.items()}


def load(data, fitting):
    plan = json.loads((data / "plan.json").read_text())
    cases = {}
    spec = workloads()
    require(len(plan["cases"]) == len(spec), "incomplete workload plan")
    for c, expected in zip(plan["cases"], spec):
        require(all(c[k] == value for k, value in expected.items()), "workload plan changed")
        key = c["id"]
        require(re.fullmatch(r"[A-Za-z0-9_-]+", key) and key not in cases and c["family"]
                and c["split"] in ("train", "holdout"), "invalid case plan")
        cases[key] = c
    require({c["split"] for c in cases.values()} == {"train", "holdout"}, "missing split")
    samples = observations(data / "samples.csv", cases, STEADY, fitting)
    if not fitting:
        first = observations(data / "startup.csv", cases, [-1, 0])
        burst_cases = {key: cases[key] for key in plan["bursts"]}
        bursts = observations(data / "bursts.csv", burst_cases, range(ROUNDS + 1, BURST.stop))
        for key in samples:
            samples[key] += first[key] + bursts.get(key, [])
    return [(cases[key], values) for key, values in samples.items()]


def replay(cli, fixtures, out, case, config):
    key = case["id"]
    trace = fixtures / (key + ".gemutrace")
    data = trace.read_bytes()
    digest = sha(data)
    require(digest == case["trace_sha256"], "trace digest mismatch: " + key)
    x, y, z, local, name, image, count = struct.unpack_from("<7I", data, 20)
    require(count <= 64, "excess uniforms")
    uniforms = struct.unpack_from(f"<{count}I", data, 56 + name + image)
    require([x, y, z] == [case["groups"], 1, 1] and local == case["local"]
            and list(uniforms) == case["uniforms"], "shape or arguments changed: " + key)
    report = out / (key + ".jsonl")
    args = [cli, "diff", trace, "--timing", report, "--timing-repeat", "2",
            "--timing-set", "keep_cache=1"]
    if config:
        args += ["--timing-sync", config]
    result = subprocess.run(args, check=True, stdout=subprocess.PIPE, text=True)
    first, warm = map(json.loads, report.read_text().splitlines())
    require("bitwise=yes" in result.stdout, "missing diff evidence: " + key)
    for i, s in enumerate([first, warm], 1):
        require(s["entry"] == case["entry"] and s["model"] == "gemu-p4-v1"
                and s["schedule"] == "forward8" and s["repetition"] == i
                and s["waves"] == x*y*z*(local//16) and s["issue_cycles"] > 0
                and s["transactions"] == sum(s["l1"][k] for k in ("hits", "misses", "merged")),
                "inconsistent execution: " + key)
    require(all(first[k] == warm[k] for k in ("issue_cycles", "loads", "stores", "transactions")),
            "inconsistent repetition: " + key)
    return digest, first, warm


def fingerprint(rows):
    # Include the actual fitted rows, not a digest of the entire (mixed) CSV.
    records = []
    for row in rows:
        if row["split"] == "train":
            warm = row["warm"]
            counters = {k: v for k, v in warm.items() if isinstance(v, int)}
            records.append(dict(id=row["id"], family=row["family"], trace=row["digest"],
                                samples=[s for s in row["samples"] if s[1] in STEADY], hz=54000000,
                                config=warm["config"], counters=counters))
    return sha(json.dumps(records, sort_keys=True, separators=(",", ":")).encode())


def measure(row, phase, run=None):
    return [ticks / 54 for name, r, ticks in row["samples"]
            if (run is None or run == name) and r in PHASES[phase]]


def distribution(times):
    mid = median(times)
    return dict(n=len(times), median_us=mid, mad_us=median(abs(t-mid) for t in times),
                min_us=min(times), max_us=max(times), p90_us=sorted(times)[math.ceil(.9*len(times))-1])


def score(rows, phase, model, flat):
    details = []
    for row in rows:
        times = measure(row, phase)
        target = median(times)
        s = row[model]
        e = s["sync"]
        result = dict(id=row["id"], family=row["family"], **distribution(times),
                      runs={run: distribution(measure(row, phase, run)) for run in RUNS},
                      waves=s["waves"], issues=s["issue_cycles"], transactions=s["transactions"],
                      l1_misses=s["l1"]["misses"], l2_misses=s["l2"]["misses"],
                      dram_bytes=s["dram_read_bytes"] + s["dram_write_bytes"], cycles=s["cycles"],
                      modeled_us=s["modeled_us"], stall_dependency=s["stall_dependency"],
                      stall_memory=s["stall_memory"], dram_busy_cycles=s["dram_busy_cycles"],
                      fixed_us=e["fixed_us"], compute_us=e["compute_us"], memory_us=e["memory_us"],
                      transfer_us=e["transfer_us"])
        for name, pred in [("flat", flat), ("reference", e["reference_us"]), ("sync", e["total_us"])]:
            result[name + "_us"] = pred
            result[name + "_percent"] = 100 * (pred / target - 1)
        details.append(result)
    metrics = {}
    for name in ("flat", "reference", "sync"):
        err = sorted((abs(d[name + "_percent"]), d["id"]) for d in details)
        metrics[name] = dict(mae_us=mean(abs(d[name + "_us"] - d["median_us"]) for d in details),
                             median_ape=median(v for v, _ in err),
                             p90_ape=err[math.ceil(0.9 * len(err)) - 1][0],
                             worst_ape=err[-1][0], worst_id=err[-1][1])
    return dict(metrics=metrics, cases=details)


def run(args):
    fitting = args.mode == "fit"
    inputs = load(args.data, fitting)
    args.out.mkdir()
    rows = []
    for case, samples in inputs:
        digest, first, warm = replay(args.gemu.resolve(), args.fixtures, args.out, case, args.config)
        row = dict(id=case["id"], split=case["split"], family=case["family"], digest=digest,
                   first=first, warm=warm, samples=samples)
        row["us"] = median(measure(row, "steady"))
        rows.append(row)
    checksum = fingerprint(rows)
    if fitting:
        params, folds = train(rows)
        config = "gemu-p41-sync-v1\ntrain_sha256=" + checksum + "\n"
        config += "".join(f"{k}={v}\n" for k, v in params.items())
        (args.out / "pi5.sync").write_text(config)
        save(args.out / "fit.json", dict(train_sha256=checksum, params=params, **folds))
        print(config, "family CV MAPE (%)", folds["selected"]["mape"])
        return
    require(all(row[phase]["sync"]["train_sha256"] == checksum
                for row in rows for phase in ("first", "warm")), "training fingerprint mismatch")
    flat = median(row["us"] for row in rows if row["split"] == "train")
    report = dict(train_sha256=checksum, config_sha256=sha(args.config.read_bytes()))
    bursts = [row for row in rows if measure(row, "burst")]
    report["burst_retained"] = score(bursts, "burst", "warm", flat)
    for split in ("train", "holdout"):
        cases = [r for r in rows if r["split"] == split]
        for phase, model in (("first", "first"), ("steady", "warm"), ("steady", "first")):
            key = f"{split}_{phase}_" + ("retained" if model == "warm" else "empty")
            report[key] = score(cases, phase, model, flat)
            print(key, json.dumps(report[key]["metrics"], indent=2))
    save(args.out / "score.json", report)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("mode", choices=["fit", "score"])
    parser.add_argument("gemu", type=Path)
    parser.add_argument("fixtures", type=Path)
    parser.add_argument("out", type=Path, help="new output directory")
    parser.add_argument("--data", type=Path, default=Path(__file__).resolve().parent / "data")
    parser.add_argument("--config", type=Path, help="frozen .sync file (score only)")
    options = parser.parse_args()
    if bool(options.config) != (options.mode == "score"):
        parser.error("--config is required only for score")
    try:
        run(options)
    except (ValueError, OSError, KeyError, TypeError, struct.error, subprocess.CalledProcessError) as error:
        parser.exit(1, f"P4.1: {error}\n")
