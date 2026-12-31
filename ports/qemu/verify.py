#!/usr/bin/env python3
"""Strict, offline verification of serial, DMA and GIC traces from boot.py."""
import argparse
from collections import defaultdict
import hashlib
from pathlib import Path
import re
import struct
import sys

from pair_add import fixture, reference, TRACE, N, GUARD
from timing import add_options, selected, compare_fixture, Clock, NEVER


def check(ok, reason):
    if not ok:
        raise ValueError(reason)


class Job:
    def __init__(self, token, config, table, timing):
        self.token = token
        self.cfg = tuple(config)
        self.table = table
        self.reads = defaultdict(list)
        self.writes = []
        self.write_samples = []
        self.events = []
        self.cpu = None
        self.retired = None
        self.clock = Clock(timing) if timing else None

    def word(self, pa):
        values = self.reads.get(pa)
        check(values and len(set(values)) == 1, f"missing or inconsistent read PA={pa:#x}")
        return values[0]

    def translate(self, va, write=False):
        pte = self.word(self.table + (va >> 12) * 4)
        check(pte & (1 << 28) and (not write or pte & (1 << 29)), f"PTE {va:#x}")
        return ((pte & 0xffffff) << 12) | (va & 4095)

    def fetch(self, va, count):
        return struct.pack(f"<{count}I", *(self.word(self.translate(va + i * 4))
                                           for i in range(count)))

    def binding(self, va, size, write):
        """Check all GPU pages backing a contiguous guest SSBO range."""
        pa = self.translate(va, write)
        for offset in range(4096 - va % 4096, size, 4096):
            check(self.translate(va + offset, write) == pa + offset, "SSBO page mismatch")
        return pa

    def finish(self):
        # IRQ assertion runs inside the step. W1C drops the level inside
        # gemu_mmio_write, just before the trace of the accepted write.
        expected = ["raise", "dist1", "iar", "eoir", "done", "lower",
                    "dist0", "w1c", "clear", "mask"]
        check(self.events == expected, f"token {self.token} IRQ order {self.events}")
        check(self.retired and self.retired[2] == len(self.writes) > 0, "retired stores")


def parse_trace(path, masked=0, timing=None):
    jobs = []
    job = None
    table = None
    config = [0] * 8
    pending = []
    for line in path.read_text().splitlines():
        if line.startswith("gicv3_dist_set_irq "):
            match = re.search(r"interrupt (281|282) level changed to (\d+)", line)
            if match:
                check(job and match[1] == "281", "out-of-job or HUB interrupt")
                job.events.append("dist" + match[2])
        elif line.startswith("gicv3_icc_"):
            if line.endswith((" value 0x119", " value 0x11a")):
                check(job and line.endswith("0x119"), "unexpected IAR or EOIR")
                cpu = line.split(" cpu ")[1].split()[0]
                if job.cpu is None:
                    job.cpu = cpu
                check(cpu == job.cpu, "IAR and EOIR on different CPUs")
                job.events.append("iar" if "ICC_IAR1" in line else "eoir")
        elif line.startswith("gemu_v3d_"):
            kind, *fields = line.split()
            data = {key: int(v, 0) for key, v in (kv.split("=") for kv in fields)}
            if kind == "gemu_v3d_mmio":
                check(data["status"] == 0, line)
                write, addr, val = data["write"], data["offset"], data["data"]
                if write and addr == 0x1204:
                    table = val << 12
                if write and 0x8930 <= addr <= 0x894c:
                    config[(addr - 0x8930) // 4] = val
                if job:
                    event = {(0, 0x8050, 64): "done", (1, 0x8058, 64): "w1c",
                             (0, 0x8050, 0): "clear", (1, 0x8060, 64): "mask"}
                    key = write, addr, val
                    check(key in event, f"unexpected MMIO while waiting for ISR: {line}")
                    job.events.append(event[key])
                    if event[key] == "mask":
                        if job.token == masked:
                            check(job.events == ["mask"], "unexpected completion in masked case")
                        else:
                            job.finish()
                        job = None
                else:
                    pending.append((write, addr, val))
            elif kind == "gemu_v3d_submit":
                check(not job and table and data["token"] == len(jobs) + 1, line)
                mask_reg = 0x8060 if data["token"] == masked else 0x8064
                before = [(1, 0x8058, 64), (0, 0x8050, 0), (1, mask_reg, 64)]
                before += [(1, 0x8930 + i * 4, config[i]) for i in (1, 2, 3, 4, 5, 6, 7, 0)]
                check(pending[-len(before):] == before, "stale DONE or wrong submission order")
                pending.clear()
                job = Job(data["token"], config, table, timing)
                jobs.append(job)
            else:
                check(job and data["token"] == job.token, line)
                clock = job.clock
                if kind == "gemu_v3d_dma":
                    check(not job.events and not job.retired and
                          (not clock or clock.next != NEVER), "late DMA")
                    if data["write"]:
                        job.writes.append((data["pa"], data["data"]))
                    else:
                        job.reads[data["pa"]].append(data["data"])
                elif kind == "gemu_v3d_irq":
                    check(data["core"] == 1 and data["stores"] == len(job.writes), line)
                    if data["level"] and clock:
                        check(clock.next != NEVER and not job.events, "IRQ outside final advance")
                    job.events.append("raise" if data["level"] else "lower")
                elif kind == "gemu_v3d_advance":
                    check(clock and not job.retired, line)
                    clock.advance(data)
                    # The core emits DMA and IRQ callbacks synchronously,
                    # before the trace of the advance that executed them.
                    count = len(job.writes) - len(job.write_samples)
                    job.write_samples.extend([clock.ns] * count)
                    check(not job.events or clock.next == NEVER, "IRQ before final advance")
                elif kind == "gemu_v3d_timing":
                    check(clock and not job.retired, line)
                    clock.complete(data)
                elif kind == "gemu_v3d_retire":
                    check(data["status"] == 0 and not job.retired, line)
                    check(not clock or clock.stats, "missing timing evidence")
                    job.retired = data["steps"], data["waves"], data["stores"]
                else:
                    raise ValueError(line)
    check(not job and jobs, "unfinished or absent native submission")
    if masked:
        check(len(jobs) == masked, "submitted after timeout or wrong timeout ticket")
        check(pending[:3] == [(0, 0x8050, 64), (0, 0x8900, masked << 4),
                              (0, 0x805c, 0xffffffff)], "missing masked DONE diagnostics")
    return jobs


def driver_records(text, jobs, masked=0):
    """Check tickets, sequences and waiter IDs independently of kernel state."""
    for marker in ("P35 DT present coherent reg=b000000 spi=249,250",
                   "P35 ready core=281 irq=strict", "P35 CL ready=1"):
        check(marker in text, marker)
    submissions = re.findall(r"P35 submit=(\d+) cfg=([0-9a-f,]+)", text)
    handlers = re.findall(r"P35 isr=(\d+) irq=(\d+) seq=(\d+)->(\d+) w1c=([0-9a-f]+) "
                          r"after=([0-9a-f]+) waiter=(-?\d+) wake=(-?\d+) parks=(\d+)", text)
    completed = len(jobs) - int(bool(masked))
    check(len(submissions) == text.count("P35 submit=") == len(jobs), "submission count")
    check(len(handlers) == text.count("P35 isr=") == completed, "ISR count")
    for job, submit in zip(jobs, submissions):
        token = job.token
        check(f"P35 MMU pt={job.table:08x} ctl=060d0c01 debug=00000660" in text,
              f"page table mismatch token {token}")
        check(int(submit[0]) == token and tuple(int(x, 16) for x in submit[1].split(",")) == job.cfg,
              f"CFG mismatch token {token}")
        if token == masked:
            fail = (rf"P35 FAIL id={token} seq={completed}->{completed} "
                    rf"sts=40 busy={token}0 mask=ffffffff parks=[1-9]\d*")
            check(text.count("P35 FAIL") == 1 and re.search(fail, text) and
                  "V3D wedged (strict IRQ failure)" in text, "missing IRQ timeout evidence")
            continue
        ticket, irq, before, after, ack, clear, waiter, wake, parks = handlers[token - 1]
        check((int(ticket), int(irq), int(before), int(after)) == (token, 281, token - 1, token),
              f"stale ISR token {token}")
        check(int(ack, 16) == 64 and int(clear, 16) == 0 and
              int(waiter) > 0 and waiter == wake and int(parks) > 0, f"wake token {token}")
    return handlers


def check_driver(text, jobs, masked=0, legacy=False):
    handlers = driver_records(text, jobs, masked)
    completed = len(handlers)
    if not legacy:
        wakes = re.findall(r"P35 kernel wake=[^\n]*", text)
        expected = [f"P35 kernel wake={h[6]} blocked=1 released=1" for h in handlers]
        check(wakes == expected, f"kernel wake mismatch: {wakes}, expected {expected}")
    print(f"PASS {len(jobs)} native CFG0 commits, {completed} GIC IAR1/EOIR1=281, "
          f"ISR seq=0->{completed}, {completed} W1C + wake, no completion polling")
    if masked:
        print(f"PASS token={masked} masked DONE, no GIC delivery or wake, guest quarantined device")


def standalone(job, gemu, run, index, a, b, result):
    # The altered vector is a synthetic host fixture. Never label it as Pi.
    path = TRACE
    if index:
        raw = bytearray(TRACE.read_bytes())
        struct.pack_into("<I", raw, 16, 2)
        start = 64 + 7508 + 8 + 12
        raw[start:start + 4096] = a
        start += 4108
        raw[start:start + 4096] = b
        raw[-4096:] = result
        path = run / "changed.gemutrace"
        path.write_bytes(raw)
    compare_fixture(job, gemu, path, run)


def check_pair_dma(job, i):
    code, prefix, inputs, pi = fixture()
    check(job.retired == (2099, 64, N), f"retirement {i}")
    check(job.cfg[:5] == (0x80000, 0x10000, 0x10000, 0x707180, 64) and
          job.cfg[5] & 7 == 5 and job.cfg[7] == 0, f"geometry {i}")
    check(job.fetch(job.cfg[5] & ~7, len(code) // 4) == code, "QPU words")
    uniforms = struct.unpack("<8I", job.fetch(job.cfg[6], 8))
    check(uniforms[:5] == prefix, "expanded uniforms")
    a_va, b_va, out_va = uniforms[5:]
    a = GUARD + struct.pack("<1003f", *[(j % 127 - 63 + 7*i) * 0.25 for j in range(N)]) + GUARD*20
    b = struct.pack("<1003f", *[(j % 37 - 18 - 3*i) * 0.125 for j in range(N)]) + GUARD*21
    check(job.fetch(a_va, N) == a[4:4+4*N] and job.fetch(b_va, N) == b[:4*N], "DMA inputs")
    result = reference(a, b)
    if i == 0:
        check([a, b] == inputs[:2] and result == pi, "Pi inputs or output differ")
    else:
        check([a, b] != inputs[:2] and result != pi, "second input must differ")
    writes = {job.translate(out_va + 4*j, True): value
              for j, value in enumerate(struct.unpack_from(f"<{N}I", result))}
    check(len(writes) == len(job.writes) == N and writes == dict(job.writes), "DMA output")
    return a_va, b_va, out_va, a, b, result


def pair_bindings(job, a, b, out):
    return [f"P35 ssbo={i} pa={job.binding(va, size, i == 2):08x} size={size} write={int(i == 2)}"
            for i, (va, size) in enumerate(((a, 4092), (b, 4096), (out, 4096)))]


def damaged_rows(text):
    # A PL011 collision may split even the second "P35" marker.
    return [n for n, line in enumerate(text.splitlines(), 1)
            if line.count("P35 ") > 1 or
            ("P35 pair pass=" in line and
             not re.fullmatch(r"P35 pair pass=\d+ dispatch=-?\d+ finish=-?\d+", line))]


def pair_readback(text, i, result):
    rows = re.findall(rf"^P35 words {i} (\d{{4}}) ([0-9a-f]{{64}})$", text, re.M)
    check([int(k) for k, _ in rows] == list(range(0, 1024, 8)), f"guest output rows {len(rows)}/128")
    serial = b"".join(struct.pack("<I", int(row[j:j+8], 16))
                      for _, row in rows for j in range(0, 64, 8))
    check(serial == result, f"guest readback {i}")
    return serial


def check_pair(text, jobs, run, gemu):
    for marker in ("P35 pair probe=0 version=71", "P35 PAIR PASS checked=1003 guards=21 runs=2"):
        check(marker in text, marker)
    check(len(jobs) == 2 and jobs[0].cfg == jobs[1].cfg, "expected same CFG0-7 twice")
    bindings = []
    for i, job in enumerate(jobs):
        check(f"P35 pair pass={i} dispatch=0 finish=0" in text, f"guest pass {i}")
        a_va, b_va, out_va, a, b, result = check_pair_dma(job, i)
        bindings.extend(pair_bindings(job, a_va, b_va, out_va))
        serial = pair_readback(text, i, result)
        (run / f"output-{i}.bin").write_bytes(serial)
        standalone(job, gemu, run, i, a, b, result)
        print(f"PASS pair_add token={job.token} code={job.cfg[5] & ~7:#x} "
              f"uniforms={job.cfg[6]:#x} A={a_va:#x} B={b_va:#x} out={out_va:#x} "
              f"bitwise={N} guards=21 historical_Pi={i == 0} sha256={hashlib.sha256(serial).hexdigest()}")
    check(re.findall(r"P35 ssbo=[^\n]+", text) == bindings, "pair SSBO address or range")


def verify(run, test, gemu, timing=None):
    if test == "all-off":
        verify(run, "off", gemu)
        verify(run, "kuda-off", gemu)
        return
    text = (run / "serial.log").read_text(errors="replace").replace("\r", "")
    trace = run / "trace.log"
    for marker in ("aarch64-16k", "SMP bring-up done", "mount published", "\nGEMU_END"):
        check(marker in text, marker)
    for marker in ("data-abort", "data abort at", "[coredump]", "reason=no_reply"):
        check(marker not in text, marker)
    masked = {"masked": 1, "kuda-masked": 1, "kuda-second": 2}.get(test, 0)
    if not masked:
        check("P35 FAIL" not in text, "guest IRQ failure")
    if test in ("cpu", "off", "off-v2", "smoke", "kuda-off", "force-cpu", "bounds"):
        check("gemu_v3d_submit" not in trace.read_text(), "unexpected submission")
        if test == "smoke":
            check("94 checks, 0 failures" in text and "DLTEST: PASS" in text, "dltest")
            print("PASS stock guest dltest")
            return
        raw = trace.read_text()
        check(not re.search(r"interrupt 28[12] |value 0x11[9a]$|gemu_v3d_(irq|dma|retire)", raw, re.M),
              "unexpected device activity or IRQ")
        if test == "bounds":
            for marker in ("P35 CL ready=1", "P35 foreign dma=-12 shm=-12",
                           "P35 shm excess=-12 cacheable=-12", "P35 BOUNDS PASS"):
                check(marker in text, marker)
            check(re.search(r"P35 bounds private=-12 excess=-12 alignment=-12 stale=-12 "
                            r"forged=-12 valid=\d+ child=0", text), "unexpected bounds result")
            print("PASS guest DMA and SHM request controls, no CSD job")
            return
        if test != "force-cpu":
            check("gemu_v3d_" not in raw, "unexpected device")
        if test in ("off", "off-v2", "kuda-off"):
            for marker in ("P35 DT absent or invalid, no V3D MMIO", "P35 CL ready=0",
                           "V3D unavailable"):
                check(marker in text, marker)
        if test in ("kuda-off", "force-cpu"):
            forced = test == "force-cpu"
            probe = "0 version=71" if forced else "-2 version=0"
            if forced:
                check("P35 CL ready=1" in text and "V3D_ENABLE=0" in text, "forced control")
            for marker in (f"P35 kuda probe={probe}", f"device=EwokOS KUDA sim (CPU) forced={int(forced)}",
                           "P35 KUDA REJECT before context"):
                check(marker in text, marker)
            check("P35 KUDA PASS" not in text and "P35 submit=" not in text, "unexpected success")
            print(f"PASS {test} rejected CPU fallback before context creation")
            return
        if test == "cpu":
            for marker in ("device: EwokOS KUDA sim (CPU)", "kuda: g2d probe rc=-2 version=0",
                           "vec_add offset=0: 1027 values OK", "vec_add offset=4: 1027 values OK"):
                check(marker in text, marker)
            print("PASS CPU fallback control only, both vec_add offsets")
            if "RASPI5 V3D KUDA vec_add PASS" not in text:
                print("Full CPU suite did not pass:", *[s for s in text.splitlines() if "expected=" in s])
        else:
            marker = "P35 PAIR FAIL line=16" if test == "off-v2" else "P35 PAIR REJECT no device"
            check("P35 pair probe=-2 version=0" in text and marker in text, "missing absence result")
            check("P35 PAIR PASS" not in text and "P35 submit=" not in text, "unexpected success")
            print("PASS clean device absence")
        return
    check("EwokOS KUDA sim (CPU)" not in text, "CPU fallback rejected")
    damaged = damaged_rows(text)
    check(not damaged, f"interleaved or malformed PL011 records on lines {damaged}")
    jobs = parse_trace(trace, masked, timing)
    check_driver(text, jobs, masked, legacy=test == "pair-v2")
    finishes = {"pair": 2, "pair-v2": 2, "all": 8, "kuda": 6, "kuda-second": 2,
                "kuda-masked": 0, "masked": 0}[test]
    check(re.findall(r"cl_dispatch (\d+) avg", text) == [str(len(jobs))], "dispatch count")
    check(re.findall(r"cl_finish (\d+) avg", text) == ([str(finishes)] if finishes else []),
          "finish count")
    if test == "all":
        from kuda import verify_kuda
        check(text.count("P35 kuda probe=") == 1 and len(jobs) == 5, "expected G2D then KUDA")
        split = text.index("P35 kuda probe=")
        check_pair(text[:split], jobs[:2], run, gemu)
        verify_kuda(text[split:], jobs[2:], run, gemu, 0)
    elif test.startswith("kuda"):
        from kuda import verify_kuda
        verify_kuda(text, jobs, run, gemu, masked)
    elif test == "masked":
        bindings = pair_bindings(jobs[0], *check_pair_dma(jobs[0], 0)[:3])
        if timing:
            compare_fixture(jobs[0], gemu, TRACE, run)
        check(re.findall(r"P35 ssbo=[^\n]+", text) == bindings, "masked pair SSBOs")
        for marker in ("P35 pair pass=0 dispatch=-3 finish=-1", "P35 PAIR FAIL"):
            check(marker in text, marker)
        check("P35 PAIR PASS" not in text, "unexpected success")
        print("PASS 1003 correct stores, guest rejected completion")
    else:
        check_pair(text, jobs, run, gemu)


if __name__ == "__main__":
    if not __debug__:
        sys.exit("run without Python -O")
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("run", type=Path)
    parser.add_argument("--test", choices=["pair", "cpu", "off", "smoke", "kuda", "kuda-off",
                                           "force-cpu", "bounds", "masked", "pair-v2", "off-v2",
                                           "kuda-masked", "kuda-second", "all", "all-off"], default="pair")
    parser.add_argument("--gemu", type=Path, default=Path("build-p4-qemu/gemu/gemu"))
    add_options(parser)
    args = parser.parse_args()
    verify(args.run, args.test, args.gemu, selected(parser, args))
