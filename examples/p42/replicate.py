"""Cross-check the GEMU phase option against frozen predictions. Never fit."""
import argparse
from collections import defaultdict
import json
import math
from pathlib import Path
from statistics import median
import subprocess

from evidence import derive, distribution
from model import HERE, paced, require, validate
from study import P41, archive, case, p41, plan, samples, score

FIELDS = ("hz", "common", "pre_u1", "pre_cnt1", "pre_ns", "pre_tick_us",
          "pre_cnt2", "pre_u2", "start")


def export(path, rows):
    with path.open("x") as f:
        print("gemu-p42-entry-v1", file=f)
        for r in rows:
            print(",".join(str(int(r[k])) for k in FIELDS), file=f)


def replay(args, spec, rows, model):
    key = spec["id"]
    trace = args.fixtures/(key+".gemutrace")
    require(p41.sha(trace.read_bytes()) == spec["trace_sha256"], "wrong trace " + key)
    report = args.out/(key+".jsonl")
    clocks = args.out/(key+".phase")
    usable = [r for r in rows if "pre_age" in r["times"]]
    require(usable, "no valid clock for " + key)
    export(clocks, usable)
    result = subprocess.check_output([args.gemu.resolve(), "diff", trace, "--timing", report,
                                      "--timing-set", "keep_cache=1", "--timing-repeat", "2",
                                      "--timing-sync", P41/"pi5.sync", "--timing-phase", clocks])
    cold, warm = map(json.loads, report.read_text().splitlines())
    phase = warm.pop("phase")
    require(b"bitwise=yes" in result and "phase" not in cold and warm["entry"] == spec["entry"] and
            phase["model"] == "gemu-p42-phase-v1" and len(phase["samples"]) == len(usable) and
            all(phase[k] == v for k, v in model["phase"].items()), "inconsistent run " + key)
    c = case(spec, warm, rows, "strict")
    for value, (age, tick, _) in zip(phase["samples"], c["phase"]):
        expected = paced(c["sync"], age, tick, model["phase"])
        require(value["age_ticks"] == round(54*age) and value["tick_us"] == tick and
                math.isclose(value["total_us"], expected, rel_tol=1e-10), "phase mismatch " + key)
    return c


def run(args):
    protocol = json.loads((HERE/"replication.json").read_text())
    for key, name in (("strict", "strict.json"), ("extended", "extended.json"),
                      ("phase_protocol", "phase-protocol.json")):
        require(p41.sha((HERE/name).read_bytes()) == protocol[key+"_sha256"], "changed " + name)
    model = validate(json.loads((HERE/"strict.json").read_text()))
    require(model["phase"] == protocol["phase"], "changed phase model")
    original = archive().records()
    if args.entry_only:
        from p42.board.entry.verify import records
        raw = records()
    else:
        raw = original
    # This path deliberately has no access to post clocks or pulse endpoints.
    activity = [r for r in raw if r["mode"] == "steady"]
    rows = list(derive(activity, entry_only=True))
    by_id = samples(rows, False)
    controls, prior = defaultdict(list), defaultdict(list)
    for r in original:
        if r["mode"] == "steady" and not r["warmup"]:
            prior[r["id"], r["probe"]].append((r["end"]-r["start"])/54)
    for r in rows:
        if not r["probe"] and not r["warmup"]:
            controls[r["id"]].append(r["times"]["call"])
    args.out.mkdir()
    cases = [replay(args, c, by_id[c["id"]], model) for c in plan()]
    result = dict(entry_only=args.entry_only, phase=model["phase"], comparison={})
    for c in cases:
        k = c["id"]
        require(len(controls[k]) == len(c["calls"]), "control matrix")
        result["comparison"][k] = dict(invalid=len(c["calls"])-len(c["phase"]),
            on=distribution(c["calls"]), off=distribution(controls[k]),
            shift=median(c["calls"])-median(controls[k]),
            delta=distribution(a-b for a, b in zip(c["calls"], controls[k])),
            vs_s0=median(controls[k])-median(prior[k, False]),
            vs_s1=median(c["calls"])-median(prior[k, True]))
    for split in ("train", "holdout"):
        result[split] = score([c for c in cases if c["split"] == split], model, controls)
        print(split, json.dumps(result[split]["metrics"]))
    p41.save(args.out/"phase-score.json", result)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("gemu", type=Path)
    parser.add_argument("fixtures", type=Path)
    parser.add_argument("out", type=Path)
    parser.add_argument("--entry-only", action="store_true", help="separate, clock-only CL collection")
    try:
        run(parser.parse_args())
    except (KeyError, TypeError, ValueError, OSError, subprocess.CalledProcessError) as error:
        parser.exit(1, f"P4.2 verification: {error}\n")
