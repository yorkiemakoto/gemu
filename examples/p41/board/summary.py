"""Describe all measurements in microseconds. Run archive.py first for integrity checks."""
from collections import defaultdict
import csv
import json
from statistics import median
import zlib

from prepare import DATA, BURSTS, ROUNDS, RUNS
from verify import OBS

PAIRS = (
    ("minimal_0", "minimal_16"),
    ("chain_64", "chain_512"), ("four_64", "four_512"), ("chain_512", "four_512"),
    ("gather_w1024", "gather_n128"), ("stream_w1024", "stream_n128"),
    ("gather_n128", "gather_s17"), ("gather_n128", "gather_s16"),
    ("chase_1024_128", "chase_16384_128"), ("chase_16384_128", "chase_131072_128"),
    ("chase_1024_1024", "chase_131072_1024"),
    ("gather_g1", "gather_n128"), ("gather_n128", "gather_g128"),
    ("stream_g1", "stream_n128"), ("stream_n128", "stream_g128"),
    ("stream_n0", "stream_n16"), ("gather_n0", "gather_n16"),
)


def readings(name, minimum):
    times = defaultdict(dict)
    with (DATA / name).open() as src:
        for row in csv.DictReader(src):
            r = int(row["round"])
            if r >= minimum:
                times[row["id"]][row["run"], r] = int(row["ticks"])*1e6 / int(row["hz"])
    return times


def medians(times):
    return [median(t for (key, _), t in times.items() if key == run) for run in RUNS]


def show(label, *values):
    print(label, *(f"{v:.2f}" for v in values))


def main():
    calls = readings("samples.csv", 1)
    batches = readings("bursts.csv", ROUNDS+2)
    print("id min median MAD max A B C (us)")
    for key, times in sorted(calls.items()):
        values = times.values()
        m = median(values)
        show(key, min(values), m, median(abs(t-m) for t in values), max(values), *medians(times))
    print("from/to pooled median difference, differences of A/B/C medians, median paired delta")
    for a, b in PAIRS:
        x, y = calls[a], calls[b]
        show(a+"/"+b, median(y.values())-median(x.values()),
             *(j-i for i, j in zip(medians(x), medians(y))), median(y[k]-x[k] for k in x))
    print("id interleaved consecutive A B C (us)")
    for key in BURSTS:
        show(key, median(calls[key].values()), median(batches[key].values()), *medians(batches[key]))
    meta = json.loads((DATA / "capture.json").read_text())
    cases = json.loads((DATA / "plan.json").read_text())["cases"]
    for run in RUNS:
        info = meta["runs"][run]
        hz = int(info["log"][0].split(" hz=")[1].split()[0])
        ticks = [int(v) for v in info["log"][1].split()[1:]]
        show(run+" counter pair ticks (min median max)", min(ticks), median(ticks), max(ticks))
        raw = zlib.decompress((DATA / (run+".obs.zlib")).read_bytes())
        q = [row for row in OBS.iter_unpack(raw)
             if row[0] > ROUNDS and cases[row[1]]["id"] == "q6k_gemv_17x512"]
        ends = [s[-2] + s[-1] for s in q]
        periods = [(b-a)*1e6/hz for a, b in zip(ends, ends[1:])]
        gaps = [(s[-2]-e)*1e6/hz for s, e in zip(q[1:], ends)]
        show(run+" Q6_K consecutive return period, gap, count in [970,982] us",
             median(periods), median(gaps), sum(970 <= t <= 982 for t in periods))


if __name__ == "__main__":
    main()
