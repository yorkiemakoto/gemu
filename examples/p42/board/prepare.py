"""Generate a client from the frozen P4.1 checks, with two *external* taps."""
from pathlib import Path
import hashlib
import sys

HERE = Path(__file__).resolve().parent
P41 = HERE.parents[1] / "p41" / "board"
sys.path.insert(0, str(P41))
from interval import prepare
from prepare import materialize


def generate(out):
    out.mkdir()
    prepare(out, materialize(out))
    client = (P41 / "run.c").read_text().split("static int exercise(")[0]
    for anchor, action in (
        ("    if (kernel_tic_fine_cnt(&start))", "    if (enter(completed)) return G2D_ERR_FAILED;\n"),
        ("    s->dispatch = rc;", "    if (leave(completed)) return G2D_ERR_FAILED;\n"),
    ):
        if client.count(anchor) != 1:
            raise ValueError("P4.1 client boundary changed")
        client = client.replace(anchor, action + anchor)
    (out / "client.h").write_text(client)
    print("P4.1 checks", hashlib.sha256(client.encode()).hexdigest())


if __name__ == "__main__":
    generate(Path(sys.argv[1]))
