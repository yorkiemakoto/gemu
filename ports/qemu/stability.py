#!/usr/bin/env python3
"""Five fresh native-v5 G2D + KUDA boots per group. Never retry a rejected boot."""
import argparse
from collections import Counter, defaultdict
from contextlib import redirect_stdout
import hashlib
import json
from pathlib import Path
import signal
import sys
import tempfile
import traceback

from accept import fingerprint
from boot import boot, stop
from timing import Timing
from verify import check, damaged_rows, verify


def strict(run, gemu, timing):
    text = (run / "serial.log").read_text(errors="replace")
    with (run / "verification.txt").open("w") as output, redirect_stdout(output):
        try:
            verify(run, "all", gemu, timing)
        except Exception as error:
            traceback.print_exc(file=output)
            if "kernel wake mismatch" in str(error) and "blocked=0 released=0" in text:
                return "no-block-observed"
            if damaged_rows(text):
                return "mixed-serial"
            return "other-rejection"
    return "strict-pass"


def main():
    if not __debug__:
        sys.exit("run without Python -O")
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("image", type=Path, help="native-v5 directory")
    parser.add_argument("--build", type=Path, default=Path("build-p4-qemu"))
    parser.add_argument("--p3-build", type=Path, help="optional independent P3 control build")
    parser.add_argument("--compare-serial", action="store_true",
                        help="also test both modes with deferred p35pair stdout")
    parser.add_argument("--wake-probe", action="store_true",
                        help="dump the optional wake-v5 lock trace after each boot")
    args = parser.parse_args()
    image, build = args.image.resolve(), args.build.resolve()
    if args.wake_probe:
        from wake import symbols
        if args.p3_build or args.compare_serial:
            parser.error("wake-v5 uses its own functional and timed groups")
        symbols(image / "symbols")
    groups = {}
    if args.p3_build:
        groups["p3"] = (args.p3_build.resolve(), False, False)
    groups["functional"] = (build, False, False)
    groups["timed"] = (build, True, False)
    if args.compare_serial:
        groups["functional-file"] = (build, False, True)
        groups["timed-file"] = (build, True, True)
    before = fingerprint(image)
    manifest = image / "SHA256SUMS"
    if manifest.is_file():
        check(set(before.splitlines()) <= set(manifest.read_text().splitlines()), "image differs")
    (build / "logs").mkdir(exist_ok=True)
    series = Path(tempfile.mkdtemp(prefix="series-", dir=build / "logs"))
    print(series, flush=True)
    plan = [(name, f"{name}-{i}") for i in range(1, 6) for name in groups]
    binaries = {str(root / f) for root, _, _ in groups.values()
                for f in ("obj/qemu-system-aarch64", "gemu/gemu")}
    if args.wake_probe:
        binaries.add(str(image / "symbols"))

    def digests():
        return {f: hashlib.sha256(Path(f).read_bytes()).hexdigest() for f in sorted(binaries)}

    hashes = digests()
    (series / "plan.json").write_text(json.dumps(dict(image=str(image), fingerprints=before,
                                                     binaries=hashes, order=plan,
                                                     wake_probe=args.wake_probe), indent=2) + "\n")
    counts = defaultdict(Counter)
    with (series / "results.jsonl").open("w") as results:
        for name, label in plan:
            root, timed, deferred = groups[name]
            run = series / label
            timing = Timing() if timed else None
            try:
                boot(root, image, "all", "on", 90, timing, defer_pair=deferred, run=run,
                     wake_probe=args.wake_probe)
                (run / "SHA256SUMS").write_text(before)
            except Exception:
                (run / "failure.txt").write_text(traceback.format_exc())
                verdict = "boot-or-capture-error"
            else:
                verdict = strict(run, root / "gemu/gemu", timing)
            counts[name][verdict] += 1
            print(label, verdict, flush=True)
            print(json.dumps(dict(group=name, run=label, verdict=verdict)), file=results, flush=True)
    check(fingerprint(image) == before and digests() == hashes, "image or executable changed")
    print(json.dumps(counts, indent=2))
    if any(c["strict-pass"] != 5 for c in counts.values()):
        sys.exit("At least one boot failed strict acceptance. See results.jsonl.")


if __name__ == "__main__":
    signal.signal(signal.SIGTERM, stop)
    main()
