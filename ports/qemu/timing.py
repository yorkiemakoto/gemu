"""QEMU device options and independent checks on the virtual clock trace."""
from dataclasses import dataclass
import json
from pathlib import Path
import subprocess
import tempfile

NEVER = (1 << 64) - 1


def compare_fixture(job, gemu, path, run):
    """Compare the standalone BO dispatch with this guest's actual MMIO job."""
    args = [gemu, "diff", path]
    with tempfile.TemporaryDirectory(dir=run) as work:
        report = Path(work) / "cycles.jsonl"
        if job.clock:
            args.extend(["--timing", report, "--timing-set", f"clock_mhz={job.clock.config.mhz}"])
        diff = subprocess.check_output(args, text=True)
        if "PASS diff" not in diff or "bitwise=yes" not in diff:
            raise ValueError(diff)
        if job.clock:
            data = json.loads(report.read_text())
            expected = {"cycles": data["cycles"], "memory": data["stall_memory"],
                        "pipeline": data["stall_pipeline"], "dram_busy": data["dram_busy_cycles"],
                        "l1_misses": data["l1"]["misses"]}
            if any(job.clock.stats[key] != v for key, v in expected.items()):
                raise ValueError(f"token {job.token} MMIO {job.clock.stats} standalone {expected}")
            print(f"PASS token={job.token} MMIO and standalone counters {expected}")
    print("standalone", diff.strip())


def add_options(parser):
    parser.add_argument("--timing", action="store_true", help="enable/require timed V3D submissions")
    parser.add_argument("--clock-mhz", type=int, help="model frequency with --timing (default 1000)")
    parser.add_argument("--budget", type=int, help="instructions per timed slice (default 128)")


def selected(parser, args):
    if not args.timing:
        if args.clock_mhz is not None or args.budget is not None:
            parser.error("--clock-mhz and --budget require --timing")
        return None
    return Timing(1000 if args.clock_mhz is None else args.clock_mhz,
                  128 if args.budget is None else args.budget)


@dataclass(frozen=True)
class Timing:
    mhz: int = 1000
    budget: int = 128

    def options(self, **properties):
        settings = {"timing": "on", "clock-mhz": self.mhz, "budget": self.budget, **properties}
        return [arg for key, val in settings.items()
                for arg in ("-global", f"gemu-v3d.{key.replace('_', '-')}={val}")]

    def deadline(self, cycles):
        return (cycles * 1000 + self.mhz - 1) // self.mhz


class Clock:
    """Check each token in isolation. TCG may dispatch late, QTest must be exact."""
    def __init__(self, config, exact=False):
        self.config = config
        self.exact = exact
        self.ns = None
        self.next = 0
        self.stats = None
        self.slices = self.continuations = 0

    def advance(self, data):
        ns, elapsed = data["ns"], data["elapsed"]
        cfg = self.config
        if (data["mhz"], data["budget"]) != (cfg.mhz, cfg.budget):
            raise ValueError(f"unexpected timing configuration {data}")
        if self.next == NEVER or elapsed != ns * cfg.mhz // 1000:
            raise ValueError(f"unexpected elapsed cycles or stale timer {data}")
        due = cfg.deadline(self.next)
        if self.ns is None:
            valid = ns == 0
        elif due <= self.ns:
            valid = ns == self.ns
            self.continuations += 1
        else:
            valid = ns == due if self.exact else ns >= due
        if not valid:
            raise ValueError(f"incorrect virtual time, previous={self.ns} due={due} {data}")
        self.ns = ns
        self.next = data["next"]
        self.slices += 1

    def complete(self, data):
        if self.stats is not None or self.next != NEVER or data["cycles"] <= 0:
            raise ValueError(f"missing terminal advance or invalid timing statistics {data}")
        due = self.config.deadline(data["cycles"])
        if self.ns < due or self.ns > data["retire_ns"] or (self.exact and data["retire_ns"] != due):
            raise ValueError(f"incorrect completion at {self.ns} ns, due={due} {data}")
        self.stats = data
        print(f"PASS timing token={data['token']} cycles={data['cycles']} "
              f"mhz={self.config.mhz} earliest_ns={due} sample_ns={self.ns} "
              f"retire_ns={data['retire_ns']} "
              f"slices={self.slices} same_ns={self.continuations}")
