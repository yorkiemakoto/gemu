"""Describe coverage and observation costs without fitting any parameter."""
from collections import Counter, defaultdict
import json
from math import ceil
from statistics import median

import verify
from entry.verify import records


def describe(xs):
    x = sorted(xs)
    if not x:
        return "-"
    return "%.3f/%.3f/%.3f" % (median(x), x[ceil(.9*len(x))-1], max(x))


def present(r):
    return r["reason"] == "status"


def report(name, group):
    print(name, len(group), "strict", sum(r["strict"] for r in group),
          "extended", sum(map(present, group)),
          "latch", sum(bool(r["clear_after"]) for r in group),
          "clean", sum(bool(r["clean_after"]) for r in group),
          "max scan gaps", describe(r["max_gap"]/54 for r in group if r["polls"]),
          "no scan", sum(not r["polls"] for r in group))
    print("  misses", dict(Counter(r["miss"] for r in group if r["miss"])))
    for mode in ("strict", "extended"):
        paired = [r for r in group if r["strict"] or (mode == "extended" and present(r))]
        print(" ", mode, "observed span", describe((r["done_after"]-r["busy_after"])/54 for r in paired),
              "uncertainty", describe(((r["done_after"]-r["idle_before"]) -
                                      max(0, r["last_before"]-r["busy_after"]))/54 for r in paired))


def compare(name, rows):
    by_id = defaultdict(list)
    for r in rows:
        by_id[r["id"], r["probe"]].append((r["end"]-r["start"])/54)
    changes = [median(by_id[key, True])-median(by_id[key, False])
               for key, probe in by_id if probe]
    print(name, "case median changes", describe(changes), "min", "%.3f" % min(changes))
    probe = [r for r in rows if r["probe"]]
    print("  pre cnt2 to start", describe((r["start"]-r["pre_cnt2"])/54 for r in probe))
    stable = [r for r in probe if r["pre_u1"] == r["pre_u2"]]
    valid = [r for r in stable if r["common"] and r["pre_cnt1"]*1000-108 <=
             54*r["pre_ns"] <= r["pre_cnt2"]*1000+108 and r["pre_u1"]*54 <= r["start"]]
    print("  reads/stable/eligible", len(probe), len(stable), len(valid))


if __name__ == "__main__":
    print("Times in us, median / nearest-rank p90 / maximum")
    data = verify.verify()
    for key in ("CT1", "AV1"):
        report(key, data[key])
    for key in ("steady", "interval"):
        rows = [r for seq in data.values() for r in seq if r["mode"] == key and not r["warmup"]]
        probe = [r for r in rows if r["probe"]]
        report(key, probe)
        if key == "steady":
            compare(key, rows)
        else:
            for job in verify.CONTROLS:
                name = verify.CASES[job]["id"]
                report(name, [r for r in probe if r["id"] == name])
    compare("entry-only", [r for r in records() if not r["warmup"]])
    for group in (verify.DATA, verify.DATA/"entry"):
        runs = json.loads((group/"capture.json").read_text())["runs"]
        ticks = [row for k, item in runs.items() if k[1] == "C" for row in item["ticks"]]
        if ticks:
            stable = [(new-old, tick, b-a) for old, new, tick, a, b, check in ticks if new == check]
            print("calibration total/stable/matched", len(ticks), len(stable),
                  sum(delta == tick for delta, tick, _ in stable),
                  "published intervals", describe(t for _, t, _ in stable),
                  "last read cost", describe(cost/54 for _, _, cost in stable))
        empty = [int(x) for k, item in runs.items() if k not in verify.PILOTS
                 for x in item["log"][1].split()[1:]]
        cpu = [r[side]["cpu"] for k, r in runs.items() if k not in verify.PILOTS
               for side in ("before", "after")]
        temps = [t["temperature_mc"] for t in cpu]
        print(group.name, "timer pairs", len(empty), describe(t/54 for t in empty),
              "millidegrees", min(temps), max(temps),
              "throttled flags", sorted({t["throttled_flags"] for t in cpu}))
