#!/usr/bin/env python3
"""Deterministic P4 checks on the real virt board using QTest's virtual clock."""
import argparse
from pathlib import Path
import re
import struct
import subprocess
import sys
import tempfile

from pair_add import fixture, reference, GUARD, N, TRACE
from qtest import (ARGS, CFG, CODE, CONFIG, CORE, CORE_LINE, DONE, HUB_LINE, OUT,
                   PAGE, PTI, RW, STATUS, UNIFORM, VALID, frame, machine, options)
from timing import Clock, NEVER, Timing

ROOT = Path(__file__).resolve().parents[2]
LANES = ROOT / "examples/v3d/lanes.bin"
LANE_CFG = (65536, 65536, 65536, 0x110, 1, 0x1005, 0x2000, 0)


def step(q, ns):
    return int(q.call(f"clock_step {ns}"))


def check_trace(path, cfg, expected):
    """Check all scheduled deadlines and IRQ edges, including cancelled jobs."""
    clocks, events = [], []
    for line in path.read_text().splitlines():
        if not line.startswith("gemu_v3d_"):
            continue
        kind, *fields = line.split()
        if kind == "gemu_v3d_mmio":
            continue
        data = {k: int(v, 0) for k, v in (item.split("=") for item in fields)}
        if kind == "gemu_v3d_submit":
            clocks.append(Clock(cfg, exact=True))
            events.append([])
            stores = 0
        assert data["token"] == len(clocks), line
        clock, record = clocks[-1], events[-1]
        if kind == "gemu_v3d_advance":
            clock.advance(data)
        elif kind == "gemu_v3d_timing":
            clock.complete(data)
        elif kind == "gemu_v3d_dma":
            assert clock.next != NEVER and not record, line
            stores += data["write"]
        elif kind == "gemu_v3d_irq":
            assert data["stores"] == stores, line
            record.append(("core" if data["core"] else "hub", data["level"], data["stores"]))
        elif kind == "gemu_v3d_retire":
            assert data["stores"] == stores, line
            assert clock.next == NEVER and bool(clock.stats) == (data["status"] == 0)
            record.append(("retire", data["status"] == 0, data["stores"]))
        else:
            assert kind == "gemu_v3d_submit", line
    assert events == expected, (events, expected)
    return clocks


def delivered(count):
    return [("core", 1, count), ("retire", True, count), ("core", 0, count)]


def lanes(binary, log, cycles, cfg, label, defaults=False):
    """Same code, VAs, geometry and uniforms as examples/p3/lanes.c."""
    args = ["-global", "gemu-v3d.timing=on"] if defaults else cfg.options()
    due = cfg.deadline(cycles)
    with machine(binary, log, "on", args, label) as q:
        q.init()
        for i in range(3):
            q.map((i + 1) * PAGE, frame(i), RW if i == 2 else VALID)
        q.put(frame(0), LANES.read_bytes())
        q.put(frame(1), struct.pack("<I", 0x3000))
        q.put(frame(2), GUARD * 17)
        q.write(CORE + 0x64, DONE)
        start = step(q, 1234567)  # Nonzero origin, unrelated to alignment of cycles.
        q.submit(6, LANE_CFG)
        assert q.get(frame(2), 68) == GUARD * 17
        assert step(q, due - 1) == start + due - 1
        assert q.read(STATUS) == 6 and q.read(CORE + 0x50) == 0
        q.lines(0)
        assert step(q, 1) == start + due
        q.lines(CORE_LINE)
        assert q.read(STATUS) == 16 and q.read(CORE + 0x50) == DONE
        assert q.get(frame(2), 68) == struct.pack("<16I", *range(16)) + GUARD
        q.ack()
        step(q, due)
        q.lines(0)
        if defaults:
            # A new job close to the signed ns horizon must never wrap to
            # the past or spin in a saturated timer callback.
            horizon = (1 << 63) - 1
            assert int(q.call(f"clock_set {horizon - 1}")) == horizon - 1
            q.submit(6, LANE_CFG)
            assert step(q, 1) == horizon and q.read(STATUS) == 22
            q.lines(0)
            q.write(0x30800, 4)
    path = log / f"{label}.trace"
    expected = [delivered(16)]
    if defaults:
        expected.append([])
        assert "timer out of range" in path.read_text()
    clocks = check_trace(path, cfg, expected)
    assert clocks[0].stats["cycles"] == cycles
    return clocks[0]


def pair(binary, log, label, cfg=Timing(), **properties):
    code, prefix, buffers, pi = fixture()
    a, _, initial = buffers
    changed = struct.pack("<1024f", *[i + 1.25 for i in range(1024)])
    assert pi != reference(a, changed)
    with machine(binary, log, "on", cfg.options(**properties), label) as q:
        q.init()
        q.setup(code, prefix, buffers)
        q.write(CORE + 0x64, DONE)
        for i, result in enumerate((pi, reference(a, changed)), 1):
            if i == 2:
                q.put(frame(23), changed)  # Only B changes, including with retained tags.
            q.submit(6)
            q.write(CFG, 0)
            assert q.read(CFG) == CONFIG[0] and q.output() == (initial if i == 1 else pi)
            q.lines(0)
            step(q, 1_000_000)  # QTest stops at every intermediate virtual deadline.
            q.lines(CORE_LINE)
            assert q.output() == result and q.read(STATUS) == i << 4
            q.ack()
    path = log / f"{label}.trace"
    assert path.read_text().count("CFG0 while busy") == 2
    return check_trace(path, cfg, [delivered(N)] * 2)


def controls(binary, log, cycles):
    cfg = Timing(333, 1)
    due = cfg.deadline(cycles)
    code, prefix, buffers, pi = fixture()
    with machine(binary, log, "on", cfg.options(), "controls") as q:
        q.init()
        q.setup(code, prefix, buffers)
        for how in ("SMS", "QMP"):
            q.write(CORE + 0x64, DONE)
            q.submit(6)
            step(q, due // 2)
            partial = q.output()
            assert partial not in (buffers[2], pi) and q.read(STATUS) == 6
            if how == "SMS":
                q.write(0x30800, 4)
            else:
                q.monitor("system_reset", reset=True)
            step(q, due)
            assert not q.read(STATUS) and q.output() == partial and not q.read(CORE + 0x50)
            q.lines(0)
            q.clear_output()
            q.init()

        # Replace a job 1 ns before its final callback. Cross the old
        # deadline with a live new token and fresh RAM.
        q.write(CORE + 0x64, DONE)
        q.submit(6)
        step(q, due - 1)
        q.write(0x30800, 4)
        q.clear_output()
        q.init()
        q.submit(6)
        step(q, 1)
        q.lines(0)
        assert q.output() == buffers[2] and q.read(STATUS) == 6
        # Timers at the boundary run before the subsequent QTest MMIO write.
        step(q, due - 2)
        q.lines(0)
        assert q.read(STATUS) == 6 and not q.read(CORE + 0x50)
        step(q, 1)
        q.lines(0)
        assert q.read(CORE + 0x50) == DONE and q.output() == pi and q.read(STATUS) == 16
        q.write(CORE + 0x64, DONE)
        q.lines(CORE_LINE)
        q.write(CORE + 0x58, 1)
        q.lines(CORE_LINE)
        q.ack()
        q.submit(6)
        step(q, due - 1)
        q.write(CORE + 0x60, DONE)
        step(q, 1)
        q.lines(0)
        assert q.read(CORE + 0x50) == DONE and q.read(STATUS) == 32
        q.ack()
        q.write(CORE + 0x64, DONE)
        q.lines(0)
        q.clear_output()
        q.map(OUT + PAGE, 0, 0)
        q.flush()
        q.submit(6)
        step(q, due)
        assert q.output() == pi[:2048] + buffers[2][2048:]
        assert q.read(STATUS) == 32 and not q.read(CORE + 0x50) and q.read(0x50) == PTI
        q.lines(0)
        q.write(0x64, PTI)
        q.lines(HUB_LINE)
        q.write(0x58, PTI)
        q.lines(0)
    check_trace(log / "controls.trace", cfg, [
        [], [], [], [("retire", True, N), ("core", 1, N), ("core", 0, N)],
        [("retire", True, N)], [("retire", False, 512), ("hub", 1, 512), ("hub", 0, 512)]])
    print("PASS timed SMS/QMP cancellation, fresh tokens, pending unmask, masked W1C, HUB fault")


def packets(binary, log, atomic):
    """Run the short programs from tests/mmio.cpp::timed_packets on the board."""
    label = "atomic" if atomic else "last-store"
    cfg = Timing(1000, 1)
    nop, switch, eidx = 0x38003186bb03f000, 0x38203186bb03f000, 0x39816184bb03f002
    if atomic:
        program = [eidx, 0x3800318df903f143, 0x38833186bb03f000, switch, switch, nop,
                   switch, nop, nop]
        values = [0xdeadbeef + i + 1 for i in range(16)]
    else:
        program = [eidx, switch, switch, nop, switch, 0x3800318bf903f103, 0x3800318cf903f143]
        values = list(range(16))
    code = struct.pack(f"<{len(program)}Q", *program)
    regs = (*LANE_CFG[:5], CODE | 5, UNIFORM, 0)
    _, _, buffers, _ = fixture()
    result = struct.pack("<I", values[-1]) + buffers[2][4:]
    with machine(binary, log, "on", cfg.options(), label) as q:
        for trial in ("measure", "cancel", "repeat"):
            q.write(0x30800, 4)
            q.init()
            q.setup(code, (OUT, 0xffffffc7, 0, 0, 0), buffers)
            q.write(CORE + 0x64, DONE)
            origin = step(q, 1)
            q.submit(6, regs)
            # Discover the drain from the live timer after the packet issues.
            # Replay at both sides of that exact boundary without polling.
            step(q, 50 if trial == "measure" else drain - 1)
            q.lines(0)
            assert q.output() == buffers[2] and q.read(STATUS) == 6
            if trial == "cancel":
                q.write(0x30800, 4)
                step(q, 1000)
                assert q.output() == buffers[2] and not q.read(STATUS)
                q.lines(0)
                continue
            if trial == "measure":
                drain = int(q.call("clock_step")) - origin
                assert 100 < drain < 300
            else:
                assert step(q, 1) - origin == drain
            assert q.output() == result
            if atomic:
                q.lines(0)
                assert q.read(STATUS) == 6
            step(q, 1000)
            q.lines(CORE_LINE)
            assert q.read(STATUS) == 16
            q.ack()
    path = log / f"{label}.trace"
    first, _, last = check_trace(path, cfg, [delivered(16), [], delivered(16)])
    assert first.ns == last.ns >= drain
    writes = re.findall(r"gemu_v3d_dma token=(\d+) write=1 pa=(\w+) data=(\w+)", path.read_text())
    assert [(int(t), int(pa, 16), int(v, 16)) for t, pa, v in writes] == [
        (token, frame(14) + 2048, v) for token in (1, 3) for v in values]
    print(f"PASS {label} packet stores=16 drain_ns={drain} done_ns={first.ns} cancel=clean")


def main():
    if not __debug__:
        sys.exit("run without Python -O")
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build", type=Path, default=Path("build-p4-qemu"))
    build = parser.parse_args().build.resolve()
    binary = build / "obj/qemu-system-aarch64"
    log = Path(tempfile.mkdtemp(prefix="timing-", dir=build / "logs"))
    print(f"Logs in {log}", flush=True)
    for cfg in (Timing(0), Timing(1000, 0)):
        proc = subprocess.run([binary, *ARGS, "-machine", options("on") + ",accel=tcg",
                               *cfg.options()], capture_output=True, timeout=10)
        assert proc.returncode != 0 and b"gemu-v3d:" in proc.stderr, proc.stderr
    direct = subprocess.check_output([build / "gemu/tests/mmio_c11", LANES, "--timing"], text=True)
    assert "PASS MMIO lanes=16 stores=16 CORE0_IRQ=1,0" in direct
    cycles = int(re.search(r"modeled cycles=(\d+)", direct)[1])
    lanes(binary, log, cycles, Timing(), "lanes", defaults=True)
    lanes(binary, log, cycles, Timing(333, 1), "fractional")
    fast = lanes(binary, log, cycles, Timing(2500, 1), "fast")
    assert fast.continuations > 0
    print(f"PASS C11 and QTest lanes={cycles} cycles, stores=16 before IRQ, no early DONE")
    for atomic in (True, False):
        packets(binary, log, atomic)

    base, cold = pair(binary, log, "base")
    direct = subprocess.check_output([build / "gemu/tests/mmio_unit", "timing", TRACE], text=True)
    assert base.ns == cold.ns == int(re.search(r"PASS timed MMIO cycles=(\d+)", direct)[1])
    narrow, _ = pair(binary, log, "narrow", dram_bytes_per_cycle=1)
    slow, _ = pair(binary, log, "pipeline", mul_interval=8)
    first, warm = pair(binary, log, "cache", keep_cache=1)
    assert narrow.ns > base.ns and narrow.stats["dram_busy"] > base.stats["dram_busy"]
    assert slow.ns > base.ns and slow.stats["pipeline"] > base.stats["pipeline"]
    assert first.ns == base.ns > warm.ns and first.stats["l1_misses"] > warm.stats["l1_misses"]
    print(f"PASS pair_add virtual_ns default={base.ns} narrow={narrow.ns} "
          f"mul_interval_8={slow.ns} warm={warm.ns}, identical CFG0-7 with new data")
    controls(binary, log, base.stats["cycles"])


if __name__ == "__main__":
    main()
