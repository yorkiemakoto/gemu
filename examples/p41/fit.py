"""Constrained fits of warm synchronous call medians. Standard library only."""
from itertools import combinations, product
from math import sqrt
from statistics import mean

# (basis, dependency switch, wave cap). The reference uses raw P4 cycles.
REFERENCE = ("cycles", 1, 1)


def features(row, spec):
    kind, dependency, cap = spec
    s = row["warm"]
    width = min(s["waves"], cap)
    work = (s["issue_cycles"] + s["stall_pipeline"] + s["stall_barrier"]
            + s["stall_drain"] + dependency * s["stall_dependency"])
    x = [1.0, work / width]
    if kind == "cycles":
        x[1] = s["cycles"] / width
    elif kind == "stalls":
        x.append(s["stall_memory"] / width)
    elif kind in ("transactions", "traffic"):
        x.append(s["transactions"] / width)
        if kind == "traffic":
            x.append(s["dram_read_bytes"] + s["dram_write_bytes"])
    return x


def equations(rows, spec):
    """Level residuals and matched differences. All times in microseconds."""
    groups = {}
    for row in rows:
        x, y = features(row, spec), row["us"]
        groups.setdefault(row["family"], []).append((x, y))
        yield [v / y for v in x] + [1.0]
    for group in groups.values():
        for (x, y), (u, v) in combinations(group, 2):
            scale = max(y, v) * sqrt(len(group) - 1)
            yield [(i - j) / scale for i, j in zip(x + [y], u + [v])]


def solve(matrix):
    """Pivoted elimination on a tiny, column-normalized normal system."""
    for i in range(len(matrix)):
        pivot = max(range(i, len(matrix)), key=lambda j: abs(matrix[j][i]))
        matrix[i], matrix[pivot] = matrix[pivot], matrix[i]
        if abs(matrix[i][i]) < 1e-10:
            return None
        matrix[i] = [v / matrix[i][i] for v in matrix[i]]
        for j in range(len(matrix)):
            if j != i:
                matrix[j] = [a - matrix[j][i] * b for a, b in zip(matrix[j], matrix[i])]
    return [r[-1] for r in matrix]


def bounded(system):
    """Try all free/lower/upper faces of a box with at most four variables."""
    columns = list(zip(*system))
    n = len(columns) - 1
    upper = [1000.0] + [0.1] * (n - 1)
    scales = [sqrt(sum(v*v for v in col)) or 1 for col in columns[:-1]] + [1.0]
    norm = [[v / scale for v in col] for col, scale in zip(columns, scales)]
    gram = [[sum(a*b for a, b in zip(x, y)) for y in norm] for x in norm]
    best = None
    for state in product((0, 1, None), repeat=n):
        free = [i for i, v in enumerate(state) if v is None]
        x = [(v or 0) * upper[i] for i, v in enumerate(state)]
        rhs = [gram[i][-1] - sum(gram[i][j] * scales[j] * x[j] for j in range(n))
               for i in free]
        solution = solve([[gram[i][j] for j in free] + [b] for i, b in zip(free, rhs)])
        if solution is None:
            continue
        for i, z in zip(free, solution):
            x[i] = z / scales[i]
        if all(0 <= a <= b for a, b in zip(x, upper)):
            loss = sum((sum(a*b for a, b in zip(eq, x)) - eq[-1])**2 for eq in system)
            if best is None or loss < best[0]:
                best = loss, x
    return best[1]


def fit(rows, spec):
    weights = bounded(list(equations(rows, spec)))
    return [round(w, 6 if i else 3) for i, w in enumerate(weights)]


def predict(row, spec, weights):
    return sum(x*w for x, w in zip(features(row, spec), weights))


def cross_validate(rows, families, spec):
    errors = {}
    folds = {}
    for family in families:
        coeff = fit([r for r in rows if r["family"] != family], spec)
        folds[family] = coeff
        for row in rows:
            if row["family"] == family:
                errors[row["id"]] = 100 * (predict(row, spec, coeff) / row["us"] - 1)
    return dict(spec=spec, mape=mean(map(abs, errors.values())), coefficients=folds,
                signed_percent=errors)


def train(rows):
    families = sorted({r["family"] for r in rows})
    if len(families) < 3:
        raise ValueError("need at least three training families")
    traffic = {r["family"] for r in rows if r["warm"]["dram_read_bytes"]
               or r["warm"]["dram_write_bytes"]}
    kinds = ["cycles", "compute", "stalls", "transactions"]
    if len(traffic) >= 3:
        kinds.append("traffic")
    candidates = [cross_validate(rows, families, (kind, dep, cap))
                  for cap in (1, 2, 4, 8, 16, 32) for kind in kinds
                  for dep in ([1] if kind == "cycles" else [1, 0])]
    cutoff = min(c["mape"] for c in candidates) + 0.5

    def preference(c):
        kind, dep, cap = c["spec"]
        return len(features(rows[0], c["spec"])), cap, kind != "cycles", c["mape"]

    chosen = min((c for c in candidates if c["mape"] <= cutoff), key=preference)
    spec = chosen["spec"]
    weights = fit(rows, spec)
    ref = fit(rows, REFERENCE)
    kind, dep, cap = spec
    ps = [round(1e6*w) for w in weights[1:]] + [0, 0]
    params = dict(reference_ns=round(1000*ref[0]), reference_ps=round(1e6*ref[1]),
                  fixed_ns=round(1000*weights[0]), cap=cap, dependency=dep, compute_ps=ps[0],
                  memory_ps=ps[0] if kind == "cycles" else ps[1] if kind == "stalls" else 0,
                  transaction_ps=ps[1] if kind in ("transactions", "traffic") else 0,
                  byte_ps=ps[2])
    return params, dict(selected=chosen, reference=candidates[0],
                        candidates=[dict(spec=c["spec"], mape=c["mape"]) for c in candidates])
