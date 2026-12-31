"""Verify P2.5 archive comparisons and fail closed on stale or invalid evidence."""
import csv
import json
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile

suite = Path(__file__).resolve().parents[1] / "examples/p25"
sys.path.insert(0, str(suite))
from cases import PLAN, SIZE, fixtures
from compare import mismatch, tolerances
from records import restore, inject
from profile import independent


def check(ok, why):
    if not ok:
        raise ValueError(why)


def policies():
    _, cases = fixtures(bytes(16))
    expected = cases[14][3]
    data = bytearray(expected)
    pos = SIZE+8
    data[pos:pos+8] = data[pos+4:pos+8] + data[pos:pos+4]
    check(not mismatch(expected, data, "tickets", PLAN[14], {}), "legal permutation")
    data[pos:pos+4] = data[pos+4:pos+8]
    check(mismatch(expected, data, "tickets", PLAN[14], {})["index"] == 3, "duplicate ticket")
    expected = cases[8][3]
    data = bytearray(expected)
    data[SIZE*3+54*4] ^= 1
    check(mismatch(expected, data, "gemm", PLAN[8], {}), "exact mismatch")
    for spec in ("gemm:1e-6:0", "gemm:0:1e-6"):
        t = tolerances([spec])
        check(not mismatch(expected, data, "gemm", PLAN[8], t), "within tolerance")
    data[-1] ^= 1
    check(mismatch(expected, data, "gemm", PLAN[8], t)["index"] == 2111, "strict guard")
    struct.pack_into("<f", data, 3*SIZE+54*4, float("nan"))
    check(mismatch(expected, data, "gemm", PLAN[8], t)["index"] == 54, "nan")
    for spec in ("tickets:1:0", "gemm:-1:0", "gemm:0:nan", "gemm:inf:0"):
        try:
            tolerances([spec])
        except ValueError:
            continue
        raise ValueError(spec)


def main(root, build, images):
    a, b = root / "a", root / "b"
    for dest in (a, b):
        restore(suite / dest.name, dest, *images)

    def run(name, code, *paths):
        out = root / name
        r = subprocess.run([sys.executable, "-B", suite / "batch.py", *paths,
                            "--out", out, "--build", build])
        check(r.returncode == code, (name, r.returncode))
        return json.loads((out / "summary.json").read_text())["samples"]

    reports = run("valid", 0, a, b)
    subprocess.run([sys.executable, "-B", suite.parent / "p4/compare.py", build / "gemu",
                    root / "valid", root / "timed"], check=True)
    check(len(reports) == 2 and all(r["words_per_layer"] == 135168 for r in reports), "size")
    # The live KUDA client must produce the same readback and request log
    # without the profiling observer. Keep all archived samples untouched.
    plain = root / "plain"
    plain.mkdir()
    for name in ("input.bin", "ops.v3d", "probes.v3d"):
        (plain / name).symlink_to(a / name)
    env = dict(os.environ, KUDA_DEVICE="gemu", V3D_ENABLE="1", KUDA_V3D_POOL="0",
               GEMU_KUDA_TRACE="1", GEMU_KUDA_REQUESTS="1")
    env.pop("GEMU_KUDA_PROFILE", None)
    with (plain / "check.log").open("wb") as log:
        subprocess.run([build / "ports/kuda/kuda_batch"], env=env, cwd=plain,
                       stdout=log, stderr=subprocess.STDOUT, check=True)
    for name in ("output.bin", "check.log"):
        check((plain / name).read_bytes() == (root / "valid/1" / name).read_bytes(),
              "profiling changed KUDA " + name)
    q6 = root / "valid/1/16-q6k_gemv"
    events = root / "events"
    subprocess.run([build / "gemu", "diff", q6.with_suffix(".gemutrace"), "--events", events],
                   check=True)
    with events.open() as f:
        independent(json.loads(q6.with_suffix(".json").read_text()), list(csv.DictReader(f)))
    copy = root / "changed"
    inject(a, copy)
    check("repeated sample" in run("duplicate", 1, a, copy)[1]["error"], "duplicate ID")
    result = run("injected", 2, copy)[0]["first_difference"]
    check((result["dispatch"], result["bo"], result["index"]) == (9, 3, 54), result)
    writer = result["gemu_replay_writer"]
    check([writer[k] for k in ("pc", "group", "wave", "lane")] == [161, 0, 3, 2], writer)
    check(result["pi_writer"] == "unknown", "fabricated board writer")
    run("tolerant", 0, copy, "--tolerance", "gemm:0:1e-6")
    out = copy / "pi-archive/output.bin"
    original = (a / "pi-archive/output.bin").read_bytes()
    check(out.read_bytes() != original, "unchanged injection")
    out.write_bytes(original[:-1] + bytes([original[-1] ^ 1]))
    bad = run("guard", 2, copy)[0]["first_difference"]
    check(bad["gemu_replay_writer"] == "unknown" and bad["index"] == 2111, bad)
    out.write_bytes((b / "pi-archive/output.bin").read_bytes())
    check("stale" in run("stale", 1, copy)[0]["error"], "accepted stale readbacks")
    out.write_bytes(original)
    log = copy / "pi-archive/check.log"
    raw = log.read_text()
    for index, (key, replacement) in enumerate([
            ("groups=8", "groups=7"), ("uniforms 1003", "uniforms 1002"), ("fnv=db7", "fnv=ab7"),
            ("entry=vec_add", "entry=vec_mul"), ("sync=0", "sync=1"), ("/4/8448/", "/8/8448/")]):
        log.write_text(raw.replace(key, replacement, 1))
        check(run("invalid"+str(index), 1, copy)[0]["status"] == "error", key)
    log.unlink()
    run("missing", 1, copy)
    inputs = copy / "input.bin"
    contents = inputs.read_bytes()
    inputs.write_bytes(contents[4:])
    check("input" in run("input", 1, copy)[0]["error"], "changed input")
    inputs.write_bytes(contents)
    image = copy / "ops.v3d"
    image.write_bytes(image.read_bytes()[:-1])
    check("digest" in run("corrupt", 1, copy)[0]["error"], "corrupt image")


if __name__ == "__main__":
    policies()
    if len(sys.argv) > 1:
        with tempfile.TemporaryDirectory() as tmp:
            main(Path(tmp), Path(sys.argv[1]).resolve().parent, list(map(Path, sys.argv[2:])))
