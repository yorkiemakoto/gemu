"""Derive elapsed times from verified, same-counter board observations."""
from collections import Counter, defaultdict
from math import ceil
import re
from statistics import median

from model import OBS, require


def distribution(values):
    x = sorted(v for v in values if v is not None)
    if not x:
        return None
    m = median(x)
    return dict(n=len(x), median=m, mad=median(abs(i-m) for i in x),
                min=x[0], p90=x[ceil(.9*len(x))-1], max=x[-1])


def clock(r, d, entry_only=False):
    """Check clock pairing per side. Never use the post side to admit a prediction."""
    for side in (("pre",) if entry_only else ("pre", "post")):
        u, a, ns, tick, b, v = (r[side+"_"+k] for k in
                               ("u1", "cnt1", "ns", "tick_us", "cnt2", "u2"))
        require(0 <= u <= v and 0 <= a <= b and 0 < tick < 1000000 and
                (b <= r["start"] if side == "pre" else a >= r["end"]), "clock order")
        d[side+"_window"] = (b-a)/54
        d[side+"_gap"] = ((r["start"]-b) if side == "pre" else (a-r["end"]))/54
        d[side+"_stable"] = u == v
        if u != v:
            continue
        d[side+"_tick"] = tick
        if not r["common"]:
            continue
        require(54*u <= a, "coarse anchor after counter read")
        # An interpolated ns read bracketed by two CNTVCT samples. Allow ns truncation.
        d[side+"_skew"] = max(0, (a*1000-54*ns)/54000, (54*ns-b*1000)/54000)
        if d[side+"_skew"] > .002:
            continue
        age = (r["start" if side == "pre" else "end"] - 54*u)/54
        if age >= 0:
            d[side+"_age"] = age
    if entry_only:
        return
    require(r["pre_u2"] <= r["post_u1"], "coarse clock reversal")
    if d["pre_stable"] and d["post_stable"]:
        d["advance"] = r["post_u1"] - r["pre_u2"]
        d["one_tick"] = d["advance"] == d["post_tick"]
        if "pre_age" in d and "post_age" in d:
            # Published u is truncated. A tick in the gap between a clock probe
            # and the timed call cannot by itself prove a crossing in the call.
            if not d["advance"]:
                d["crossing"] = False
            elif r["start"] < r["post_u1"]*54 and d["post_age"] >= 1:
                d["crossing"] = True


def pulse(r, d, name, fields):
    """Bracket rises and falls separately. Never infer order between registers."""
    idle, first, busy, last, done = (r.get(k) for k in fields)
    if done is None:
        return
    start, end = r["start"], r["end"]
    require(start <= first < busy < done <= end and
            (last == first or busy <= last < done) and
            (idle is None or start <= idle <= first), "invalid brackets for " + name)
    # One high read can be both first and last. Its duration is no lower bound.
    lo = max(0, last - busy)
    hi = done - (idle if idle is not None else start)
    d[name+"_low"] = lo/54
    d[name+"_high"] = hi/54
    d[name+"_width"] = (hi-lo)/54
    d[name+"_fall_window"] = (done-last)/54
    if idle is not None:
        d[name+"_rise_window"] = (busy-idle)/54
    if name == "status":
        d.update(before_busy=(busy-start)/54, sampled_busy=(done-busy)/54,
                 after_idle=(end-done)/54)
    if name == "latch":
        d.update(to_latch=(busy-start)/54, latch_to_clear=(done-busy)/54,
                 after_latch=(end-busy)/54, after_clear=(end-done)/54)
        if r.get("done_after") is not None:
            d["idle_to_latch"] = (busy-r["done_after"])/54
    if name == "clean":
        require(r["clear_after"] <= first, "clean before latch clear")
        d.update(clean_sample=(done-busy)/54, after_clean=(end-done)/54)


def derive(records, entry_only=False):
    previous = {}
    for r in records:
        key = (r["run"], r["mode"], r["probe"])
        index, prev, last_read = previous.get(key, (0, None, None))
        start, end = r["start"], r["end"]
        require(type(r["probe"]) is bool and r["hz"] == 54000000 and r["seq"] == index
                and 0 <= start < end < 2**32 and (prev is None or prev <= start),
                "order, frequency or client time")
        previous[key] = index+1, end, r.get("last_l2_after")
        d = dict(call=(end-start)/54)
        if r["mode"] != "steady":
            d["wait"] = r["wait_ticks"]/54
        if "max_gap" in r:
            d["poll_gap"] = r["max_gap"]/54
        if prev is not None:
            d.update(gap=(start-prev)/54, period=(end-prev)/54)
            if last_read is not None:
                d["last_read_vs_return"] = (last_read-prev)/54
        if r["probe"]:
            clock(r, d, entry_only)
            if not entry_only and r["mode"] != "clock":
                pulse(r, d, "status", ("idle_before", "busy_before", "busy_after",
                                       "last_before", "done_after"))
                pulse(r, d, "latch", ("latch_idle_before", "latch_before", "latch_after",
                                      "last_latch_before", "clear_after"))
                pulse(r, d, "clean", ("clean_idle_before", "clean_before", "clean_after",
                                      "last_clean_before", "clean_idle_after"))
        yield dict(r, times=d)


def group(rows):
    def values(k):
        return [r["times"].get(k) for r in rows]

    keys = ("call", "wait", "gap", "period", "poll_gap", "before_busy", "sampled_busy", "after_idle",
            "idle_to_latch", "to_latch", "after_latch",
            "latch_to_clear", "after_clear", "clean_sample",
            "after_clean", "pre_tick", "post_tick", "pre_age", "post_age", "advance",
            "pre_window", "post_window", "pre_gap", "post_gap", "pre_skew", "post_skew")
    report = {k: distribution(values(k)) for k in keys}
    for signal in ("status", "latch", "clean"):
        for k in ("low", "high", "width", "rise_window", "fall_window"):
            name = signal+"_"+k
            report[name] = distribution(values(name))
    report["counts"] = {k: dict(true=v.count(True), false=v.count(False), unknown=v.count(None))
                        for k in ("pre_stable", "post_stable", "one_tick", "crossing")
                        for v in (values(k),)}
    report["hits"] = [sum(x is not None and abs(x - i * OBS["period_us"]) <= OBS["window_us"]
                          for x in values("period")) for i in range(1, 5)]
    for label, accepted in (("extended", rows), ("strict", [r for r in rows if r.get("strict")])):
        hit = [r["times"] for r in accepted if "sampled_busy" in r["times"]]
        if not hit:
            report[label] = None
            continue
        report[label] = {k: distribution(t[k] for t in hit) for k in
                         ("sampled_busy", "status_low", "status_high", "status_width",
                          "before_busy", "after_idle", "call")}
        # Conservative sensitivity to missed samples. Every unobserved pulse
        # could lie anywhere between zero and the whole synchronous window.
        def usable(r):
            return label == "extended" or r.get("strict")
        report[label]["all_median_bounds"] = [
            median(r["times"].get("status_low", 0) if usable(r) else 0 for r in rows),
            median(r["times"]["status_high"] if usable(r) and "status_high" in r["times"]
                   else r["times"]["call"] for r in rows)]
    report["miss"] = Counter(r["miss"] for r in rows if r.get("miss"))
    strict = [r for r in rows if r.get("strict") and r.get("clear_after") is not None]
    one = [r for r in strict if r["times"].get("one_tick") and "pre_age" in r["times"]
           and "post_age" in r["times"]]
    report["tick_anchor"] = dict(strict_with_latch=len(strict), one_tick=len(one),
                                 status_before=sum(r["done_after"] < 54*r["post_u1"] for r in one),
                                 clear_at_or_after=sum(r["last_latch_before"] >= 54*r["post_u1"] for r in one),
                                 clear_late=sum(r["last_latch_before"] >= 54*(r["post_u1"]+1) for r in one))
    return report


def compare(rows):
    """Join the same schedule positions across separate processes."""
    by_key = defaultdict(dict)
    for r in rows:
        key = (r["mode"], r["id"], r["delay_us"])
        by_key[key][r["run"], r["seq"], r["probe"]] = r
    for (mode, name, delay), data in sorted(by_key.items()):
        on = [r for r in data.values() if r["probe"]]
        off = [data[r["run"], r["seq"], False] for r in on]
        require(on and len(off)*2 == len(data), "unmatched control")
        delta = [a["times"]["call"] - b["times"]["call"] for a, b in zip(on, off)]
        by_run = {run: group([r for r in on if r["run"] == run]) for run in sorted({r["run"] for r in on})}
        active, control = group(on), group(off)
        gaps = [a["times"]["gap"] - b["times"]["gap"] for a, b in zip(on, off)]
        # Exploratory only. Keep all pairs, including out-of-window reads.
        long_call = [i for i, v in enumerate(delta) if abs(v) > 100]
        long_gap = [i for i in long_call if gaps[i] > 100]
        tail = dict(call=len(long_call), gap=len(long_gap),
                    late_read=sum(on[i]["times"].get("last_read_vs_return", 0) > 100 for i in long_gap))
        yield dict(mode=mode, id=name, delay_us=delay, on=active, off=control,
                   delta=distribution(delta), runs=by_run,
                   gap_delta=distribution(gaps), tail_100us=tail,
                   shift=active["call"]["median"]-control["call"]["median"])


def snapshot(lines):
    text = "\n".join(lines)
    cl = re.search(r"^cl_dispatch (\d+) avg", text, re.M)
    cs = re.search(r"^v3d dispatch \d+ timeout (\d+) .* cs n(\d+) p(\d+) e(\d+) o(\d+)", text, re.M)
    require(cl and cs, "missing driver counters")
    return tuple(map(int, cl.groups()+cs.groups()))


def driver(before, after, ticks):
    cl, errors, n, *left = snapshot(before)
    cl2, errors2, m, *right = snapshot(after)
    k = len(ticks)
    require(m-n == cl2-cl == k > 0 and errors == errors2, "contaminated driver snapshot")

    def limits(count, value):
        return count * value * 1000, max(0, count * (value+1) * 1000 - 1)

    out = dict(n=k, client=sum(ticks)/(54*k))
    for name, a, b in zip(("pre", "exec_with_wait", "post"), left, right):
        l0, u0 = limits(n, a)
        l1, u1 = limits(m, b)
        require(u1 >= l0, "driver time reversal")
        out[name] = [max(0, l1-u0)/(1000*k), (u1-l0)/(1000*k)]
    return out


def snapshots(capture, records):
    """Keep clock trials separate. Pool only contiguous, unchanged CS boundaries."""
    clients = defaultdict(list)
    for r in records:
        key = r["run"] + {"steady": "S", "interval": "I", "clock": "C"}[r["mode"]] + str(int(r["probe"]))
        clients[key].append(r["end"]-r["start"])
    batches = {}
    for key, durations in clients.items():
        info = capture["runs"][key]
        if key[1] != "C":
            batches[key] = driver(info["before"]["stat"], info["after"]["stat"], durations)
            continue
        checks = info["ticks"]
        require(len(checks) == 32, "missing before/after tick checks")
        for i, (u, v, tick, a, b, check) in enumerate(checks):
            require(u < v <= check and a < b and
                    (i % 16 == 0 or (checks[i-1][1] == u and checks[i-1][4] <= a)),
                    "invalid short-loop clock check")
        stable = [c for c in checks if c[1] == c[-1]]
        batches[key] = dict(stable=len(stable), common=info["common"],
                            matches=sum(v-u == t for u, v, t, *_ in stable),
                            delta=distribution(v-u for u, v, *_ in stable),
                            read_window=distribution((c[4]-c[3])/54 for c in checks),
                            read_age=distribution((c[4]-c[1]*54)/54 for c in stable)
                            if info["common"] else None)
    for name, modes in (("steady", "S"), ("interval", "I"), ("pooled", "SI")):
        runs = [k for k in capture["runs"] if k in clients and k[1] in modes]
        blocks = [capture["runs"][k] for k in runs]
        if not blocks or any(snapshot(a["after"]["stat"]) != snapshot(b["before"]["stat"])
                             for a, b in zip(blocks, blocks[1:])):
            batches[name] = None
            continue
        batches[name] = driver(blocks[0]["before"]["stat"], blocks[-1]["after"]["stat"],
                               [v for k in runs for v in clients[k]])
    return batches
