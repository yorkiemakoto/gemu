#!/usr/bin/env python3
"""Diagnose native-v5 pair/all logs independently of strict boot acceptance."""
import argparse
from collections import Counter, defaultdict
from contextlib import redirect_stdout
import hashlib
import io
import json
from pathlib import Path
import re
import shutil
import struct
import sys
import tempfile

from kuda import verify_kuda
from qtest import CORE, CORE_LINE, DONE, STATUS, machine
from qtest_timing import check_trace, delivered, step
from timing import Timing
from verify import (check, check_pair, check_pair_dma, damaged_rows, driver_records, pair_readback,
                    parse_trace, standalone)


def replay(job, build, work):
    """Drive one cold job at 1 cycle/ns to locate every store's model cycle."""
    cfg = Timing(1000, 1)
    cycles = job.clock.stats["cycles"]
    with machine(build / "obj/qemu-system-aarch64", work, "on", cfg.options()) as q:
        # Populate only RAM words actually fetched by this job, including
        # its PTEs and any in-place input. Never inject the recorded stores.
        pages = {}
        for pa in job.reads:
            check(0x40000000 <= pa < 0x50000000 and pa % 4 == 0, f"outside QTest RAM {pa:#x}")
            page = pages.setdefault(pa & ~4095, bytearray(4096))
            struct.pack_into("<I", page, pa % 4096, job.word(pa))
        for pa, data in pages.items():
            q.put(pa, data)
        q.init()
        q.write(0x1204, job.table >> 12)
        q.flush()
        q.write(CORE + 0x64, DONE)
        q.submit(6, job.cfg)
        step(q, cycles - 1)
        q.lines(0)
        check(q.read(STATUS) == 6 and not q.read(CORE + 0x50), "early replay DONE")
        step(q, 1)
        q.lines(CORE_LINE)
        check(q.read(STATUS) == 16 and q.read(CORE + 0x50) == DONE, "late replay DONE")
        q.ack()
    trace = work / "on.trace"
    clock, = check_trace(trace, cfg, [delivered(len(job.writes))])
    check(clock.stats["cycles"] == cycles, "replayed cycles")
    writes, due = [], []
    for line in trace.read_text().splitlines():
        if line.startswith("gemu_v3d_dma token=1 write=1 "):
            writes.append(tuple(int(item.split("=")[1], 0) for item in line.split()[3:]))
        elif line.startswith("gemu_v3d_advance "):
            cycle = int(line.split()[2].split("=")[1])
            due.extend([cycle] * (len(writes) - len(due)))
    check(writes == job.writes and len(due) == len(job.write_samples), "replayed DMA stream")
    for i, (cycle, sample) in enumerate(zip(due, job.write_samples)):
        check(job.clock.config.deadline(cycle) <= sample, f"early store {i} at sample {sample} ns")
    return dict(cycles=cycles, mhz=job.clock.config.mhz, budget=job.clock.config.budget,
                earliest_ns=job.clock.config.deadline(cycles),
                first_write_cycle=due[0], last_write_cycle=due[-1],
                first_write_sample_ns=job.write_samples[0], last_write_sample_ns=job.write_samples[-1],
                irq_sample_ns=job.clock.ns, retire_ns=job.clock.stats["retire_ns"])


def outputs(text, jobs, run, build, work):
    """Only complete rows count. Do not splice a damaged serial record."""
    gemu = build / "gemu/gemu"
    check(len(jobs) in (2, 5) and jobs[0].cfg == jobs[1].cfg, "expected pair or combined boot")
    pair = text.partition("P35 kuda probe=")[0]
    if damaged_rows(pair):
        # A torn dispatch or SSBO report leaves only independent evidence
        # from DMA and intact application data rows. Never infer its contents.
        results = []
        for i, job in enumerate(jobs[:2]):
            a, b, expected = check_pair_dma(job, i)[3:]
            results.append(pair_readback(pair, i, expected))
            standalone(job, gemu, work, i, a, b, expected)
    else:
        check_pair(pair, jobs[:2], work, gemu)
        results = [(work / f"output-{i}.bin").read_bytes() for i in range(2)]
    if len(jobs) == 5:
        shutil.copyfile(run / "ops.v3d", work / "ops.v3d")
        verify_kuda(text[text.index("P35 kuda probe="):], jobs[2:], work, gemu, 0)
        results.extend((work / f"{name}.bin").read_bytes()
                       for name in ("vec_add-0", "vec_add-4", "scale_f32-0"))
    return results


def diagnose(run, build, work):
    command = (run / "command.txt").read_text()
    timing = None
    if "gemu-v3d.timing=on" in command:
        def value(key):
            return int(re.search(rf"gemu-v3d\.{key}=(\d+)", command)[1])
        timing = Timing(value("clock-mhz"), value("budget"))
    jobs = parse_trace(run / "trace.log", timing=timing)
    text = (run / "serial.log").read_text(errors="replace").replace("\r", "")
    check("\nGEMU_END" in text and "P35 FAIL" not in text and "EwokOS KUDA sim (CPU)" not in text,
          "incomplete boot, IRQ failure or CPU fallback")
    check(re.findall(r"cl_dispatch (\d+) avg", text) == [str(len(jobs))] and
          re.findall(r"cl_finish (\d+) avg", text) == ["2" if len(jobs) == 2 else "8"],
          "dispatch or finish count")
    handlers = driver_records(text, jobs)
    wakes = re.findall(r"^P35 kernel wake=(\d+) blocked=([01]) released=([01])$", text, re.M)
    check(len(wakes) == text.count("P35 kernel wake=") == len(jobs), "missing kernel record")
    # These two worker reports are printed after the wait returns. This
    # associates a wake record with its ticket, not the instant of CFG0.
    reports = re.findall(r"^P35 (kernel wake|submit|isr)=", text, re.M)
    check(reports == ["kernel wake", "submit", "isr"] * len(jobs), "ambiguous wake order")
    values = outputs(text, jobs, run, build, work)
    records = []
    for job, handler, wake, data in zip(jobs, handlers, wakes, values):
        pid, blocked, released = wake
        check(pid == handler[6] and blocked == released, f"unexpected waiter state {wake}")
        rec = dict(token=job.token, waiter=int(pid), parks=int(handler[8]),
                   blocked=int(blocked), released=int(released),
                   steps=job.retired[0], stores=len(job.writes), words=len(data) // 4,
                   output_sha256=hashlib.sha256(data).hexdigest())
        if timing:
            rec.update(replay(job, build, work))
        records.append(rec)
    return dict(damaged_lines=damaged_rows(text), jobs=records)


def main():
    if not __debug__:
        sys.exit("run without Python -O")
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("runs", type=Path, nargs="*", help="pair/all boot directories")
    parser.add_argument("--series", type=Path, help="audit a complete stability.py plan")
    parser.add_argument("--build", type=Path, default=Path("build-p4-qemu"))
    args = parser.parse_args()
    build = args.build.resolve()
    if bool(args.runs) == bool(args.series):
        parser.error("provide boot directories or one --series")
    if args.series:
        plan = json.loads((args.series / "plan.json").read_text())
        results = [json.loads(line) for line in (args.series / "results.jsonl").read_text().splitlines()]
        check([[r["group"], r["run"]] for r in results] == plan["order"], "incomplete series")
        groups = list(dict.fromkeys(r["group"] for r in results))
        check({"functional", "timed"} <= set(groups) and
              set(groups) <= {"p3", "functional", "timed", "functional-file", "timed-file"} and
              plan["order"] == [[g, f"{g}-{i}"] for i in range(1, 6) for g in groups], "invalid plan")
        for name in ("obj/qemu-system-aarch64", "gemu/gemu"):
            binary = build / name
            check(plan["binaries"].get(str(binary)) == hashlib.sha256(binary.read_bytes()).hexdigest(),
                  f"{binary} differs from series build")
        args.runs = [args.series / name for _, name in plan["order"]]
    probe = bool(args.series and plan.get("wake_probe"))
    classifications = defaultdict(Counter)
    reference = {}
    failed = False
    for index, run in enumerate(args.runs):
        result = dict(run=str(run), diagnostic_only=True)
        if probe:
            verdict = results[index]
            group = classifications[verdict["group"]]
            group["planned_boots"] += 1
            result["v5"] = verdict["verdict"]
        try:
            with tempfile.TemporaryDirectory(dir=build / "logs") as work, redirect_stdout(io.StringIO()):
                result.update(diagnose(run, build, Path(work)))
            if args.series:
                jobs = result["jobs"]
                check(len(jobs) == 5, "incomplete combined run")
                keys = ["steps", "stores", "words", "output_sha256"]
                if run.name.startswith("timed-"):
                    keys.extend(["cycles", "first_write_cycle", "last_write_cycle"])
                for key in keys:
                    values = [j[key] for j in jobs]
                    check(reference.setdefault(key, values) == values, f"series differs in {key}")
                if probe:
                    from wake import correlate
                    table = str(Path(plan["image"]) / "symbols")
                    check(hashlib.sha256((run / "symbols").read_bytes()).hexdigest() ==
                          plan["binaries"][table], "wake symbols changed")
                    correlate(run, jobs)
                    outcomes = [j["probe"]["outcome"] for j in jobs]
                    group.update(outcomes)
                    if result["v5"] == "strict-pass":
                        check(not result["damaged_lines"] and outcomes == ["blocked-release"] * 5,
                              "strict serial verdict lacks locked release evidence")
                        group["strict_boots"] += 1
        except Exception as error:
            failed = True
            result["error"] = repr(error)
            if probe:
                group["incomplete_boots"] += 1
        print(json.dumps(result), flush=True)
    if probe:
        print(json.dumps(classifications), file=sys.stderr)
    if args.series:
        print("Diagnostic comparison only. Strict verdicts remain in results.jsonl.", file=sys.stderr)
        print(json.dumps(reference), file=sys.stderr)
    if failed:
        sys.exit("One or more diagnostics were incomplete. See error fields.")


if __name__ == "__main__":
    main()
