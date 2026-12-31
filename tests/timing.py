"""Independent cache reference and CLI invariants for the opt-in V3D model."""
import json
from pathlib import Path
import struct
import subprocess
import sys
import tempfile

cli = Path(sys.argv[1]).resolve()
examples = Path(__file__).resolve().parents[1] / "examples"


def check(ok, why):
    if not ok:
        raise ValueError(why)


def invoke(*args, code=0):
    result = subprocess.run([cli, *args], capture_output=True)
    check(result.returncode == code, (args, result.returncode, result.stderr[-300:]))
    return result.stdout, result.stderr


def compare(args, keep=0):
    with tempfile.TemporaryDirectory() as root:
        root = Path(root)
        def execute(path, *extra):
            path.mkdir()
            opts = ["--profile", path / "profile", "--events", path / "events"]
            if args[0] != "v3d":
                opts.extend(["--dump", path / "dump"])
            return invoke(*args, *opts, *extra)

        plain = root / "plain"
        timed = root / "timed"
        options = ["--timing", root / "cycles", "--timing-repeat", "2",
                   "--timing-set", f"keep_cache={keep}"]
        check(execute(plain) == execute(timed, *options), "changed stdout/trace")
        for f in plain.iterdir():
            check(f.read_bytes() == (timed / f.name).read_bytes(), f.name)
        samples = list(map(json.loads, (root / "cycles").read_text().splitlines()))
        profiles = list(map(json.loads, (plain / "profile").read_text().splitlines()))
        check(len(samples) == 2 * len(profiles), "dispatch count")
        for n, s in enumerate(samples):
            p = profiles[n // 2]
            check(s["dispatch"] == p["dispatch"] and s["repetition"] == 1 + n % 2, "repeat")
            if not keep and n % 2:
                check(s == dict(samples[n-1], repetition=2), "cold repeat")
            check(s["calibrated"] is False and s["schedule"] == p["schedule"], "model")
            check(s["issue_cycles"] == p["instructions"] and
                  all(s[k] == p[k] for k in ["entry", "loads", "stores", "atomics"]), "profile")
            check(s["logical_bytes"] == p["load_bytes"] + p["store_bytes"] + p["atomic_bytes"],
                  "logical traffic")
            costs = {k[6:]: v for k, v in s.items() if k.startswith("stall_")}
            costs["issue"] = s["issue_cycles"]
            check(sum(costs.values()) == s["cycles"] and
                  costs[s["bottleneck"]] == max(costs.values()), "cycle attribution")
            for level, total in [("l1", s["transactions"]),
                                 ("l2", (s["l2_read_bytes"]+s["l2_write_bytes"])//64)]:
                c = s[level]
                check(total == c["hits"] + c["misses"] + c["merged"] and
                      abs(c["hit_rate"] - c["hits"]/(total or 1)) < 1e-10, level)
        return samples


def sequential(path):
    # No reuse while a fill is pending: each instruction triplet waits for
    # the response. Independent per-set move-to-front stacks, no timestamps.
    stack = [[[] for _ in range(sets)] for sets in (4, 8)]
    misses = [0, 0]
    uniforms = []
    words = []
    for i in range(300):
        line = (i*i + 7*i + i//11) % 23
        for level, cache in enumerate(stack):
            ways = [2, 3][level]
            row = cache[line % len(cache)]
            hit = line in row
            if hit:
                row.remove(line)
            else:
                misses[level] += 1
            row.insert(0, line)
            del row[ways:]
            if hit:
                break
        uniforms.extend(["--uniform", str(4096 + 16 * line)])
        words.extend([0x39816184bb03f002, 0x3800318cf903f143, 0x38833186bb03f000])
    sw, nop = 0x38203186bb03f000, 0x38003186bb03f000
    words += [sw, sw, nop, sw, nop, nop]
    raw, output = path / "kernel", path / "output"
    raw.write_bytes(struct.pack(f"<{len(words)}Q", *words))
    settings = ["line_bytes=16", "l1_sets=4", "l1_ways=2", "l2_sets=8", "l2_ways=3",
                "clock_mhz=500"]
    opts = [v for x in settings for v in ("--timing-set", x)]
    invoke("v3d", "run", raw, "--buffer", "4096:128", *uniforms, "--timing", output, *opts)
    s = json.loads(output.read_text())
    check(s["transactions"] == 300 and s["loads"] == 4800 and
          misses == [s["l1"]["misses"], s["l2"]["misses"]], "LRU reference")
    check(s["dram_read_bytes"] == 16 * misses[1] and s["modeled_us"] == s["cycles"]/500, "DRAM")


def test():
    pi = ["diff", examples / "p2/pi.gemutrace"]
    cold, warm = compare([*pi, "--trace"], 1)
    check(cold["transactions"] == 251 and cold["dram_read_bytes"] == 12096 and
          warm["cycles"] < cold["cycles"] and warm["dram_read_bytes"] == 0, "pair_add")
    compare(pi)
    for opts in ([], ["--reverse"]):
        cold, _ = compare(["replay", examples / "p23/tickets.gemutrace", *opts])
        check(cold["atomics"] == 518 and cold["stores"] == 518, "atomics")
        cold, _ = compare(["diff", examples / "p23/exchange.gemutrace", *opts])
        check(cold["barriers"] and cold["stall_barrier"] == 6*cold["barriers"], "barriers")
    for kernel, mode in [("pair_add", "add"), ("matrix_bias", "gemm"), ("chunk_sum", "sum")]:
        compare(["v3d", "run", examples / "v3d/kernels.v3d", "--entry", kernel, "--check", mode])
    with tempfile.TemporaryDirectory() as root:
        path = Path(root)
        sequential(path)
        out = path / "timing"
        for bad in ["line_bytes=12", "keep_cache=2", "l2_sets=0", "l1_ways=33", "clock_mhz=0",
                    "dram_outstanding=257", "dram_bytes_per_cycle=0", "add_latency=1000001",
                    "sfu_interval=-1", "unknown=0", "mul_interval=1x", "line_bytes=4294967296"]:
            invoke(*pi, "--timing", out, "--timing-set", bad, code=1)
            check(not out.exists(), bad)
        invoke(*pi, "--timing-repeat", "2", code=1)
        invoke(*pi, "--timing", out, "--timing-repeat", "0", code=1)
        invoke(*pi, "--timing", out, "--timing-set", "l1_ways=2", "--timing-set", "l1_ways=3", code=1)
        invoke("v3d", "disasm", examples / "v3d/lanes.bin", "--timing", out, code=1)
        invoke("v3d", "run", examples / "v3d/lanes.bin", "--uniform", "4096",
               "--buffer", "4096:15", "--timing", out, code=1)
        check(out.read_bytes() == b"", "failed job exported")
        out.write_text("keep")
        invoke(*pi, "--timing", out, code=1)
        check(out.read_text() == "keep", "clobbered timing file")


if __name__ == "__main__":
    test()
