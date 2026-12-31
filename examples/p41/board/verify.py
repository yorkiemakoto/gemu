"""Validate every attempt in a full board process and recover the original ticks."""
import csv
import io
import json
from pathlib import Path
import re
import struct
import sys

from prepare import BURSTS, DATA, ROUNDS, RUNS, digest, order

OBS = struct.Struct("<8i2I")
FIELDS = ("run", "round", "id", "ticks", "hz")


def require(ok, reason):
    if not ok:
        raise ValueError(reason)


def expected(run, cases):
    for r in range(-1, ROUNDS+1):
        for index in order(run, r, cases):
            yield r, index
    ids = [c["id"] for c in cases]
    for name in BURSTS:
        for j in range(ROUNDS+1):
            yield ROUNDS+1+j, ids.index(name)


def stats(lines):
    text = "\n".join(lines)
    cl = re.search(r"^cl_dispatch (\d+) avg", text, re.M)
    cs = re.search(r"^v3d dispatch (\d+) timeout (\d+) .* cs n(\d+)", text, re.M)
    require(cl and cs, "missing driver snapshot")
    return [int(x) for x in cl.groups()+cs.groups()]


def record(path, run):
    result = {"log": (path / (run+".log")).read_text().splitlines()}
    for phase in ("before", "after"):
        prefix = path / (run+"-"+phase)
        result[phase] = dict(cpu=json.loads(prefix.with_suffix(".json").read_text()),
                             stat=prefix.with_suffix(".stat").read_text().splitlines())
    return result


def decode(info, run, plan, raw, sequence=None):
    require(run in RUNS, "unknown run")
    log = info["log"]
    m = re.fullmatch(r"run=([A-C]) g2d=71 device=VideoCore VII \(V3D 7\.1\) "
                     r"hz=(\d+) tick_us=\d+ clock_rc=-?\d+ gpu_hz=\d+", log[0])
    require(m and m[1] == run and int(m[2]) > 0, "invalid native device or timer")
    hz = int(m[2])
    require(log[1].startswith("timer ") and len(log[1].split()) == 65 and
            all(int(v) >= 0 for v in log[1].split()[1:]), "missing clock controls")
    handles = {}
    for line in log[2:-1]:
        tag, name, handle, size, checksum = line.split()
        k = plan["kernels"][name]
        require(tag == "upload" and name not in handles and int(handle) >= 0 and
                int(handle) not in handles.values() and
                (int(size), int(checksum, 16)) == (k["size"], k["fnv"]), "program mismatch")
        handles[name] = int(handle)
    cases = plan["cases"]
    if sequence is None:
        sequence = list(expected(run, cases))
    selected = {i for _, i in sequence}
    require(set(handles) == {cases[i]["entry"] for i in selected}, "missing upload")
    rows, end, pos = [], 0, 0
    for r, index in sequence:
        round_no, ident, h, *status, start, elapsed = OBS.unpack_from(raw, pos)
        pos += OBS.size
        c = cases[index]
        require((round_no, ident, h) == (r, index, handles[c["entry"]]), "order or handle")
        require(status == [0]*5, "CL, launch, wait, sync or verification failure")
        require(start >= end and elapsed > 0 and start + elapsed < 2**32, "invalid interval")
        end = start + elapsed
        rows.append((run, r, c["id"], elapsed, hz))
    require(log[-1] == "PASS CL=%d sync=0 guards=ok requests=ok base64=aligned fallback=none"
            % len(rows), "missing completion")
    before = stats(info["before"]["stat"])
    after = stats(info["after"]["stat"])
    cl, total, timeout, cs = [a-b for a, b in zip(after, before)]
    require(cl == cs == len(rows) and total >= cs and timeout == 0, "driver counters")
    obs = raw[:pos]
    for i in sorted(selected):
        c = cases[i]
        size = c["output_bytes"]
        require(digest(raw[pos:pos+size]) == c["output_sha256"], "readback " + c["id"])
        pos += size
    require(pos == len(raw), "unexpected observation length")
    return rows, obs


def table(rows):
    out = io.StringIO()
    writer = csv.writer(out, lineterminator="\n")
    writer.writerow(FIELDS)
    writer.writerows(rows)
    return out.getvalue()


if __name__ == "__main__":
    path, run = Path(sys.argv[1]), sys.argv[2]
    plan = json.loads((DATA / "plan.json").read_text())
    rows, _ = decode(record(path, run), run, plan, (path / (run + ".out")).read_bytes())
    with (path / (run+".csv")).open("x") as file:
        file.write(table(row for row in rows if 1 <= row[1] <= ROUNDS))
    print("verified", run, len(rows), "observations")
