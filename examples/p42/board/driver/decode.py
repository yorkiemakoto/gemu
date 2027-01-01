"""Read P42 lines from one staged daemon lifetime. Emit JSONL, retaining faults."""
import argparse
import json
from pathlib import Path
import re

FIELDS = ("request hz rc complete clock_error irq reason polls yields parks "
          "lock pre_end cfg_before cfg_after last_before done_after "
          "post_begin post_end exit wait_ticks").split()
CAUSES = ("none", "irq-sequence", "int-latch", "busy-idle", "retired",
          "deadline-idle", "deadline-retired")


def require(ok, why):
    if not ok:
        raise ValueError(why)


def validate(r):
    # v3d_3d.c selects MAINT_ALL, POLL_YIELD and POLL_IRQ for synchronous CL.
    # Only the runtime IRQ switch selects the park loop. The last failed
    # attempt on a deadline can still observe busy before the final idle check.
    reason, irq, n = r["reason"], r["irq"], r["polls"]
    require(reason < len(CAUSES) and irq <= 1 and r["clock_error"] <= 1, "unknown result")
    require(not (r["yields"] if irq else r["parks"]), "wrong wait type")
    require(irq or reason not in (1, 4), "IRQ-only reason")
    require(reason != 4 or r["parks"], "retirement without a park")
    require(reason != 3 or (n >= 2 and (not irq or r["parks"])), "busy to idle without wait")
    waits = r["yields"] + r["parks"]
    require(waits <= max(0, n-1) and (irq or waits == max(0, n-1)), "wrong wait count")
    require(waits or not r["wait_ticks"], "duration without wait")
    require(n or not (irq or reason or r["cfg_before"] or r["cfg_after"]), "missing poll")
    require(reason or not (r["done_after"] or r["post_begin"] or r["post_end"]),
            "completion without cause")
    require(r["rc"] or reason or (r["clock_error"] and not n), "success without cause")
    require(r["complete"] == int(not r["rc"] and not r["clock_error"] and bool(reason)),
            "inconsistent completion")
    last = n > 1 or (n == 1 and reason in (0, 5, 6))
    require(last or not r["last_before"], "spurious negative observation")
    if r["clock_error"]:
        return  # A failed clock can leave holes. Such rows never qualify.
    require(r["hz"] and r["exit"], "missing handler clock")
    require(bool(waits) == bool(r["wait_ticks"]), "missing wait duration")
    require(bool(r["lock"]) == bool(r["pre_end"]), "partial PRE")
    stages = []
    if n or r["lock"]:
        stages.extend(["lock", "pre_end"])
    if n:
        stages.extend(["cfg_before", "cfg_after"])
    if last:
        stages.append("last_before")
    if reason:
        stages.extend(["done_after", "post_begin", "post_end"])
    stages.append("exit")
    times = [r[k] for k in stages]
    require(all(times) and times == sorted(times), "invalid stage boundaries")
    if waits:
        limit = r["done_after"] if reason in (1, 2, 3, 4) else r["last_before"]
        require(r["wait_ticks"] <= limit-r["cfg_after"], "wait outside polling")


def decode(lines):
    seen = set()
    for line in lines:
        if not line.startswith("P42 "):
            continue
        words = line.split()[1:]
        require(len(words) == len(FIELDS) and all(re.fullmatch(r"-?[0-9]{1,20}", x)
                                                  for x in words), "invalid stage line")
        r = dict(zip(FIELDS, map(int, words)))
        for i, (key, value) in enumerate(r.items()):
            if key == "rc":
                require(-2**31 <= value < 2**31, "invalid return code")
            else:
                require(0 <= value < 2**(32 if 1 <= i < 10 else 64), "field out of range")
        require(r["request"] and r["request"] not in seen, "missing or duplicate request")
        seen.add(r["request"])
        validate(r)
        r["cause"] = CAUSES[r["reason"]]
        yield r


def batch(lines, expect=None, first=1):
    rows = list(decode(lines))
    require(rows, "no P42 records")
    if expect is not None:
        # Concurrent handlers may finish in a different order than they started.
        require(first > 0 and len(rows) == expect and
                all(first <= r["request"] < first+expect for r in rows), "incomplete request set")
    return rows


def test(lines):
    rows = batch(lines, 33)
    require([r["complete"] for r in rows] == ([1]*6+[0]*5)*3, "fixture completeness")
    batch(lines[2:5][::-1], 3, 3)

    def change(index, **updates):
        r = dict(rows[index], **updates)
        return "P42 " + " ".join(str(r[k]) for k in FIELDS)

    # An IRQ may arrive before the first park. The deadline read is outside
    # the loop, so one failed poll is sufficient for late busy-to-idle.
    batch([change(0, irq=1, reason=1), change(5, polls=1, yields=0, wait_ticks=0, reason=5)])
    bad = [([lines[0], lines[0]], None), ([lines[0][:-3]], None), ([lines[0]+" 0"], None),
           (lines[1:], 33), ([lines[0], lines[2]], 2), ([lines[0]], 2)]
    for line in (change(0, reason=1), change(0, reason=4), change(0, reason=3),
                 change(2, irq=1, yields=0, wait_ticks=0),
                 change(0, irq=1, reason=4), change(0, parks=1), change(0, last_before=4),
                 change(0, reason=0), change(0, wait_ticks=1), change(0, clock_error=1),
                 change(0, pre_end=0), change(0, exit=7), change(0, post_begin=0),
                 change(1, irq=1), change(1, yields=1), change(1, yields=3),
                 change(1, wait_ticks=29), change(1, last_before=0), change(1, cfg_before=5),
                 change(3, irq=0), change(4, irq=0), change(5, last_before=0),
                 change(6, done_after=122), change(6, rc=0), change(6, exit=1),
                 change(7, polls=1), change(7, complete=1), change(9, complete=1),
                 change(10, complete=1), change(10, request=2**64), change(0, rc=-2**31-1)):
        bad.append(([line], None))
    for group, expected in bad:
        try:
            batch(group, expected)
        except ValueError:
            continue
        raise AssertionError("bad log accepted")
    print("PASS 33 paired native bodies, 18 complete, 15 incomplete and %d decoder negatives" % len(bad))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--fixture", action="store_true")
    parser.add_argument("--expect", type=int, help="required contiguous request count, including errors")
    parser.add_argument("--first", type=int, default=1, help="first required request ID with --expect")
    parser.add_argument("log", type=Path)
    args = parser.parse_args()
    lines = args.log.read_text().splitlines()
    if args.fixture:
        test(lines)
    else:
        if args.first != 1 and args.expect is None:
            parser.error("--first requires --expect")
        for row in batch(lines, args.expect, args.first):
            print(json.dumps(row))


if __name__ == "__main__":
    main()
