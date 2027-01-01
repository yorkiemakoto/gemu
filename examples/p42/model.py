"""Optional P4.2 predictions for a completed, retained-tag P4 timing row."""
import argparse
import hashlib
import json
import math
from pathlib import Path

HERE = Path(__file__).resolve().parent
OBS = json.loads((HERE / "protocol.json").read_text())
PHASE = json.loads((HERE / "phase-protocol.json").read_text())
P4_CONFIG = "1cce2be0e4927c89bdfddb8533e91977933fadc4fb5ed54b6a10e7e481e8251a"
P41_TRAIN = "482777bb5bcd09d513644f32318954cb09ab5e76a4f0934dcc43a77dec178bfd"


def require(ok, message):
    if not ok:
        raise ValueError(message)


def fingerprint(obj):
    return hashlib.sha256(json.dumps(obj, separators=(",", ":"), sort_keys=True,
                                     allow_nan=False).encode()).hexdigest()


def baseline_ps(stats):
    keys = ("waves", "transactions", "cycles", "issue_cycles", "stall_memory",
            "stall_barrier", "stall_dependency", "stall_pipeline", "stall_drain")
    require(stats["model"] == "gemu-p4-v1" and stats["calibrated"] is False and
            stats["schedule"] == "forward8" and stats["repetition"] == 2 and
            fingerprint(stats["config"]) == P4_CONFIG and
            all(type(stats[k]) is int and 0 <= stats[k] < 2**64 for k in keys) and
            stats["cycles"] == sum(stats[k] for k in keys[3:]) and
            min(stats["waves"], stats["issue_cycles"]) > 0, "incompatible P4 run")
    # Exact integer ps from the frozen pi5.sync. The score path also compares the CLI.
    m = stats["stall_memory"]
    ps = 15807000 + 1770 * (stats["cycles"] - m) + 197 * m
    if "sync" in stats:
        sync = stats["sync"]
        require(sync["model"] == "gemu-p41-sync-v1" and sync["train_sha256"] == P41_TRAIN and
                math.isclose(sync["total_us"], ps / 1e6, abs_tol=1e-6), "changed P4.1 estimate")
    return ps


def baseline(stats):
    return baseline_ps(stats) / 1e6


def paced(s, age, tick, rule, *, exact_ps=None):
    """No post-call information. tick is the previous published interval."""
    require(type(age) in (int, float) and math.isfinite(age) and age >= 0 and
            type(tick) is int and 0 < tick < 1000000, "need measured age and previous tick")
    ticks = round(age*54)
    require(ticks < 2**32 and ticks/54 == age, "age must be a 54 MHz counter delta")
    # The fit grid consists of binary fractions. Use exact integer comparisons
    # at both the threshold and the tick boundary, including the scale-zero case.
    ps = round(s*1e6) if exact_ps is None else exact_ps
    require(ps <= (2**64-1-ticks*1000000)//27, "phase estimate overflow")
    if ps < rule["threshold_us"]*1000000:
        return ps / 1e6
    a, b = rule["scale"].as_integer_ratio()
    numerator = ticks*1000000*b + 54*a*ps
    periods = max(1, -(-numerator // (54000000*tick*b)))
    return max(0, periods * tick - age)


def observed(stats, rule):
    feature = rule["feature"]
    x = stats[feature] / min(stats["waves"], rule["cap"]) if feature else 0
    return (rule["fixed_ns"] * 1000 + rule["slope_ps"] * x) / 1e6


def validate(model):
    require(set(model) == {"variant", "protocol", "train_sha256", "phase", "observation", "flat_us"} and
            model["variant"] in ("strict", "extended") and
            model["protocol"] == fingerprint([OBS, PHASE]) and
            len(model["train_sha256"]) == 64 and
            all(c in "0123456789abcdef" for c in model["train_sha256"]) and
            type(model["flat_us"]) in (int, float) and 0 < model["flat_us"] < 1e9, "invalid model")
    phase, obs = model["phase"], model["observation"]
    if phase is not None:
        require(set(phase) == {"threshold_us", "scale"} and
                type(phase["threshold_us"]) is int and phase["threshold_us"] in PHASE["threshold_us"]
                and type(phase["scale"]) in (int, float) and phase["scale"] in PHASE["scale"],
                "invalid phase rule")
    if obs is not None:
        weights = {"before_ns", "after_ns", "fixed_ns", "slope_ps"}
        require(set(obs) == weights | {"feature", "cap"} and
                all(type(obs[k]) is int and 0 <= obs[k] < 10**15 for k in weights) and
                type(obs["cap"]) is int and obs["cap"] in OBS["wave_caps"] and
                ((obs["feature"] in OBS["features"] and obs["slope_ps"] > 0) or
                 (obs["feature"] is None and obs["slope_ps"] == 0 and obs["cap"] == 1))
                and obs["fixed_ns"] + obs["slope_ps"] > 0, "invalid observation rule")
    return model


def estimate(model, stats, *, age_us=None, tick_us=None):
    """Predict the three sampler intervals, or the separate phase-conditioned call."""
    validate(model)
    s = baseline(stats)
    if age_us is not None or tick_us is not None:
        require(model["phase"] is not None, "no supported phase rule")
        return dict(phase_call_us=paced(s, age_us, tick_us, model["phase"], exact_ps=baseline_ps(stats)))
    rule = model["observation"]
    require(rule is not None, "no supported busy/idle model")
    parts = dict(before_busy_us=rule["before_ns"] / 1000, sampled_busy_us=observed(stats, rule),
                 after_idle_us=rule["after_ns"] / 1000)
    return dict(**parts, call_us=sum(parts.values()))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("model", type=Path)
    parser.add_argument("timing", type=Path, help="single-dispatch --timing-repeat 2 JSONL")
    parser.add_argument("--age-us", type=float)
    parser.add_argument("--tick-us", type=int)
    args = parser.parse_args()
    try:
        cold, warm = map(json.loads, args.timing.read_text().splitlines())
        require(cold["repetition"] == 1 and cold["dispatch"] == warm["dispatch"] == 1 and
                cold["entry"] == warm["entry"] and cold["config"] == warm["config"],
                "need both repetitions of one dispatch")
        print(json.dumps(estimate(json.loads(args.model.read_text()), warm,
                                  age_us=args.age_us, tick_us=args.tick_us), allow_nan=False))
    except (KeyError, TypeError, ValueError, OSError, OverflowError) as error:
        parser.exit(1, f"P4.2: {error}\n")
