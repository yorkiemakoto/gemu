"""Exercise the independent call estimator, fit and capture checks offline."""
from pathlib import Path
import json
import math
import subprocess
import sys
import tempfile

examples = Path(__file__).resolve().parents[1] / "examples"
sys.path.insert(0, str(examples / "p41"))
import calibrate
import fit

cli = Path(sys.argv[1]).resolve()
pi = ["diff", examples / "p2/pi.gemutrace"]
sample = """gemu-p41-sync-v1
train_sha256={}
reference_ns=12000
reference_ps=200
fixed_ns=50000
cap=4
dependency=0
compute_ps=1000
memory_ps=0
transaction_ps=3000
byte_ps=125
""".format("a" * 64)


def check(value, why):
    if not value:
        raise ValueError(why)


def invoke(*args, code=0):
    p = subprocess.run([cli, *args], capture_output=True)
    check(p.returncode == code, (args, p.stderr[-300:]))
    return p.stdout, p.stderr


def compare(path, args, config):
    reports = []
    for i in range(3):
        dest = path / str(i)
        dest.mkdir()
        flags = ["--timing", dest / "report", "--timing-repeat", "2", "--timing-set", "keep_cache=1",
                 "--profile", dest / "profile", "--events", dest / "events"]
        if args[0] != "v3d":
            flags.extend(["--dump", dest / "out"])
        if i:
            flags.extend(["--timing-sync", config])
        result = invoke(*args, *flags)
        evidence = result, {f.name: f.read_bytes() for f in dest.iterdir() if f.name != "report"}
        if not i:
            original = evidence
        check(evidence == original, "functional output or profile changed")
        reports.append([json.loads(s) for s in (dest / "report").read_text().splitlines()])
    check(reports[1] == reports[2], "unstable estimate")
    for s, calibrated in zip(reports[0], reports[1]):
        e = calibrated.pop("sync")
        check(calibrated == s and not s["calibrated"], "P4 changed")
        work = s["cycles"] - s["stall_memory"] - s["stall_dependency"]
        dt = (work + 3 * s["transactions"]) / min(4, s["waves"]) / 1000
        transfer = (s["dram_read_bytes"] + s["dram_write_bytes"]) / 8000
        check(math.isclose(e["total_us"], 50 + dt + transfer) and
              math.isclose(e["reference_us"], 12 + s["cycles"] / 5000), "call model")


def options(root):
    cfg, out = root / "calibration", root / "out"
    cfg.write_text(sample)
    for n, args in enumerate([pi + ["--trace"], ["replay", pi[1]],
                              ["v3d", "run", examples / "v3d/kernels.v3d",
                               "--entry", "chunk_sum", "--check", "sum"]]):
        path = root / f"case{n}"
        path.mkdir()
        compare(path, args, cfg)
    for bad in ["", sample[:-1], sample + "cap=1\n", sample.replace("v1", "v2"),
                sample.replace("a"*64, "x"*64), sample.replace("cap=4", "cap=3"),
                sample.replace("cap=4", "cap=64"), sample.replace("ps=125", "ps=1.0"),
                sample.replace("=125", "=4294967296"), sample.replace("=200", "=-1"),
                sample.replace("=125", "=100001"), sample.replace("=125", "=1\0"),
                sample.replace("memory_ps=0", "memory_ps=10"), sample.replace("cap=", "foo=")]:
        cfg.write_text(bad)
        invoke(*pi, "--timing", out, "--timing-sync", cfg, code=1)
        check(not out.exists(), "invalid calibration created output")
    cfg.write_text(sample)
    invoke(*pi, "--timing-sync", cfg, code=1)
    invoke(*pi, "--timing-sync", cfg, "--timing-sync", cfg, "--timing", out, code=1)
    invoke(*pi, "--timing", out, "--timing-sync", out, code=1)
    invoke(*pi, "--timing", out, "--timing-sync", cfg, "--timing-set", "l1_ways=1", code=1)
    invoke(*pi, "--timing", out, "--timing-sync", cfg, "--reverse", code=1)
    check(out.read_bytes() == b"", "reverse emitted a calibration")


def recovery():
    rows = []
    for j in range(4):
        for i in range(1, 5):
            waves = 2**(i-1)
            work, stalls = (i+j)*17000, (i*i + j*j)*9500
            stats = dict(issue_cycles=work, stall_memory=stalls, cycles=work+stalls, waves=waves,
                         stall_pipeline=0, stall_barrier=0, stall_drain=0, stall_dependency=0,
                         transactions=i, dram_read_bytes=0, dram_write_bytes=0)
            target = 40 + (work*.001 + stalls*.003) / min(waves, 4)
            rows.append(dict(id=f"{j}-{i}", family=str(j), warm=stats, us=target))
    params, report = fit.train(rows)
    check(report["selected"]["mape"] < 1e-8 and params["fixed_ns"] == 40000 and
          params["cap"] == 4 and params["compute_ps"] == 1000 and params["memory_ps"] == 3000,
          "lost known parameters")
    check(fit.bounded([[1, 0, 1100], [0, 1, -1]]) == [1000, 0], "bounds")


def separation():
    a = dict(id="a", family="one", split="train", digest="test", samples=[("A", 0, 9), ("A", 1, 7)],
             warm=dict(config={}, cycles=10))
    b = dict(a, id="b", split="holdout")
    digest = calibrate.fingerprint([a, b])
    b["samples"] = [("A", 1, 105)]
    check(calibrate.fingerprint([a, b]) == digest, "holdout leak")
    a["samples"] = b["samples"]
    check(calibrate.fingerprint([a, b]) != digest, "training change missed")


def rounds(root):
    cases = {c["id"]: c for c in calibrate.workloads()}
    path = root / "samples.csv"
    header = "run,round,id,ticks,hz\n"
    rows = [f"{run},{r},{key},5400,54000000\n"
            for run in "ABC" for r in range(1, 22) for key in cases]
    path.write_text(header + "".join(rows))
    full = calibrate.observations(path, cases, range(1, 22))
    check(len(full) == 75 and all(len(v) == 63 for v in full.values()), "steady rounds")
    train = calibrate.observations(path, cases, range(1, 22), True)
    check(len(train) == 60 and all(cases[k]["split"] == "train" for k in train), "split")
    for bad in ["", rows[0], rows[-1].replace(",21,", ",0,"), rows[-1].replace(",21,", ",-1,"),
                "C,21,unknown,1,54000000\n", rows[-1].replace(",5400,", ",0,"),
                rows[-1].replace(",54000000", ",1150000000")]:
        path.write_text(header + "".join(rows[:-1]) + bad)
        try:
            calibrate.observations(path, cases, range(1, 22))
        except ValueError:
            continue
        raise ValueError("accepted incomplete or invalid rounds")


def recorded(root):
    inputs = calibrate.load(examples / "p41/data", False)
    check(len(inputs) == 75 and all(len(calibrate.measure(dict(samples=s), "steady")) == 63
                                  for _, s in inputs), "wrong recorded sample count")
    trials = next(s for c, s in inputs if c["id"] == "q6k_gemv_17x512")
    for phase, count, ticks in [("first", 3, 56360), ("steady", 63, 19088), ("burst", 63, 49183)]:
        d = calibrate.distribution(calibrate.measure(dict(samples=trials), phase))
        check(d["n"] == count and round(d["median_us"]*54) == ticks, phase)
    report = root / "recorded"
    invoke(*pi, "--timing", report, "--timing-sync", examples / "p41/pi5.sync")
    s = json.loads(report.read_text())
    # Historical pair_add has different offsets from the P4.1 capture.
    check(s["cycles"] == 15656 and s["transactions"] == 251 and
          math.isclose(s["sync"]["total_us"], 15.807 + .00177*2931 + .000197*12725),
          "frozen calibration changed")


with tempfile.TemporaryDirectory() as temp:
    options(Path(temp))
    rounds(Path(temp))
    recorded(Path(temp))
recovery()
separation()
