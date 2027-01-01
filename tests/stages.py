"""P4.2 offline archive, interval arithmetic, fit separation and optional inference."""
import copy
import json
import math
from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory

examples = Path(__file__).resolve().parents[1] / "examples"
p42 = examples / "p42"
sys.path.insert(0, str(p42))

import evidence
from model import estimate, paced, require, validate
from replicate import export
import study
import train


def reject(fn, *args):
    try:
        fn(*args)
    except (TypeError, KeyError, ValueError):
        return
    raise ValueError("accepted invalid " + fn.__name__)


def checks():
    fields = ("idle_before", "busy_before", "busy_after", "last_before", "done_after")
    d = {}
    r = dict(start=0, end=540, idle_before=27, busy_before=54, busy_after=81,
             last_before=54, done_after=297)
    evidence.pulse(r, d, "status", fields)
    require((d["status_low"], d["status_high"]) == (0, 5), "one high read")
    require(d["before_busy"] + d["sampled_busy"] + d["after_idle"] == 10, "partition")
    for bad in (dict(idle_before=55), dict(busy_before=90), dict(last_before=66),
                dict(done_after=541), dict(last_before=300)):
        reject(evidence.pulse, dict(r, **bad), {}, "status", fields)
    r = dict(pre_u1=9, pre_cnt1=540, pre_cnt2=594, pre_ns=10050, pre_tick_us=9, pre_u2=9,
             post_u1=18, post_cnt1=1134, post_cnt2=1188, post_ns=21250, post_tick_us=9, post_u2=18,
             start=648, end=1080, common=True)
    for change, valid in (({}, True), ({"common": False}, False), ({"pre_u2": 10}, False),
                          ({"pre_ns": 4000}, False), ({"post_u2": 20}, True)):
        d = {}
        evidence.clock(dict(r, **change), d)
        require(("pre_age" in d) == valid, "clock pairing")
        if not change:
            require(d["pre_age"] == 3 and d["post_age"] == 2 and d["crossing"], "phase")
    reject(evidence.clock, dict(r, pre_cnt2=649), {})

    def snap(n, m):
        return [f"cl_dispatch {n} avg 3us", f"v3d dispatch {n} timeout 0 | cs n{n} p0 e{m} o0"]

    b = evidence.driver(snap(8, 3), snap(10, 3), [162, 270])
    require(b["exec_with_wait"] == [0, 7.9995] and b["client"] == 4, "floor interval")
    reject(evidence.driver, snap(8, 3), snap(10, 3), [162])
    reject(evidence.driver, snap(8, 7), snap(10, 3), [162, 270])


def synthetic(stats, timing):
    cases = []
    for g in range(4):
        for i in range(1, 5):
            cycles = 100000*i
            work = dict(cycles=cycles, issue_cycles=i+g+1, waves=1, transactions=0)
            phase = [(age, 1000, 1000-age) for age in (40, 90, 700)]
            cases.append(dict(id=f"{g}-{i}", split="train", family=str(g), stats=work, sync=400,
                              calls=[700]*3, phase=phase, pairs=[(2, 3+cycles*.0004, 4)]*3))
    model, report = train.train(cases, "strict")
    require(report["observation"]["mape"] < 1e-8 and model["observation"]["slope_ps"] == 400
            and model["observation"]["fixed_ns"] == 3000 and model["phase"]["scale"] == 0,
            "recover known slopes")
    bad = dict(cases[-1], split="holdout")
    reject(train.train, cases + [bad], "strict")
    require(train.observation_fit(cases[:4])[0] is None, "insufficient families")
    require(train.phase_fit([dict(c, phase=[(400, 1000, 400)]) for c in cases])[0] is None,
            "unsupported phase gain")
    for key, value in (("slope_ps", -1), ("feature", "elapsed"), ("cap", 3), ("fixed_ns", True)):
        reject(validate, dict(model, observation=dict(model["observation"], **{key: value})))
    for change in (dict(repetition=1), dict(schedule="reverse"), dict(config={}), dict(cycles=1)):
        reject(estimate, model, dict(stats, **change))
    reject(estimate, dict(model, observation=None), stats)
    reject(paced, 45, 42, 0, model["phase"])
    rule = {"threshold_us": 150, "scale": .5}
    require(paced(150, 200, 978, rule) == 778 and
            paced(1200, 378, 978, rule) == 600 and
            paced(1200.000197, 378, 978, rule) == 1578, "phase arithmetic boundaries")
    reject(paced, 1e15, 0, 978, rule)
    expected = estimate(model, stats)
    require(expected["call_us"] == 9 + stats["cycles"]*.0004, "estimate")
    path = timing.parent / "test-model.json"
    path.write_text(json.dumps(model))
    value = subprocess.check_output([sys.executable, "-B", p42/"model.py", path, timing])
    require(json.loads(value) == expected, "standalone estimate")


def cli_checks(root, rows):
    clocks, path = root/"clocks", root/"phase.jsonl"
    export(clocks, rows)
    good = clocks.read_bytes()
    sync = examples/"p41/pi5.sync"
    args = [sys.argv[1], "diff", examples/"p2/pi.gemutrace", "--timing", path]
    flags = ["--timing-sync", sync, "--timing-repeat", "2", "--timing-set", "keep_cache=1"]
    phase = ["--timing-phase", clocks]
    plain = subprocess.check_output(args+flags)
    original = list(map(json.loads, path.read_text().splitlines()))
    path.unlink()
    observed = subprocess.check_output(args+flags+phase)
    result = list(map(json.loads, path.read_text().splitlines()))
    estimates = result[1].pop("phase")["samples"]
    require(result == original and plain == observed and len(estimates) == len(rows), "P4 changed")
    require(all(math.isclose(x["total_us"], result[1]["sync"]["total_us"])
                for x in estimates), "short prediction")
    path.unlink()

    def invalid(opts):
        p = subprocess.run(args+opts, capture_output=True)
        require(p.returncode == 1 and not path.exists(), "invalid phase input created output")

    for opts in (phase, flags[:2]+phase, flags[:4]+phase, flags+phase+phase):
        invalid(opts)
    invalid(flags + phase + ["--timing-set", "l2_latency=42"])
    invalid(flags + ["--timing-phase", root/"missing.phase"])
    invalid(flags[:3] + ["3"] + flags[4:] + phase)
    require(subprocess.run(args+flags+phase+["--reverse"], capture_output=True).returncode == 1
            and path.read_bytes() == b"", "reverse emitted an estimate")
    path.unlink()
    bad = root/"bad.sync"
    bad.write_bytes(sync.read_bytes().replace(b"1770", b"1771"))
    invalid(["--timing-sync", bad]+flags[2:]+phase)
    for data in (b"", good[:-1], good+b"\0\n", good.replace(b"v1", b"v0"),
                 good.replace(b"54000000,1", b"54000000,0"), good.replace(b"54000000", b"0"),
                 good+b"54000000,1,1,54,18446744073709551615,978,80,1,90\n",
                 good.splitlines(True)[0]+good.splitlines(True)[1]*1001):
        clocks.write_bytes(data)
        invalid(flags+phase)
    header, line, *_ = good.splitlines()
    # Reject a missing column, inconsistent time base, late pre-read, rollover,
    # coarse tick crossing, and interpolation outside the counter brackets.
    fields = list(map(int, line.split(b",")))
    for index, value in [(0, 54000001), (1, 2), (2, fields[7]+1), (3, fields[6]+1),
                         (4, 0), (5, 0), (5, 1000000), (6, fields[8]+1), (8, 2**32),
                         (8, None)]:
        bad = fields[:]
        bad[index:index+1] = [] if value is None else [value]
        clocks.write_bytes(header+b"\n"+",".join(map(str, bad)).encode()+b"\n")
        invalid(flags+phase)


def recorded(root):
    verify = study.archive()
    from p42.board import check
    from p42.board.entry.verify import records as entry_records
    check.test()
    raw = verify.records()
    records = list(evidence.derive(raw))
    indexed = {(r["run"], r["seq"]): r for r in records if r["mode"] == "steady" and r["probe"]}
    for key in (("B", 1305), ("C", 790), ("C", 1268)):
        r = indexed[key]
        require(r["miss"] and not r["strict"] and r["done_after"] is None and
                r["clear_after"] is None and r["times"]["call"] > 0, "bad attribution")
    p = next(r for r in indexed.values() if r["strict"] and r["clear_after"])
    for key in ("clear_after", "done_after"):
        late = dict(p, seq=0, **{key: p["end"]+1})
        reject(list, evidence.derive([late]))
    steady = [r for r in indexed.values() if not r["warmup"]]
    require(sum(r["strict"] for r in steady) == 1708 and
            sum("sampled_busy" in r["times"] for r in steady) == 4440, "pulse coverage")
    cli_checks(root, [r for r in steady if "pre_age" in r["times"]][:3])
    external = study.samples(evidence.derive(entry_records(), entry_only=True), False)
    require(sum("pre_age" in r["times"] for rows in external.values() for r in rows) == 4723,
            "entry-only coverage")
    full = study.samples(records, False)
    separated = study.samples(records, True)
    require(len(full) == 75 and len(separated) == 60, "frozen split")
    changed = [dict(r, times=None) if r["id"] not in separated or
               r["warmup"] or not r["probe"] or r["mode"] != "steady" else r for r in records]
    require(study.samples(changed, True) == separated, "holdout or control leaked")
    reject(study.samples, records + [separated["chain_512"][0]], True)
    reject(list, evidence.derive([dict(raw[0], hz=1150000000)]))
    reject(list, evidence.derive([raw[0], raw[0]]))
    reject(list, evidence.derive([dict(raw[0], end=raw[0]["start"])]))
    clocks = verify.clock_records()
    groups = list(evidence.compare([r for r in evidence.derive(clocks) if not r["warmup"]]))
    require(len(groups) == 21 and all(g["delta"]["n"] == 63 for g in groups), "clock controls")


checks()
with TemporaryDirectory() as directory:
    timing = Path(directory) / "timing.jsonl"
    cmd = [sys.argv[1], "diff", examples/"p2/pi.gemutrace", "--timing-repeat", "2",
           "--timing-set", "keep_cache=1", "--timing", timing]
    subprocess.run(cmd, check=True)
    stats = json.loads(timing.read_text().splitlines()[1])
    original = copy.deepcopy(stats)
    synthetic(stats, timing)
    require(stats == original and "sync" not in stats and not stats["calibrated"], "changed P4")
    recorded(Path(directory))
