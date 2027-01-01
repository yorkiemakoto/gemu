"""Verify P4.2 directly from the sanitized little-endian observations (Python 3.8+)."""
from collections import Counter, defaultdict
import hashlib
import json
from pathlib import Path
import re
import struct
import zlib

HERE = Path(__file__).resolve().parent
DATA = HERE.parent / "data"
P41 = HERE.parents[1] / "p41/data"
DESIGN = json.loads((HERE/"design.json").read_text())
PLAN = json.loads((P41/"plan.json").read_text())
CASES = PLAN["cases"]
OBS = struct.Struct("<8i2I")
WIN = struct.Struct("<178I")
PILOTS = {"AT1": [0, 6, 72], "BT1": [0, 6, 72], "CT1": [0, 6, 72, 8, 7],
          "AV1": [0, 6, 8, 11, 9, 10, 72]}
CONTROLS = {72: "usleep500", 0: "usleep200", 6: "spin500"}
MODES = dict(S="steady", I="interval", C="clock", T="trial", V="trial")
EDGES = ("idle_before busy_before busy_after last_before done_after latch_idle_before "
         "latch_before latch_after last_latch_before clear_after clean_idle_before "
         "clean_before clean_after last_clean_before clean_idle_after").split()


def require(ok, why):
    if not ok:
        raise ValueError(why)


def sha(data):
    return hashlib.sha256(data).hexdigest()


def schedule(key):
    run, mode, _ = key
    if mode == "S":
        for r in range(-1, 22):
            def sort(i):
                return sha(("p41-v1/%s/%d/%s" % (run, r, CASES[i]["id"])).encode())
            for i in sorted(range(75), key=sort):
                yield i, r, r, 0, 0, 0
        return
    blocks = []
    if key in PILOTS:
        blocks = [(1, i, 0) for i in PILOTS[key]]
    else:
        for r in range(1, 4):
            def sort(pair):
                i, us = pair
                return sha(("delay-v1/%s/%d/%s/%d" % (run, r, CASES[i]["id"], us)).encode())
            pairs = [(i, us) for i in CONTROLS for us in (0, 100, 250, 400, 600, 750, 1000)]
            blocks.extend((r, i, us) for i, us in sorted(pairs, key=sort))
    seen = set()
    for block, (r, i, us) in enumerate(blocks):
        for j in range(8):
            wire = block if mode == "C" else us if i in seen else -1
            yield i, wire, r, us, block+1, j
            seen.add(i)


def counters(snapshot):
    text = "\n".join(snapshot["stat"])
    parts = []
    for pattern in (r"^cl_dispatch (\d+) avg", r"^cl_program (\d+) avg", r"^cl_free (\d+) avg",
                    r"^v3d dispatch (\d+) timeout (\d+) .* irq off wait (\d+) miss (\d+) "
                    r".* cs n(\d+) p\d+ e\d+ o\d+$"):
        match, = re.findall(pattern, text, re.M)
        parts.extend(map(int, (match,) if isinstance(match, str) else match))
    return parts


def check_log(key, info, seq, entry=False):
    clock = key[1] == "C"
    lines = info["log"]
    require(re.fullmatch(r"timer( \d+){64}", lines[1]), "empty clock controls")
    handles = {}
    if clock:
        require(lines[0] == "clock=%s hz=54000000" % key[0] and len(lines) == 3 and
                lines[-1] == "PASS clock=504" and len(info["ticks"]) == 32, "clock control")
        for old, new, tick, a, b, check in info["ticks"]:
            require(old < new <= check and a <= b and tick > 0, "clock calibration")
    else:
        require(re.fullmatch(r"run="+key[0]+r" g2d=71 device=VideoCore VII \(V3D 7\.1\) "
                             r"hz=54000000 tick_us=\d+ clock_rc=0 gpu_hz=1150000000", lines[0]),
                "device and clock")
        for upload in lines[2:-1]:
            tag, name, h, size, fnv = upload.split()
            k = PLAN["kernels"][name]
            require(tag == "upload" and name not in handles and int(h) >= 0 and
                    int(h) not in handles.values() and int(size) == k["size"] and
                    int(fnv, 16) == k["fnv"], "uploaded program")
            handles[name] = int(h)
        require(set(handles) == {CASES[s[0]]["entry"] for s in seq}, "programs")
        require(lines[-1] == "PASS CL=%d sync=0 guards=ok requests=ok base64=aligned fallback=none"
                % len(seq), "guards, requests, alignment or fallback")
    before, after = [counters(info[p]) for p in ("before", "after")]
    n = 0 if clock else len(seq)
    delta = [b-a for a, b in zip(before, after)]
    require(delta == [n, len(handles), len(handles), delta[3], 0, 0, 0, n] and delta[3] >= n,
            "driver count, timeout or IRQ change")
    require(info["page"] == (16384 if not entry and not clock and key[2] == "1" else 0), "mapping mode")
    return handles, delta[3]-n


def signals(w):
    out = []
    for k, mask in ((25, 0xffffffff), (76, 64), (127, 263)):
        count = w[k]
        require(count <= min(10, w[22]) and not any(w[k+1+5*count:k+51]), "bad signal count")
        levels = []
        for j in range(count):
            off = k+1+j*5
            v, a, b, c, d = w[off:off+5]
            require(not v & ~mask and a <= b and c <= d and
                    ((a, b) == (c, d) or b <= c) and
                    (not levels or (levels[-1][0] != v and levels[-1][4] <= a)), "bad read order")
            levels.append((v, a, b, c, d))
        out.append(levels)
    return out


def phases(row, w, identity, extra):
    start, end = row["start"], row["end"]
    x, y, stale, residual, cfg4, token, same, polls, gap, overflow = w[15:25]
    status, latch, clean = signals(w)
    row["last_l2_after"] = clean[-1][4] if clean else None
    values = [p[0] for p in status]
    row.update(polls=polls, max_gap=gap, initial=x, final=y, cfg4=cfg4, token=token,
               same=bool(same), extra=extra)
    if extra >= 16 or x & 0x0fffffff not in (0x3000, 0x3080) or y != ((x+0x10000000) & 0xffffffff)^128:
        return "assignment"
    if stale or residual or overflow or not polls or not token or token != identity:
        return "identity-or-gap"
    strict = values == [x, x ^ 0x480, y]
    extended = values == [x, x ^ 0x4c0, x ^ 0x480, y]
    if not (strict or extended or values == [x, y]):
        return "unrecognized"
    # An INT pulse may be captured even when STATUS's short high level is missed.
    if [p[0] for p in latch] == [0, 64, 0] and start <= latch[0][3] and latch[2][2] <= end:
        row.update(latch_idle_before=latch[0][3], latch_before=latch[1][1],
                   latch_after=latch[1][2], last_latch_before=latch[1][3], clear_after=latch[2][2])
        if len(clean) >= 3 and [p[0] for p in clean].count(5) == 1 and (
                clean[-2][0] == 5 and clean[-1][0] == 4 and
                latch[2][2] <= clean[-2][1] and clean[-1][2] <= end):
            row.update(clean_idle_before=clean[-3][3], clean_before=clean[-2][1],
                       clean_after=clean[-2][2], last_clean_before=clean[-2][3],
                       clean_idle_after=clean[-1][2])
    if not (strict or extended):
        return "missed-level"
    if not same or status[0][3] < start or status[-1][2] > end:
        return "unmatched-current-or-edge"
    row.update(strict=strict, reason="status", idle_before=status[0][3],
               busy_before=status[1][1], busy_after=status[1][2],
               last_before=status[-2][3], done_after=status[-1][2])
    return None


def clock_pair(row, w, prefix, off):
    fields = ["u1", "cnt1", "ns", "tick_us", "cnt2", "u2"]
    vals = list(w[off:off+6])
    if row["probe"]:
        u1, a, ns, tick, b, u2 = vals
        require(u1 <= u2 and a <= b and tick > 0 and
                (b <= row["start"] if prefix == "pre" else row["end"] <= a), "clock pair")
        vals[2] = u1*1000 + (ns if ns < 2**31 else ns-2**32)
    else:
        vals = [None]*6
    row.update({prefix+"_"+k: v for k, v in zip(fields, vals)})


def decode(key, info, raw):
    seq = list(schedule(key))
    handles, extra = check_log(key, info, seq)
    clock, probe = key[1] == "C", key[2] == "1"
    size = 160 if key in ("AT1", "BT1") else WIN.size
    require(info["window"] == size, "record width")
    offset = 16*size if key in ("CT1", "AV1") else 0
    if offset:
        for i in range(16):
            w = WIN.unpack_from(raw, i*size)
            status, latch, _ = signals(w)
            require(w[15] == w[16] and w[22] and not w[24] and
                    [x[0] for x in status] == [w[15]] and [x[0] for x in latch] == [0],
                    "quiet-window transition")
    pos = offset+len(seq)*size
    window = struct.Struct("<%dI" % (size//4))
    windows = [window.unpack_from(raw, offset+i*size) for i in range(len(seq))]
    owners = defaultdict(Counter)
    if size == WIN.size and probe and not clock:
        for s, w in zip(seq, windows):
            owners[CASES[s[0]]["entry"]][w[20]] += 1
    ids = {k: c.most_common(1)[0][0] for k, c in owners.items()
           if c.most_common(1)[0][1]*2 > sum(c.values())}
    unique = Counter(ids.values())
    rows, last = [], 0
    for j, ((idx, wire, rnd, delay, block, within), w) in enumerate(zip(seq, windows)):
        c = CASES[idx]
        r, i, handle, *rc, a, length = OBS.unpack_from(raw, pos)
        pos += OBS.size
        expected = (list(CONTROLS).index(idx), 0) if clock else (idx, handles[c["entry"]])
        require((i, handle) == expected and r == wire and rc == [0]*5, "order, handle or status")
        require(last <= a and length > 0 and a+length < 2**32, "call bounds")
        if key[1] == "S":
            require(not any(w[:3]), "unexpected delay")
        else:
            require(w[0] == delay and last <= w[1] <= w[2] <= a and
                    w[2]-w[1] >= delay*54, "added wait")
        last = a+length
        row = dict.fromkeys(EDGES)
        row.update(run=key[0], mode=MODES[key[1]], probe=probe, seq=j,
                   id=CONTROLS[idx] if clock else c["id"], round=rnd, block=block,
                   within=within, warmup=rnd <= 0 if key[1] == "S" else within == 0,
                   delay_us=delay, wait_ticks=w[2]-w[1], hz=54000000, start=a, end=last,
                   strict=False, reason=None, miss=None, common=info["common"])
        clock_pair(row, w, "pre", 3)
        clock_pair(row, w, "post", 9)
        if not probe or clock:
            require(not any(w[15 if probe else 3:]), "unexpected probe")
        elif size == WIN.size:
            ident = ids.get(c["entry"])
            row["miss"] = phases(row, w, ident if unique[ident] == 1 else None, extra)
        rows.append(row)
    if not clock:
        for i in sorted({s[0] for s in seq}):
            c = CASES[i]
            end = pos+c["output_bytes"]
            require(sha(raw[pos:end]) == c["output_sha256"], "readback "+c["id"])
            pos = end
    require(pos == len(raw), "trailing or missing bytes")
    return rows


def verify_pins():
    provenance = json.loads((DATA/"provenance.json").read_text())
    for name, digest in provenance["files"].items():
        require(sha((DATA/name).read_bytes()) == digest, "file digest "+name)
    main = json.loads((DATA/"capture.json").read_text())["files"]
    entry = json.loads((DATA/"entry/capture.json").read_text())["files"]
    require(main["run"]["sha256"] == provenance["clients"]["main"] and
            entry["run"] == provenance["clients"]["entry"] and
            all(main[k]["sha256"] == entry[k] for k in ("client.h", "plan.h", "p41.v3d", "payload")),
            "client or shared input identity")
    for name, calls in (("snapshot", 13518), ("entry", 10350)):
        pair = provenance[name]
        before, after = pair["before"], pair["after"]
        require(before["identity"] == after["identity"] and
                "raspberry-pi5-2g" in before["identity"][0] and
                len(before["identity"]) == 3 and pair["cleanup"].endswith("confirmed absent"),
                "board identity, original files or cleanup")
        delta = [b-a for a, b in zip(counters(before), counters(after))]
        require(delta[0] == delta[7] == calls and delta[1] == delta[2] and
                delta[4:7] == [0, 0, 0], "cross-process counters")
    require(sha((HERE/"design.json").read_bytes()) ==
            json.loads((HERE/"criteria.json").read_text())["parent_sha256"] and
            sha((HERE/"criteria.json").read_bytes()) ==
            json.loads((HERE/"criteria2.json").read_text())["parent_sha256"], "protocol chain")


def verify(path=DATA):
    if path == DATA:
        verify_pins()
    meta = json.loads((path/"capture.json").read_text())
    require(sha((P41/"plan.json").read_bytes()) == DESIGN["plan_sha256"] == meta["plan_sha256"]
            and meta["files"]["p41.v3d"]["sha256"] == PLAN["image_sha256"]
            and meta["files"]["payload"]["sha256"] == PLAN["payload_sha256"], "workload")
    for name, digest in meta["source"].items():
        require(sha((HERE/name).read_bytes()) == digest, "source "+name)
    require(list(meta["runs"]) == list(PILOTS)+DESIGN["sequence"], "process list")
    batches = {}
    for key, info in meta["runs"].items():
        raw = zlib.decompress((path/(key+".obs.zlib")).read_bytes())
        if "readback" in info:
            require(re.fullmatch("[A-C][STIV][01]\\.result\\.zlib", info["readback"]), "result name")
            raw += zlib.decompress((path/info["readback"]).read_bytes())
        require(sha(raw) == info["raw_sha256"] and hashlib.md5(raw).hexdigest() == info["md5"],
                "transfer or wire checksum "+key)
        batches[key] = decode(key, info, raw)
    for key in ("CT1", "AV1"):
        require(any(r["reason"] and r["initial"] >> 28 == 15 for r in batches[key]), "wrap")
        require(any(r["reason"] and not r["strict"] and r["id"] == "chain_g4"
                    for r in batches[key]), "multi-group validation")
    return batches


def records():
    return [r for key, rows in verify().items() if key[1] in "SI" for r in rows]


def clock_records():
    return [r for key, rows in verify().items() if key[1] == "C" for r in rows]


if __name__ == "__main__":
    import argparse

    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("archive", nargs="?", type=Path, default=DATA,
                        help="fresh capture directory, without the historical provenance checks")
    args = parser.parse_args()
    for key, rows in verify(args.archive.resolve()).items():
        print(key, len(rows), "strict", sum(r["strict"] for r in rows),
              "extended", sum(bool(r["reason"]) for r in rows))
