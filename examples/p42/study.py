"""Verify P4.2 samples offline, refit on training cases or score frozen predictions."""
import argparse
from collections import defaultdict
import hashlib
import json
from pathlib import Path
from statistics import mean, median
import struct
import subprocess
import sys

from evidence import compare, derive, distribution, group, snapshots
from model import HERE, OBS, baseline, estimate, fingerprint, paced, require, validate
from train import eligible, train

P41 = HERE.parent / "p41"
sys.path.insert(0, str(P41))
import calibrate as p41


def archive():
    # Keep the prediction interface independent of all board code.
    sys.path.insert(0, str(HERE.parent))
    sys.path.insert(0, str(HERE / "board"))
    from p42.board import verify
    return verify


def plan():
    path = P41 / "data/plan.json"
    require(hashlib.sha256(path.read_bytes()).hexdigest() == OBS["plan_sha256"] and
            hashlib.sha256((P41 / "pi5.sync").read_bytes()).hexdigest() == OBS["sync_sha256"],
            "P4.1 inputs changed")
    return json.loads(path.read_text())["cases"]


def samples(records, fitting):
    ids = {c["id"] for c in plan() if not fitting or c["split"] == "train"}
    by_case = defaultdict(list)
    for r in records:
        if (r["mode"] == "steady" and r["probe"] and not r["warmup"] and
                r["round"] > 0 and r["id"] in ids):
            by_case[r["id"]].append(r)
    require(set(by_case) == ids, "incomplete case set")
    expected = [(run, i) for run in "ABC" for i in range(1, 22)]
    for rows in by_case.values():
        rows.sort(key=lambda r: (r["run"], r["round"]))
        require([(r["run"], r["round"]) for r in rows] == expected, "incomplete training matrix")
    return by_case


def case(spec, stats, rows, variant):
    t = [r["times"] for r in rows]
    return dict(id=spec["id"], family=spec["family"], split=spec["split"],
                trace=spec["trace_sha256"], stats=stats, sync=baseline(stats),
                calls=[d["call"] for d in t],
                phase=[(d["pre_age"], d["pre_tick"], d["call"]) for d in t if "pre_age" in d],
                pairs=[(d["before_busy"], d["sampled_busy"], d["after_idle"]) for r, d in zip(rows, t)
                       if "sampled_busy" in d and (variant == "extended" or r["strict"])])


def error(targets, predictions):
    actual, prediction = median(targets), median(predictions)
    return dict(n=len(targets), target_us=actual, estimate_us=prediction,
                signed_us=prediction-actual,
                signed_percent=100*(prediction/actual-1) if actual else None,
                call_mae_us=mean(abs(x-y) for x, y in zip(targets, predictions)))


def score(cases, model, controls):
    details = {}
    summary = defaultdict(list)
    for c in cases:
        s, key = c["sync"], c["id"]
        result = dict(covered=len(c["pairs"]), eligible=eligible(c), scores={})
        details[key] = result

        def evaluate(name, values, pred, baselines=True):
            estimates = {name: pred}
            if baselines:
                estimates[name+"_p41"] = [s]*len(values)
                estimates[name+"_flat"] = [model["flat_us"]]*len(values)
            for label, series in estimates.items():
                e = error(values, series)
                result["scores"][label] = e
                summary[label].append(e)

        for mode, values in (("on", c["calls"]), ("off", controls[key])):
            evaluate(mode+"_p41", values, [s]*len(values), False)
        if c["phase"] and model["phase"]:
            evaluate("phase", [v for _, _, v in c["phase"]],
                     [paced(s, a, t, model["phase"]) for a, t, _ in c["phase"]])
        if eligible(c) and model["observation"]:
            pred = estimate(model, c["stats"])
            for j, k in enumerate(("before_busy_us", "sampled_busy_us", "after_idle_us")):
                evaluate(k, [v[j] for v in c["pairs"]], [pred[k]]*len(c["pairs"]), False)
            evaluate("paired", [sum(v) for v in c["pairs"]], [pred["call_us"]]*len(c["pairs"]))
            evaluate("control", controls[key], [pred["call_us"]]*len(controls[key]))
    metrics = {}
    for name, entries in summary.items():
        apes = distribution(abs(e["signed_percent"]) for e in entries if e["signed_percent"] is not None)
        metrics[name] = dict(cases=len(entries), n=sum(e["n"] for e in entries),
                             mae_us=mean(abs(e["signed_us"]) for e in entries),
                             call_mae_us=mean(e["call_mae_us"] for e in entries), ape=apes)
    return dict(metrics=metrics, cases=details)


def run(args):
    fitting = args.mode == "fit"
    records = list(derive(archive().records()))
    inputs = samples(records, fitting)
    controls = defaultdict(list)
    if not fitting:
        for r in records:
            if r["mode"] == "steady" and not r["probe"] and not r["warmup"] and r["round"] > 0:
                controls[r["id"]].append(r["times"]["call"])
    args.out.mkdir()
    # diff reconstructs exactly the pinned dispatch and checks all buffers.
    stats = {c["id"]: p41.replay(args.gemu.resolve(), args.fixtures, args.out, c, P41/"pi5.sync")[2]
             for c in plan() if c["id"] in inputs}
    for variant in ("strict", "extended"):
        cases = [case(c, stats[c["id"]], inputs[c["id"]], variant)
                 for c in plan() if c["id"] in inputs]
        name = variant+".json"
        if fitting:
            model, cv = train(cases, variant)
            p41.save(args.out / name, model)
            p41.save(args.out / (variant+"-cv.json"), cv)
            print(variant, json.dumps(model))
            continue
        model = validate(json.loads((args.models / name).read_text()))
        training = [c for c in cases if c["split"] == "train"]
        require(model["variant"] == variant and model["train_sha256"] == fingerprint(training),
                "model variant or training fingerprint mismatch")
        report = dict(model=model, model_sha256=hashlib.sha256((args.models/name).read_bytes()).hexdigest())
        for split in ("train", "holdout"):
            report[split] = score([c for c in cases if c["split"] == split], model, controls)
            print(variant, split, json.dumps(report[split]["metrics"]))
        p41.save(args.out / (variant+"-score.json"), report)


def report(out):
    verify = archive()
    records = list(derive(verify.records() + verify.clock_records()))
    out.mkdir()
    capture = json.loads((HERE/"data/capture.json").read_text())
    p41.save(out/"batches.json", snapshots(capture, records))
    # Keep every attempt, including first calls, transitions and missed pulses.
    with (out/"calls.jsonl").open("x") as f:
        for r in records:
            print(json.dumps(r, allow_nan=False), file=f)
    steady = [r for r in records if not r["warmup"] and (r["mode"] != "steady" or r["round"] > 0)]
    p41.save(out/"groups.json", list(compare(steady)))
    ids = sorted({r["id"] for r in steady if r["mode"] != "steady"})
    p41.save(out/"sweeps.json", {name: group([r for r in steady if r["id"] == name and
                                            r["mode"] != "steady" and r["probe"]]) for name in ids})
    for mode in ("steady", "interval", "clock"):
        rows = [r for r in steady if r["mode"] == mode and r["probe"]]
        summary = group(rows)
        p41.save(out/(mode+".json"), summary)
        print(mode, len(rows), "instrumented calls", summary["counts"])
    return records


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="mode", required=True)
    commands.add_parser("report").add_argument("out", type=Path)
    for command in ("fit", "score"):
        sub = commands.add_parser(command)
        sub.add_argument("gemu", type=Path)
        sub.add_argument("fixtures", type=Path)
        sub.add_argument("out", type=Path)
        if command == "score":
            sub.add_argument("--models", type=Path, required=True)
    options = parser.parse_args()
    try:
        if options.mode == "report":
            report(options.out)
        else:
            run(options)
    except (KeyError, TypeError, ValueError, OSError, IndexError, struct.error,
            subprocess.CalledProcessError) as exc:
        parser.exit(1, f"P4.2: {exc}\n")
