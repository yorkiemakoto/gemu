"""Boundary and corruption checks on top of the full archive validator."""
from copy import deepcopy
from pathlib import Path
import importlib.util
import json
import struct
import zlib

HERE = Path(__file__).resolve().parent
spec = importlib.util.spec_from_file_location("p42_board_verify", HERE/"verify.py")
v = importlib.util.module_from_spec(spec)
spec.loader.exec_module(v)


def reject(info, data):
    try:
        v.decode("AI1", info, data)
    except (ValueError, struct.error):
        return
    raise AssertionError("invalid capture accepted")


def check_entry():
    spec = importlib.util.spec_from_file_location("p42_entry", HERE/"entry/verify.py")
    entry = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(entry)
    meta = json.loads((entry.DATA/"capture.json").read_text())
    for key, offset in (("AS0", 0), ("AS1", 1725*24+12), ("BS1", -1)):
        raw = bytearray(zlib.decompress((entry.DATA/(key+".obs.zlib")).read_bytes()))
        raw.extend(zlib.decompress((entry.DATA/"readback.zlib").read_bytes()))
        raw[offset] ^= 1
        try:
            entry.decode(key, meta["runs"][key], raw)
        except ValueError:
            continue
        raise AssertionError("corrupt entry process accepted")


def test():
    check_entry()
    batches = v.verify()
    info = json.loads((v.DATA/"capture.json").read_text())["runs"]["AI1"]
    raw = (zlib.decompress((v.DATA/"AI1.obs.zlib").read_bytes()) +
           zlib.decompress((v.DATA/info["readback"]).read_bytes()))
    for old, new in (("fallback=none", "fallback=cpu"), ("guards=ok", "guards=bad"),
                     ("hz=54000000", "hz=0"), ("upload ", "wrong ")):
        altered = deepcopy(info)
        altered["log"] = [s.replace(old, new) for s in info["log"]]
        reject(altered, raw)
    for old, new in (("irq off", "irq on"), ("timeout 0", "timeout 1"),
                     ("cl_dispatch ", "cl_dispatch 1")):
        altered = deepcopy(info)
        altered["after"]["stat"] = [s.replace(old, new) for s in info["after"]["stat"]]
        reject(altered, raw)
    for pos in (0, 504*v.WIN.size+8, 504*v.WIN.size+12, 504*v.WIN.size+28, -1):
        altered = bytearray(raw)
        altered[pos] ^= 1
        reject(info, altered)
    reject(info, raw[:-1])
    reject(info, raw+b"X")
    # Exercise attribution separately. A rejected pulse never removes the client's time.
    n = next(i for i, r in enumerate(batches["AI1"]) if r["strict"] and r["latch_after"])
    for word in (16, 17, 18, 20, 21, 24, 26):
        altered = bytearray(raw)
        altered[n*v.WIN.size + word*4] ^= 1
        rows = v.decode("AI1", info, altered)
        v.require(len(rows) == 504 and rows[n]["reason"] is None and
                  rows[n]["end"] == batches["AI1"][n]["end"], "ambiguous window")
    v.require(sum(len(b) for k, b in batches.items() if k[1] in "SI") == 13374, "calls")
    v.require(sum(len(b) for k, b in batches.items() if k[1] == "C") == 3024, "controls")
    print("PASS 13374 CL, 3024 controls, 144 validation calls, 32 quiet windows and negative cases")


if __name__ == "__main__":
    test()
