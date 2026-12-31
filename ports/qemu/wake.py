"""Post-boot capture and validation for the optional wake-v5 image."""
from collections import namedtuple
import json
import os
import socket
import struct

from verify import check

HEADER = struct.Struct("<5I")
EVENT = struct.Struct("<10I")
CAPACITY = 96
SIZE = HEADER.size + CAPACITY * EVENT.size
Event = namedtuple("Event", "index kind ticket pid token state block_by pending wake_by detail")
BLOCK, READY, RUNNING = 4, 5, 6


def symbols(path):
    data = {name: (int(addr, 16), int(size, 16))
            for addr, size, _, name in (line.split() for line in path.read_text().splitlines())}
    addr, size = data["p4_log"]
    token, width = data["_csd_irq_seq"]
    check(0x4000000000 <= addr < 0x4001000000 and size == SIZE, "wrong kernel log layout")
    check(0 < token < 2**32 and width == 4, "wrong IRQ token layout")
    return addr - 0x4000000000 + 0x40000000, token


def capture(image, run):
    """Read just the fixed log, after GEMU_END and the final shell prompt."""
    table = run / "symbols"
    table.write_bytes((image / "symbols").read_bytes())
    pa, _ = symbols(table)
    with socket.socket(socket.AF_UNIX, socket.SOCK_STREAM) as sock:
        sock.settimeout(10)
        sock.connect(os.path.relpath(run / "wm"))
        with sock.makefile("rb") as stream:
            check("QMP" in json.loads(stream.readline()), "QMP greeting")
            for command, args in (("qmp_capabilities", {}),
                                  ("pmemsave", {"val": pa, "size": SIZE, "filename": "wake.bin"})):
                sock.sendall((json.dumps({"execute": command, "arguments": args}) + "\n").encode())
                reply = json.loads(stream.readline())
                while "event" in reply:
                    reply = json.loads(stream.readline())
                check("return" in reply, f"QMP error {reply}")
    check((run / "wake.bin").stat().st_size == SIZE, "truncated wake buffer")


def events(raw):
    check(len(raw) == SIZE, "truncated wake buffer")
    magic, count, dropped, active, _ = HEADER.unpack_from(raw)
    check(magic == 0x50345731 and count <= CAPACITY, "wrong wake format")
    check(not dropped and not active, "overflow or unfinished submission")
    end = HEADER.size + count * EVENT.size
    check(not any(raw[end:]), "truncated event count")
    records = [Event(*r) for r in EVENT.iter_unpack(raw[HEADER.size:end])]
    check([r.index for r in records] == list(range(count)), "missing or reordered event")
    return records


def classify(rows, job, token):
    """Use only complete, single-attempt paths. The v5 gate is independent."""
    ticket, pid = job["token"], job["waiter"]
    check(all(r.ticket == ticket and r.pid == pid for r in rows), "wrong ticket or waiter")
    check(all(r.token == token for r in rows), "wrong wake or block token")
    check(all(r.pending in (0, 1) for r in rows), "invalid pending flag")
    path = "".join(chr(r.kind) for r in rows)
    check("X" not in path, "block expired")
    check("O" not in path, "intervening non-ISR wake")
    check(path.count("C") <= 1, "duplicate consumption")
    check("L" not in path or "C" in path, "pending wake not consumed")
    check(path in ("AEBWRT", "AWLECT"), f"missing or unexpected event in {path}")
    start, end = rows[0], rows[-1]
    check(end.detail == job["parks"] == 1, "missing return or multiple attempts")
    check(start.state == end.state == RUNNING and not start.block_by and not end.block_by,
          "worker not running at submission or return")
    # Generic token-zero IPC latches can predate this submission. The timed
    # wait drops them. A pre-existing specific wake prevents attribution.
    check(not start.wake_by and not end.pending and not end.wake_by, "stale or pending wake")
    if path == "AEBWRT":
        _, enter, block, wake, release, _ = rows
        check(enter.state == RUNNING and not enter.wake_by and not enter.block_by,
              "unexpected pending edge at block")
        check(all(r.state == BLOCK and r.block_by == token and not r.pending and not r.wake_by
                  for r in (block, wake)), "wrong blocked state at wake")
        check(release.state == READY and not release.block_by and not release.pending and
              not release.wake_by, "missing release")
        result = "blocked-release" if wake.detail else "blocked-lock-sample-miss"
    else:
        _, wake, latch, enter, consume, _ = rows
        check(wake.state in (RUNNING, READY) and not wake.block_by and not wake.wake_by and
              wake.detail == 0, "pre-existing or blocked wake")
        check(all(r.state in (RUNNING, READY) and r.pending == 1 and r.wake_by == token and
                  not r.block_by for r in (latch, enter)), "missing matching pending edge")
        check(consume.state in (RUNNING, READY) and not consume.pending and not consume.wake_by
              and not consume.block_by, "pending wake not cleared")
        result = "preblock-consumed"
    check(wake.detail == job["blocked"] == job["released"], "v5 sample mismatch")
    return dict(path=path, outcome=result, irq_token=token, wake_state=wake.state,
                events=[dict(r._asdict(), kind=chr(r.kind)) for r in rows])


def correlate(run, jobs):
    _, token = symbols(run / "symbols")
    rows = events((run / "wake.bin").read_bytes())
    check([r.ticket for r in rows] == sorted(r.ticket for r in rows) and
          {r.ticket for r in rows} == {j["token"] for j in jobs}, "wrong submission sequence")
    for job in jobs:
        job["probe"] = classify([r for r in rows if r.ticket == job["token"]], job, token)
