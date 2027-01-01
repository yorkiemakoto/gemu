"""Family-blocked selection for P4.2. No archive access or scoring here."""
from math import fsum
from statistics import mean, median

from model import OBS, PHASE, fingerprint, observed, paced, require, validate


def families(cases):
    return sorted({c["family"] for c in cases})


def eligible(c):
    return len(c["pairs"]) >= max(OBS["case_min_samples"], OBS["case_min_fraction"] * len(c["calls"]))


def affine(cases, feature, cap):
    """Nonnegative intercept and slope minimizing sum((a + b*x - y)^2/y^2)."""
    y = [median(d[1] for d in c["pairs"]) for c in cases]
    if not feature:
        return dict(feature=None, cap=1, fixed_ns=round(median(y)*1000), slope_ps=0)
    x = [c["stats"][feature] / min(c["stats"]["waves"], cap) for c in cases]
    if min(x) == max(x):
        return None
    weights = [1 / v**2 for v in y]

    def center(values):
        return fsum(v*w for v, w in zip(values, weights)) / fsum(weights)

    u, v = center(x), center(y)
    b = fsum(w*(i-u)*(j-v) for i, j, w in zip(x, y, weights)) / fsum(
        w*(i-u)**2 for i, w in zip(x, weights))
    if b*u > v:  # Active lower bound on the intercept.
        b = fsum(w*i*j for i, j, w in zip(x, y, weights)) / fsum(
            w*i*i for i, w in zip(x, weights))
        a = 0
    else:
        a = v - b*u
    if round(b*1e6) <= 0:
        return None
    return dict(feature=feature, cap=cap, fixed_ns=round(a*1000), slope_ps=round(b*1e6))


def observation_fit(cases):
    cases = [c for c in cases if eligible(c)]
    groups = families(cases)
    if len(groups) < OBS["min_train_families"]:
        return None, dict(eligible=len(cases), reason="insufficient families with paired reads")
    results = []
    specs = [(None, 1)] + [(k, cap) for cap in OBS["wave_caps"] for k in OBS["features"]]
    for k, cap in specs:
        full = affine(cases, k, cap)
        folds = {g: affine([c for c in cases if c["family"] != g], k, cap) for g in groups}
        if not full or not all(folds.values()):
            continue
        err = [abs(observed(c["stats"], folds[c["family"]]) / median(
            d[1] for d in c["pairs"]) - 1)*100 for c in cases]
        results.append(dict(mape=mean(err), full=full, folds=folds))
    best = min(r["mape"] for r in results)
    cutoff = min(best + OBS["tie_pp"], results[0]["mape"] - OBS["min_gain_over_constant_pp"])
    selected = next((r for r in results[1:] if r["mape"] <= cutoff), results[0])

    def outer(i):
        return round(1000 * median(median(d[i] for d in c["pairs"]) for c in cases))

    rule = dict(**selected["full"], before_ns=outer(0), after_ns=outer(2))
    return rule, dict(eligible=len(cases), mape=selected["mape"], candidates=results)


def phase_fit(cases):
    cases = [c for c in cases if c["phase"]]
    groups = families(cases)
    if len(groups) < PHASE["min_train_families"]:
        return None, dict(eligible=len(cases), reason="insufficient families with entry clock")
    # A rule has no fitted coefficients. Score it once per training case and reuse the
    # loss on folds where that case belongs to the training partition.
    losses = {}
    for scale in PHASE["scale"]:
        for threshold in reversed(PHASE["threshold_us"]):
            rule = dict(threshold_us=threshold, scale=scale)
            losses[threshold, scale] = {c["id"]: mean(abs(paced(c["sync"], a, t, rule) - y)
                                                      for a, t, y in c["phase"]) for c in cases}

    def best(held):
        return min(losses, key=lambda k: mean(losses[k][c["id"]] for c in cases
                                              if c["family"] != held))

    folds = {g: best(g) for g in groups}
    cv = mean(losses[folds[c["family"]]][c["id"]] for c in cases)
    base = mean(mean(abs(c["sync"] - y) for _, _, y in c["phase"]) for c in cases)
    chosen = best(None)
    rule = dict(threshold_us=chosen[0], scale=chosen[1])
    supported = base > 0 and cv <= base * (1 - PHASE["min_gain_percent"]/100)
    return (rule if supported else None), dict(eligible=len(cases), cv_mae_us=cv,
                                              p41_mae_us=base, folds=folds, candidate=rule)


def train(cases, variant):
    require(cases and all(c["split"] == "train" for c in cases), "training IDs only")
    observation, obs = observation_fit(cases)
    phase, clock = phase_fit(cases)
    model = dict(variant=variant, protocol=fingerprint([OBS, PHASE]), train_sha256=fingerprint(cases),
                 flat_us=median(median(c["calls"]) for c in cases),
                 phase=phase, observation=observation)
    return validate(model), dict(observation=obs, phase=clock)
