"""Package compiled probes with just the three validation entries."""
from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "p24"))
from prepare import OPS39, SAMPLES, KERNELS, checked, digest, entries, repackage


def image(probe, ops):
    result = [(record, blob) for _, record, blob in entries(probe.read_bytes(), 584)]
    result += [(r, b) for name, r, b in entries(checked(SAMPLES, KERNELS), 584)
               if name in ("pair_add", "chunk_sum")]
    # Restore the four unused pointer slots before applying P2.4 repack.
    result += [(r[:450] + bytes(4) + r[450:], b)
               for name, r, b in entries(checked(ops, OPS39), 580) if name == "q6k_gemv"]
    if len(result) != 9:
        raise ValueError("missing entry")
    return repackage(result)


if __name__ == "__main__":
    probe, ops, out = map(Path, sys.argv[1:])
    data = image(probe, ops)
    with out.open("xb") as file:
        file.write(data)
    print(digest(data))
