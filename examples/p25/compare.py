"""Compare logical readbacks and validate the client-side G2D evidence."""
import math
import re
import statistics
import struct

from cases import FRAME, PLAN, SIZE, WORDS, fnv, require, span


def tolerances(specs):
    result = {}
    for spec in specs:
        entry, a, r = spec.split(":")
        a, r = float(a), float(r)
        require(entry in {"gemm", "q4_0_row", "q8_0_row", "q6k_gemv"} and
                entry not in result and all(math.isfinite(x) and x >= 0 for x in (a, r)),
                "expected a unique terminal FP kernel and finite nonnegative tolerances")
        result[entry] = (a, r)
    return result


def mismatch(expected, actual, name, plan, limits):
    require(len(expected) == len(actual) == FRAME, "missing or extra output bytes")
    if actual == expected:
        return None
    region = plan[3]
    tickets = {1: set(range(11, 11+259)), 2: set(range(17, 17+3*259, 3))}
    for j in range(WORDS*4):
        bo, index = divmod(j, WORDS)
        logical = index - bo - 1
        offset = j*4
        a, = struct.unpack_from("<I", actual, offset)
        e, = struct.unpack_from("<I", expected, offset)
        want = f"0x{e:08x}"
        if name == "tickets" and bo in tickets and 0 <= logical < 259:
            if a in tickets[bo]:
                tickets[bo].remove(a)
                continue
            want = "unused member of " + ("11..269" if bo == 1 else "17..791 step 3")
        elif a == e:
            continue
        elif name in limits and region and bo == region[0] and 0 <= logical < region[1]:
            x, = struct.unpack_from("<f", expected, offset)
            y, = struct.unpack_from("<f", actual, offset)
            atol, rtol = limits[name]
            if math.isfinite(y) and abs(x-y) <= atol + rtol*abs(x):
                continue
        return dict(bo=bo, index=index, expected=want, actual=f"0x{a:08x}")
    return None


class Evidence:
    """Consume records in order. Reject missing, repeated or stale dispatches."""
    def __init__(self, directory, sample, source):
        self.source = source
        self.handles = {}
        self.timing = None
        self.tag = "".join(f"{x:08x}" for x in struct.unpack("<4I", sample))
        self.data = (directory / "output.bin").read_bytes()
        require(len(self.data) == len(PLAN)*FRAME, f"{source} wrong output size")
        for end in range(FRAME, len(self.data)+1, FRAME):
            require(self.data[end-32:end-16] == sample, f"{source} stale or mixed readbacks")
        self.lines = iter((directory / "check.log").read_text().splitlines())
        if source == "PI":
            self.expect("PI g2d_version=71")
            self.expect("device=VideoCore VII (V3D 7.1)")
        else:
            self.expect("kuda: g2d probe rc=0 version=71")
            self.expect("device=GEMU (V3D 7.1)")
        ids = [self.match(r"segment=(\d+) bytes=" + str(n))[1] for n in [256] + [SIZE]*4]
        require(len(set(ids)) == 5, "aliased allocations")
        self.ids = ids[1:] + ids[:1]

    def match(self, pattern):
        line = next(self.lines, "")
        match = re.fullmatch(pattern, line)
        require(match, f"{self.source} invalid or missing log line {line!r}, expected {pattern}")
        return match

    def expect(self, text):
        return self.match(re.escape(text))

    def dispatch(self, number, case, blob, before):
        name, groups, local, _ = case
        reset, args, params, _ = PLAN[number-1]
        if reset:
            self.expect("sample=" + self.tag)
        if name not in self.handles:
            if self.source == "GEMU":
                self.match(r"segment=\d+ bytes=" + str(len(blob)))
            m = self.match(self.source + r" CL_PROGRAM handle=(\d+) bytes=" +
                           str(len(blob)) + " fnv=" + fnv(blob))
            require(m[1] not in self.handles.values(), "reused program handle")
            self.handles[name] = m[1]
        handle = self.handles[name]
        bindings = []
        for i in map(int, args):
            offset, length = span(i)
            checksum = fnv(before[i*SIZE:(i+1)*SIZE]) if i < 4 else "00000000"
            bindings.append(f"{self.ids[i]}/{offset}/{length}/{(length-offset)//4}/{checksum}")
        self.expect("request uniforms " + " ".join(map(str, params)) +
                    " bindings " + " ".join(bindings))
        record = f"{self.source} CL_DISPATCH=0 handle={handle} groups={groups},1,1 local={local}"
        if self.source == "GEMU":
            m = self.match(record + f" fence=complete waves={groups*local//16}" + r" steps=([1-9]\d*)")
            self.steps = int(m[1])
        else:
            self.expect(record)
            if name == "q6k_gemv":
                hz = int(self.match(r"timer_hz=([1-9]\d*) warmup=1")[1])
                ticks = [int(self.match(f"repeat={i} CL_DISPATCH=0 handle={handle}" +
                                        r" ticks=([1-9]\d*)")[1]) for i in range(1, 16)]
                self.timing = dict(hz=hz, ticks=ticks, median_us=statistics.median(ticks)*1e6/hz)
        self.expect(f"done={number} entry={name} sync=0")
        return self.data[(number-1)*FRAME:number*FRAME]

    def finish(self):
        self.expect(f"PASS launches={len(PLAN)} fallback=none")
        require(next(self.lines, None) is None, "trailing records")
