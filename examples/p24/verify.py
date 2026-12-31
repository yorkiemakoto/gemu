"""Check live KUDA executions against the independent CPU oracle."""
import argparse
import os
from pathlib import Path
import re
import subprocess
import tempfile

from prepare import OPS39, checked, digest, entries
from reference import fixtures, WORDS

PROBES = "e5543b55cbcf57b71099b0e56c52cadd8ea143e3a4d00707d37831d6fc374c95"


def require(test, message):
    if not test:
        raise ValueError(message)


def inputs(path):
    legacy = checked(path / "ops.v3d", OPS39)
    probes = checked(path / "probes.v3d", PROBES)
    data, cases = fixtures()
    require((path / "input.bin").read_bytes() == data, "input mismatch")
    print("input", digest(data), "ops", digest(legacy), "probes", digest(probes))
    return {name: blob for image in (legacy, probes)
            for name, _, blob in entries(image, 580)}, cases


def fnv(blob):
    h = 2166136261
    for byte in blob:
        h = ((h ^ byte) * 16777619) & 0xffffffff
    return f"{h:08x}"


def dispatches(log, source, blobs, expected):
    probe = "PI g2d_version=71" if source == "PI" else "kuda: g2d probe rc=0 version=71"
    require(probe in log, "missing G2D probe")
    handles, launches = {}, []
    for line in log.splitlines():
        if line.startswith(source + " CL_PROGRAM"):
            m = re.fullmatch(source + r" CL_PROGRAM handle=(\d+) bytes=(\d+) fnv=([a-f0-9]{8})", line)
            require(m, line)
            handle, length, checksum = m.groups()
            handles[handle] = (int(length), checksum)
        if line.startswith(source + " CL_DISPATCH"):
            suffix = r" fence=complete waves=(\d+) steps=([1-9]\d*)" if source == "GEMU" else ""
            m = re.fullmatch(source + r" CL_DISPATCH=0 handle=(\d+) groups=(\d+),1,1 local=(\d+)" + suffix, line)
            require(m, line)
            handle, groups, local = m.groups()[:3]
            if source == "GEMU":
                require(int(m[4]) == int(groups)*int(local)//16, line)
            launches.append((handles[handle], int(groups), int(local)))
    wanted = [((len(blobs[name]), fnv(blobs[name])), groups, local)
              for name, groups, local in expected]
    require(launches == wanted, f"{source} upload, geometry or dispatch mismatch {launches}")


def verify(run, source, blobs, cases):
    graph = (run / "graph.log").read_text()
    require("RASPI5_V3D_GRAPH_OK" in graph, "upstream graph test")
    dispatches(graph, source, blobs, [("vec_add", 10, 128)] * 7)
    log = (run / "check.log").read_text()
    device = "GEMU (V3D 7.1)" if source == "GEMU" else "VideoCore VII (V3D 7.1)"
    require("device=" + device in log and "PASS launches=15 fallback=none" in log, "backend or status")
    dispatches(log, source, blobs, [c[:3] for c in cases])
    data = (run / "output.bin").read_bytes()
    pos = 0
    for index, (name, _, _, ref) in enumerate(cases, 1):
        require(f"done={index} entry={name} sync=0" in log, f"missing sync {index}")
        got = data[pos:pos+len(ref)]
        require(len(got) == len(ref), f"short read for {name}")
        if got != ref:
            word = next(i for i, (x, y) in enumerate(zip(got, ref)) if x != y) // 4
            offset = word * 4
            raise ValueError(f"{source} {index} {name} BO={word//WORDS} word={word%WORDS} "
                             f"expected={ref[offset:offset+4].hex()} actual={got[offset:offset+4].hex()}")
        pos += len(ref)
    require(pos == len(data), "extra result bytes")
    print(f"PASS {source} graph=7 launches=15 compared_words={pos//4} bitwise=yes sha256={digest(data)}")
    return data


def host(path, clients):
    out = Path(tempfile.mkdtemp(prefix="gemu-", dir=path))
    print("local", out)
    for name in ("ops.v3d", "probes.v3d", "input.bin"):
        (out / name).symlink_to((path / name).resolve())
    for name, args in (("graph", ["ops.v3d"]), ("check", [])):
        with (out / (name + ".log")).open("wb") as log:
            subprocess.run([clients.resolve() / ("kuda_" + name), *args], cwd=out,
                           env=dict(os.environ, KUDA_DEVICE="gemu", GEMU_KUDA_TRACE="1"),
                           stdout=log, stderr=subprocess.STDOUT, check=True)
    return out


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("path", type=Path)
    parser.add_argument("--inputs", action="store_true")
    parser.add_argument("--host", type=Path)
    parser.add_argument("--pi", type=Path, action="append", default=[])
    args = parser.parse_args()
    blobs, cases = inputs(args.path)
    if not args.inputs:
        require(args.host or args.pi, "select --host or --pi")
        for name in sorted(set(c[0] for c in cases)):
            blob = blobs[name]
            words = int.from_bytes(blob[608:612], "little")
            print(name, "qpu", digest(blob[684:684+words*4]), "gpd3", fnv(blob))
        results = []
        if args.host:
            results.append(verify(host(args.path, args.host), "GEMU", blobs, cases))
        for run in args.pi:
            results.append(verify(run, "PI", blobs, cases))
        require(all(x == results[0] for x in results), "cross-run difference")
