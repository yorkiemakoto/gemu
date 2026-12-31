"""Collect and compare fresh Pi, native KUDA, v1 replay and CPU results."""
import argparse
import csv
import json
import os
from pathlib import Path
import re
import shutil
import struct
import subprocess
import sys

from cases import FRAME, P24, PLAN, digest, generate, load, require, trace
from compare import Evidence, mismatch, tolerances


class Difference(Exception):
    pass


class BatchParser(argparse.ArgumentParser):
    def error(self, message):
        # Exit 2 is reserved for a completed comparison with a difference.
        raise ValueError(message)


def launch(cmd, **kwargs):
    result = subprocess.run(cmd, **kwargs)
    require(result.returncode == 0, f"{cmd[0]} exited {result.returncode}, see run logs")


def collect(path, args):
    generate(path, args.ops39, args.ops55, args.waves)
    with (path / "transfer.log").open("xb") as log:
        launch(["bash", P24 / "board.sh", path, args.board, "--batch"],
               stdout=log, stderr=subprocess.STDOUT)


def native(path, out, build, sample):
    for name in ["ops.v3d", "probes.v3d", "input.bin"]:
        shutil.copyfile(path / name, out / name)
    env = dict(os.environ, KUDA_DEVICE="gemu", KUDA_V3D_POOL="0", V3D_ENABLE="1",
               GEMU_KUDA_TRACE="1", GEMU_KUDA_REQUESTS="1", GEMU_KUDA_PROFILE="live.jsonl")
    with (out / "check.log").open("xb") as log:
        launch([build / "ports/kuda/kuda_batch"], cwd=out, env=env,
               stdout=log, stderr=subprocess.STDOUT)
    return Evidence(out, sample, "GEMU")


def writer(cli, capture, bad):
    # Resolve BO addresses from replay itself. Stream the diagnostic trace
    # only on a mismatch and keep just the last write to this word.
    events = capture.with_suffix(".csv")
    hit = None
    try:
        bases = []
        with subprocess.Popen([cli, "replay", capture, "--trace", "--events", events],
                              stdout=subprocess.DEVNULL, stderr=subprocess.PIPE) as proc:
            for line in proc.stderr:
                if line.startswith(b"BO logical="):
                    match = re.search(rb" replay=(0x[0-9a-f]+) ", line)
                    if match:
                        bases.append(int(match[1], 16))
            if proc.wait() or len(bases) <= bad["bo"]:
                return "unknown"
        address = bases[bad["bo"]] + bad["index"]*4
        with events.open() as stream:
            for row in csv.DictReader(stream):
                if int(row["address"]) == address and row["op"] in ("store", "atomic"):
                    hit = {k: int(row[k]) for k in ("pc", "group", "wave", "lane", "address", "value")}
    except (OSError, KeyError, ValueError):
        return "unknown"
    return hit or "unknown"


def compare(path, out, args, report, seen):
    sample, inputs, cases, images = load(path)
    require(sample not in seen, "repeated sample")
    seen.add(sample)
    report.update(sample=sample.hex(), input_sha256=digest(inputs), dispatches=[])
    pi = None
    runs = list(path.glob("pi-*"))
    if args.host_only:
        require(not runs, "host-only mode refuses Pi data")
    else:
        require(len(runs) == 1, "expected one Pi record per sample")
        pi = Evidence(runs[0], sample, "PI")
        report["pi_sha256"] = digest(pi.data)
    build = args.build.resolve()
    host = native(path, out, build, sample)
    report["native_sha256"] = digest(host.data)
    profiles = [json.loads(line) for line in (out / "live.jsonl").read_text().splitlines()]
    require(len(profiles) == len(cases), "missing native profiles")
    cursor = 0
    for n, (case, plan, profile) in enumerate(zip(cases, PLAN, profiles), 1):
        name, groups, local, ref = case
        report["current"] = dict(dispatch=n, entry=name)
        image, blob = images[name]
        if plan[0]:
            before = inputs[cursor:cursor+FRAME]
            cursor += FRAME
        actual = {}
        if pi:
            actual["PI"] = pi.dispatch(n, case, blob, before)
        actual["GEMU"] = host.dispatch(n, case, blob, before)
        capture = out / f"{n:02}-{name}.gemutrace"
        capture.write_bytes(trace(case, plan, image, before, actual.get("PI", actual["GEMU"])))
        result = capture.with_suffix(".bin")
        stats = capture.with_suffix(".json")
        with capture.with_suffix(".log").open("xb") as log:
            launch([build / "gemu", "replay", capture, "--dump", result, "--profile", stats],
                   stdout=log, stderr=subprocess.STDOUT)
        actual["replay"] = result.read_bytes()
        for source, data in actual.items():
            bad = mismatch(ref, data, name, plan, args.limits)
            if bad:
                bad.update(report["current"], source=source, sample=sample.hex(),
                           gemu_replay_writer=writer(build / "gemu", capture, bad),
                           pi_writer="unknown")
                report["first_difference"] = bad
                raise Difference(json.dumps(bad, ensure_ascii=False))
        replay = json.loads(stats.read_text())
        require(profile["dispatch"] == n and profile["entry"] == "handle="+host.handles[name] and
                replay["entry"] == name and replay["dispatch"] == 1 and
                profile["instructions"] == host.steps and
                dict(profile, dispatch=1, entry=name) == replay, "native/replay profile mismatch")
        size, = struct.unpack_from("<I", blob, 608)
        policy = ("counter+permutations" if name == "tickets" else
                  args.limits.get(name, "bitwise"))
        report["dispatches"].append(dict(dispatch=n, entry=name, groups=groups, local=local,
            uniforms=plan[2], bindings=plan[1], qpu_sha256=digest(blob[684:684+4*size]),
            input_sha256=digest(before), trace_sha256=digest(capture.read_bytes()), policy=policy,
            compared_words=FRAME//4, steps=host.steps))
        # Dependent dispatches follow only bit-exact predecessors.
        before = actual.get("PI", actual["GEMU"])
        del report["current"]
    host.finish()
    require(cursor == len(inputs), "extra inputs")
    if pi:
        pi.finish()
        report["pi_q6k"] = pi.timing
    report["words_per_layer"] = len(cases)*FRAME//4
    report["gemu_totals"] = {key: sum(p[key] for p in profiles) for key in
        ("instructions", "branches", "alu_slots", "arithmetic_slots", "active_lanes",
         "lane_capacity", "loads", "stores", "atomics", "load_bytes", "store_bytes", "atomic_bytes")}
    report["status"] = "pass"


def main():
    parser = BatchParser(description=__doc__)
    parser.add_argument("samples", type=Path, nargs="+")
    parser.add_argument("--build", type=Path, required=True)
    parser.add_argument("--out", type=Path, required=True, help="new results directory")
    parser.add_argument("--tolerance", action="append", default=[], metavar="ENTRY:ATOL:RTOL")
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--host-only", action="store_true", help="explicitly omit Pi on uncollected fixtures")
    mode.add_argument("--board", type=Path, help="collect new samples with this board client directory")
    for source in ("ops39", "ops55", "waves"):
        parser.add_argument("--"+source, type=Path)
    args = parser.parse_args()
    sources = (args.ops39, args.ops55, args.waves)
    if (args.board and not all(sources)) or (not args.board and any(sources)):
        parser.error("--board requires --ops39, --ops55 and --waves together")
    args.limits = tolerances(args.tolerance)
    args.out.mkdir()
    reports, seen = [], set()
    status = 0
    for number, path in enumerate(args.samples, 1):
        report = dict(path=path.name)
        reports.append(report)
        try:
            if args.board:
                collect(path, args)
            out = args.out / str(number)
            out.mkdir()
            compare(path, out, args, report, seen)
            timing = "" if args.host_only else f" PI_q6k_median_us={report['pi_q6k']['median_us']:.3f}"
            print(f"PASS {path.name} {'PI ' if not args.host_only else ''}GEMU replay CPU "
                  f"dispatches={len(PLAN)} words/layer={report['words_per_layer']} "
                  f"GEMU_instructions={report['gemu_totals']['instructions']}{timing}")
        except Difference as error:
            report["status"] = "difference"
            print(f"DIFF {path.name} {error}")
            if not status:
                status = 2
        except (OSError, ValueError, KeyError, struct.error) as error:
            report.update(status="error", error=str(error))
            print(f"ERROR {path.name} {report.get('current', '')} {error}", file=sys.stderr)
            status = 1
    mode = "host-only" if args.host_only else "collect" if args.board else "saved"
    result = dict(status={0: "pass", 1: "error", 2: "difference"}[status],
                  mode=mode, samples=reports)
    (args.out / "summary.json").write_text(json.dumps(result, indent=2) + "\n")
    return status


if __name__ == "__main__":
    try:
        sys.exit(main())
    except (OSError, ValueError) as exc:
        sys.exit(f"ERROR {exc}")
