"""Compare modeled dispatches to a verified, local P2.5 A/B batch. No board access."""
import argparse
import hashlib
import json
from pathlib import Path
import re
import statistics
import subprocess


def require(ok, message):
    if not ok:
        raise ValueError(message)


def sample(cli, folder, out, report, name):
    archive = Path(__file__).resolve().parents[1] / "p25" / name
    record = json.loads((archive / "record.json").read_text())
    log = (archive / "check.log").read_bytes()
    require(report["status"] == "pass" and len(report["dispatches"]) == 16 and
            report["sample"] == record["sample"] and report["pi_sha256"] == record["output_sha256"]
            and hashlib.sha256(log).hexdigest() == record["log_sha256"], "wrong P2.5 sample")
    pi = report["pi_q6k"]
    ticks = [int(t) for t in re.findall(rb"^repeat=.* ticks=(\d+)$", log, re.M)]
    require(ticks == pi["ticks"] and len(ticks) == 15 and pi["hz"] == 54000000, "timer sample")
    median = statistics.median(ticks) * 1e6 / pi["hz"]
    out.mkdir()
    results = []
    for n, job in enumerate(report["dispatches"], 1):
        entry = job["entry"]
        require(re.fullmatch(r"\w+", entry) and n == job["dispatch"], "dispatch order")
        stem = f"{n:02}-{entry}"
        trace = folder / (stem + ".gemutrace")
        require(hashlib.sha256(trace.read_bytes()).hexdigest() == job["trace_sha256"], stem)
        timing = out / (stem + ".jsonl")
        dump = out / (stem + ".bin")
        profile = out / (stem + ".json")
        subprocess.run([cli, "replay", trace, "--timing", timing, "--dump", dump, "--profile",
                        profile, "--timing-set", "keep_cache=1", "--timing-repeat", "2"],
                       stdout=subprocess.DEVNULL, check=True)
        require(dump.read_bytes() == (folder / dump.name).read_bytes() and
                profile.read_bytes() == (folder / profile.name).read_bytes(), stem + " changed")
        p = json.loads(profile.read_text())
        cold, warm = map(json.loads, timing.read_text().splitlines())
        for s in (cold, warm):
            require(s["entry"] == entry and s["issue_cycles"] == p["instructions"] == job["steps"]
                    and all(s[k] == p[k] for k in ["loads", "stores", "atomics"]), stem + " counts")
        results.append(dict(entry=entry, qpu_sha256=job["qpu_sha256"], cold_cycles=cold["cycles"],
                            warm_cycles=warm["cycles"]))
    require(entry == "q6k_gemv" and job["uniforms"] == [17, 512, 1, 128] and
            job["groups"] == 1 and job["local"] == 128 and job["policy"] == "bitwise", "Q6_K shape")
    us = warm["modeled_us"]
    delta = 100 * (us / median - 1)
    print(f"{name.upper()} 16 replay outputs and profiles match. Q6_K modeled cold/warm "
          f"{cold['modeled_us']:.3f}/{us:.3f} us, recorded synchronous median "
          f"{median:.3f} us, warm difference {delta:+.2f}%")
    return dict(sample=name, jobs=results, q6k_recorded_sync_median_us=median,
                q6k_modeled_warm_us=us, difference_percent=delta)


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("gemu", type=Path)
    p.add_argument("batch", type=Path, help="P2.5 saved batch results, A then B")
    p.add_argument("output", type=Path, help="new directory")
    args = p.parse_args()
    batch = json.loads((args.batch / "summary.json").read_text())
    require(batch["status"] == "pass" and batch["mode"] == "saved" and
            len(batch["samples"]) == 2, "expected successful P2.5 A/B batch")
    args.output.mkdir()
    results = [sample(args.gemu.resolve(), args.batch / str(i+1), args.output / name,
                      batch["samples"][i], name) for i, name in enumerate(("a", "b"))]
    note = ("The recorded Pi call includes IPC, wait and timer overhead. "
            "The model excludes those costs. The difference cannot establish GPU timing accuracy.")
    print(note)
    (args.output / "summary.json").write_text(json.dumps(dict(note=note, samples=results),
                                                       indent=2) + "\n")


if __name__ == "__main__":
    main()
