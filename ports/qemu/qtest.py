#!/usr/bin/env python3
"""Exercise an actual virt board over QTest and QMP. No GEMU library imports."""
import argparse
from contextlib import ExitStack, contextmanager
import hashlib
import json
import os
from pathlib import Path
import socket
import struct
import subprocess
import sys
import tempfile

from pair_add import fixture, reference, N, GUARD

BASE, CORE, CFG, STATUS = 0x0b000000, 0x8000, 0x8930, 0x8900
DONE, PTI, WRV = 64, 16, 32
GICD = 0x08000000
CORE_LINE, HUB_LINE = 1 << (281 % 32), 1 << (282 % 32)
TABLE = 0x41000000
PAGE, VALID, RW, CTL = 4096, 1 << 28, 3 << 28, 0x060d0c01
CODE, UNIFORM = 0x17000fe0, 0x24100ff0
A, B, OUT = 0x32102000, 0x42204000, 0x50306800
CONFIG = (8 << 16, 1 << 16, 1 << 16, 0x707180, 64, CODE | 5, UNIFORM, 0)
MACHINE = "virt-11.1,gic-version=3,highmem=on"
ARGS = ["-cpu", "max", "-m", "256", "-nodefaults", "-display", "none",
        "-monitor", "none", "-serial", "none", "-nic", "none"]


def frame(i):
    return TABLE + (4 << 20) + PAGE * i


def pte(va):
    return TABLE + 4 * (va >> 12)


def options(mode):
    return MACHINE + (f",gemu-v3d={mode}" if mode != "default" else "")


def check_dtb(binary, log, mode):
    path = log / f"{mode}.dtb"
    machine = options(mode)
    subprocess.run([binary, *ARGS, "-machine", f"{machine},accel=tcg,dumpdtb={path}"],
                   check=True, timeout=15)

    def get(*args):
        return subprocess.check_output(["fdtget", *args[:1], path, *args[1:]],
                                       text=True).strip()

    node = "/v3d@b000000"
    assert (node[1:] in get("-l", "/").split()) == (mode == "on")
    if mode == "on":
        assert get("-ts", node, "compatible") == "gemu,v3d-7.1"
        assert get("-tx", node, "reg") == "0 b000000 0 40000"
        assert get("-tx", node, "interrupts") == "0 f9 4 0 fa 4"
        assert get("-ts", node, "interrupt-names") == "core0 hub"
        assert "dma-coherent" in get("-p", node).split()


class Board:
    def __init__(self, qtest, qmp):
        self.qtest = qtest
        self.qmp = qmp
        assert "QMP" in json.loads(qmp.readline())
        self.monitor("qmp_capabilities")

    def monitor(self, command, reset=False):
        self.qmp.write((json.dumps({"execute": command}) + "\n").encode())
        self.qmp.flush()
        received = False
        while True:
            data = json.loads(self.qmp.readline())
            if data.get("event") == "RESET":
                reset = False
            assert "error" not in data, data
            received |= "return" in data
            if received and not reset:
                return

    def call(self, cmd):
        self.qtest.write((cmd + "\n").encode())
        self.qtest.flush()
        result = self.qtest.readline().decode().strip()
        assert result.split()[0] == "OK", (cmd, result)
        return result[2:].strip()

    def read(self, offset):
        return int(self.call(f"readl {BASE + offset:#x}"), 0)

    def write(self, offset, value):
        self.call(f"writel {BASE + offset:#x} {value:#x}")

    def put(self, addr, data):
        self.call(f"write {addr:#x} {len(data)} 0x{data.hex()}")

    def get(self, addr, count):
        return bytes.fromhex(self.call(f"read {addr:#x} {count}")[2:])

    def clock(self, ticks=20):
        self.call(f"clock_step {ticks * 10000}")

    def lines(self, expected):
        # ISPENDR8 sees the connected level inputs, without disconnecting
        # either SysBus output for an irq_intercept_out probe.
        lines = int(self.call(f"readl {GICD + 0x220:#x}"), 0)
        assert lines & (CORE_LINE | HUB_LINE) == expected, (lines, expected)

    def map(self, va, pa, flags):
        self.call(f"writel {pte(va):#x} {flags | (pa >> 12):#x}")

    def init(self):
        assert self.read(0x805c) == self.read(0x5c) == 0xffffffff
        self.write(0x1204, TABLE >> 12)
        self.write(0x1230, (1 << 31) | (frame(31) >> 12))
        self.write(0x1200, CTL)
        self.write(0x1000, 1)
        self.flush()
        self.write(CORE + 0x20, 5)

    def flush(self):
        self.write(0x1000, 3)
        self.write(0x1200, CTL | 4)
        assert self.read(0x1000) == 1 and self.read(0x1200) == CTL

    def setup(self, code, prefix, buffers):
        for va, i in [(CODE, 17), (CODE + PAGE, 3), (UNIFORM, 5),
                      (UNIFORM + PAGE, 20), (A, 11), (B, 23), (OUT, 14),
                      (OUT + PAGE, 7)]:
            self.map(va, frame(i), RW if va >= OUT else VALID)
        self.put(frame(18) - 32, code[:32])
        self.put(frame(3), code[32:])
        unif = struct.pack("<8I", *prefix, A + 4, B, OUT)
        self.put(frame(6) - 16, unif[:16])
        self.put(frame(20), unif[16:])
        self.put(frame(11), buffers[0])
        self.put(frame(23), buffers[1])
        self.clear_output()

    def clear_output(self):
        self.put(frame(14) + 2048, GUARD * 512)
        self.put(frame(7), GUARD * 512)

    def output(self):
        return self.get(frame(14) + 2048, 2048) + self.get(frame(7), 2048)

    def submit(self, status=1, config=CONFIG):
        for i in range(1, 8):
            self.write(CFG + 4 * i, config[i])
        self.write(CFG, config[0])
        assert self.read(STATUS) & 15 == status
        assert tuple(self.read(0x8958 + 4 * i) for i in range(8)) == config

    def ack(self):
        self.write(CORE + 0x58, DONE)
        self.lines(0)
        assert not self.read(CORE + 0x50)


@contextmanager
def machine(binary, log, mode, extra=(), label=None):
    opts = options(mode)
    label = label or mode
    with ExitStack() as stack:
        work = Path(stack.enter_context(tempfile.TemporaryDirectory(dir=log)))
        listeners = []
        for name in ("qt", "qm"):
            sock = stack.enter_context(socket.socket(socket.AF_UNIX))
            sock.settimeout(10)
            sock.bind(str(work / name))
            sock.listen(1)
            listeners.append(sock)
        stderr = stack.enter_context((log / f"{label}.stderr").open("wb"))
        args = [binary, *ARGS, "-machine", opts, "-accel", "qtest",
                "-qtest", "unix:qt", "-qmp", "unix:qm", "-qtest-log", os.devnull,
                "-trace", "enable=gemu_v3d_*", "-d", "guest_errors,invalid_mem",
                "-D", log / f"{label}.trace", *extra]
        proc = subprocess.Popen(args, cwd=work, stderr=stderr)
        try:
            streams = []
            for listener in listeners:
                conn = stack.enter_context(listener.accept()[0])
                conn.settimeout(10)
                streams.append(stack.enter_context(conn.makefile("rwb")))
            board = Board(*streams)
            yield board
            board.monitor("quit")
            assert proc.wait(5) == 0
        finally:
            if proc.poll() is None:
                proc.kill()
                proc.wait()


def exercise(q):
    assert q.call("endianness") == "little"
    assert int(q.call(f"readl {GICD + 4:#x}"), 0) & 31 == 8
    assert [q.read(i) for i in (8, 12, 16, 20, CORE, CORE + 4)] == [
        0x42554856, 0x80117, 0x100, 0xa10, 0x7000000, 0x1431]
    for size, off in [("b", 0), ("w", 0), ("q", 0), ("l", 1)]:
        q.call(f"write{size} {BASE + off:#x} 7")
    q.write(8, 0)
    q.write(0x3fffc, 1)
    assert q.read(0) == 0 and q.read(8) == 0x42554856
    q.write(0x30c00, 1 << 29)
    q.write(0x30800, 4)
    q.lines(0)
    print("PASS DTB, IDENT, rejected widths/alignment/RO/unknown offset, GICv3 INTID 281/282")

    code, prefix, buffers, pi = fixture()
    a, b, initial = buffers
    q.init()
    q.setup(code, prefix, buffers)
    q.write(CORE + 0x64, DONE)
    q.submit()
    q.write(CFG, 0)  # Busy rejection must not replace or reschedule the job.
    assert q.read(CFG) == CONFIG[0] and q.output() == initial
    q.clock(16)  # 2048 instructions, short of the 2099 needed.
    assert q.read(STATUS) == 6
    q.lines(0)
    q.clock(1)
    q.lines(CORE_LINE)
    result = q.output()
    assert result == reference(a, b) == pi
    assert q.read(CORE + 0x50) == DONE and q.read(STATUS) == 16
    q.write(CORE + 0x58, 1)
    q.lines(CORE_LINE)
    q.ack()
    assert q.get(frame(11), PAGE) == a and q.get(frame(23), PAGE) == b
    assert q.get(frame(14), 2048) == q.get(frame(7) + 2048, 2048) == bytes(2048)
    print(f"PASS pair_add CPU=Pi5=QEMU/GEMU bitwise={N} guards=21 "
          f"sha256={hashlib.sha256(result).hexdigest()}")

    changed = struct.pack("<1024f", *[i + 1.25 for i in range(1024)])
    q.put(frame(23), changed)
    q.submit()  # Same CFG0-7, no other change to guest RAM.
    q.clock()
    q.lines(CORE_LINE)
    assert q.read(STATUS) == 32 and q.output() == reference(a, changed) != result
    q.ack()
    q.write(CORE + 0x60, DONE)
    q.put(frame(23), b)
    q.clear_output()
    q.submit()
    q.clock()
    q.lines(0)
    assert q.read(CORE + 0x50) == DONE and q.output() == pi
    q.write(CORE + 0x64, DONE)
    q.lines(CORE_LINE)
    q.ack()
    print("PASS identical CFG0-7 with changed input, fresh DONE, masked pending, unmask, W1C")

    for flags, bit, fault in [(0, PTI, 1 << 20), (VALID, WRV, 1 << 12)]:
        q.clear_output()
        q.map(OUT + PAGE, frame(7) if flags else 0, flags)
        q.flush()
        q.submit()
        q.clock()
        assert q.output() == pi[:2048] + initial[2048:]
        assert q.read(0x1234) == 0x5030700 and q.read(0x1200) == CTL | fault
        assert q.read(0x50) == bit and q.read(CORE + 0x50) == 0
        assert q.read(STATUS) == 48
        q.lines(0)
        q.write(0x64, bit)
        q.lines(HUB_LINE)
        q.write(0x1200, CTL | fault)
        q.lines(HUB_LINE)
        q.write(0x58, bit)
        q.lines(0)
        assert q.read(0x1200) == CTL and not q.read(0x50)
    print("PASS invalid and read-only PTE at VA=0x50307000, stores=512, HUB only, separate W1C")

    q.clear_output()
    q.map(OUT + PAGE, frame(7), RW)
    for va, pa, flags, original in [(CODE, BASE, VALID, 17),
                                     (OUT, BASE, RW, 14),
                                     (B, 0x200000000, VALID, 23)]:
        q.map(va, pa, flags)
        q.flush()
        q.submit()
        q.clock()
        assert q.read(STATUS) == 48 and q.output() == initial
        assert not q.read(0x50) and not q.read(CORE + 0x50)
        q.lines(0)
        q.map(va, frame(original), flags)
    print("PASS rejected self-MMIO and unmapped DMA, no recursive submission or false DONE")

    for how in ("SMS", "QMP"):
        q.flush()
        q.write(CORE + 0x64, DONE)
        q.submit()
        q.clock(4)
        partial = q.output()
        assert q.read(STATUS) & 15 == 6 and partial not in (initial, pi)
        if how == "SMS":
            q.write(0x30800, 4)
        else:
            q.monitor("system_reset", reset=True)
        q.clock()
        assert q.output() == partial and not q.read(STATUS) and not q.read(0x1200)
        assert not q.read(CORE + 0x50) and not q.read(0x50)
        q.lines(0)
        q.clear_output()
        q.init()
    q.write(CORE + 0x64, DONE)
    q.submit()
    q.clock()
    q.lines(CORE_LINE)
    assert q.output() == pi and q.read(STATUS) == 16
    # Keep DONE asserted across the next fault and observe both live lines.
    q.map(OUT + PAGE, 0, 0)
    q.flush()
    q.write(0x64, PTI)
    q.submit()
    q.clock()
    q.lines(CORE_LINE | HUB_LINE)
    q.write(CORE + 0x58, DONE)
    q.lines(HUB_LINE)
    q.monitor("system_reset", reset=True)
    q.lines(0)
    print("PASS SMS and QMP in-flight reset, stale work cancelled, simultaneous CORE0 and HUB")


def main():
    if not __debug__:
        sys.exit("run without Python -O")
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("binary", type=Path)
    parser.add_argument("--logs", type=Path, default=Path("build-p4-qemu/logs"))
    args = parser.parse_args()
    binary = args.binary.resolve()
    args.logs.mkdir(exist_ok=True, parents=True)
    log = Path(tempfile.mkdtemp(prefix="qtest-", dir=args.logs)).resolve()
    print(f"Logs in {log}", flush=True)
    for mode in ("default", "off", "on"):
        check_dtb(binary, log, mode)
        with machine(binary, log, mode) as q:
            if mode != "on":
                assert q.read(8) == 0 and q.read(CORE) == 0
            else:
                exercise(q)
        if mode != "on":
            trace = (log / f"{mode}.trace").read_text()
            assert "gemu_v3d_" not in trace and trace.count("region '(null)'") == 2
            print(f"PASS {mode}, unmapped window, no DTB node or IDENT")
    trace = (log / "on.trace").read_text()
    assert "gemu_v3d_advance" not in trace and "gemu_v3d_timing" not in trace
    for addr, size in [(0, 1), (0, 2), (0, 8), (1, 4)]:
        assert f"Invalid write at addr {addr:#x}, size {size}, region 'gemu-v3d'" in trace
    for marker in ("unsupported MMIO write +0x8 ", "unsupported MMIO write +0x3fffc ",
                   "CFG0 while busy", "DMA read failed", "DMA write failed",
                   "PA=0xb000fe0", "PA=0xb000800", "PA=0x200000000",
                   "token=1 core=1 level=1 stores=1003",
                   "token=1 status=0 steps=2099 waves=64 stores=1003",
                   "token=2 core=1 level=1 stores=1003",
                   "token=2 status=0 steps=2099 waves=64 stores=1003"):
        assert marker in trace, marker
    print("PASS trace confirms independent submissions and store counts at IRQ assertion")


if __name__ == "__main__":
    main()
