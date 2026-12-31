"""Preserve actual Pi readbacks without redistributing the external images."""
import argparse
import gzip
import hashlib
import json
from pathlib import Path
import re
import shutil

from cases import FRAME, PLAN, SIZE, digest, load, prepare, require


def save(path, archive):
    sample, inputs, _, _ = load(path)
    run, = path.glob("pi-*")
    log = (run / "check.log").read_bytes()
    data = (run / "output.bin").read_bytes()
    transfer = (path / "transfer.log").read_text()
    require("raspberry-pi5-2g" in transfer and "removed directory" in transfer and
            "installed image unchanged" in transfer and log.decode() in transfer, "transfer evidence")
    checksums = dict((name, md5) for md5, name in re.findall(
        r"^([0-9a-f]{32}) +/tmp/gemu_\w+/([\w.]+)$", transfer, re.M))
    for name in ("input.bin", "ops.v3d", "probes.v3d", "output.bin"):
        file = (run if name == "output.bin" else path) / name
        require(hashlib.md5(file.read_bytes()).hexdigest() == checksums[name], name)
    record = dict(board="EwokOS raspberry-pi5-2g", sample=sample.hex(),
                  transfer_md5=checksums, input_sha256=digest(inputs), log_sha256=digest(log),
                  output_sha256=digest(data), removed_directory=True, installed_image_unchanged=True)
    archive.mkdir()
    (archive / "record.json").write_text(json.dumps(record, indent=2)+"\n")
    (archive / "check.log").write_bytes(log)
    (archive / "output.bin.gz").write_bytes(gzip.compress(data, mtime=0))


def restore(archive, path, ops39, ops55, waves):
    record = json.loads((archive / "record.json").read_text())
    sample = bytes.fromhex(record["sample"])
    log = (archive / "check.log").read_bytes()
    with gzip.open(archive / "output.bin.gz") as f:
        data = f.read(len(PLAN)*FRAME + 1)
    require(len(data) == len(PLAN)*FRAME and digest(data) == record["output_sha256"] and
            digest(log) == record["log_sha256"], "archive digest mismatch")
    prepare(path, ops39, ops55, waves, sample)
    (path / "sample").write_text(sample.hex()+"\n")
    _, inputs, _, _ = load(path)
    require(digest(inputs) == record["input_sha256"], "regenerated input digest mismatch")
    pi = path / "pi-archive"
    pi.mkdir()
    (pi / "check.log").write_bytes(log)
    (pi / "output.bin").write_bytes(data)


def inject(path, copy):
    load(path)
    run, = path.glob("pi-*")
    shutil.copytree(path, copy)
    output = copy / run.name / "output.bin"
    data = bytearray(output.read_bytes())
    data[8*FRAME + 3*SIZE + 54*4] ^= 1  # dispatch 9, GEMM element 50
    output.write_bytes(data)


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("action", choices=["save", "restore", "inject"])
    p.add_argument("source", type=Path)
    p.add_argument("destination", type=Path)
    p.add_argument("images", nargs="*", type=Path)
    args = p.parse_args()
    if len(args.images) != (3 if args.action == "restore" else 0):
        p.error("restore takes three additional arguments OPS39 OPS55 WAVES")
    {"save": save, "restore": restore, "inject": inject}[args.action](
        args.source, args.destination, *args.images)
