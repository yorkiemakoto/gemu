"""Independent CLI, trace, mutation and container checks for the compute adapters."""
from pathlib import Path
import hashlib
import json
import struct
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
HERE = ROOT / "examples/compute"
CLI = Path(sys.argv[1]).resolve()
FILES = {"ptx": HERE / "kernels.ptx", "gfx900": HERE / "gfx900.elf", "gfx1030": HERE / "gfx1030.elf"}
MASK = 0xffffffff


def check(condition, why):
    if not condition:
        raise AssertionError(why)


def invoke(*args, error=None):
    p = subprocess.run([CLI, *map(str, args)], capture_output=True, text=True, timeout=10)
    if error is None:
        check(p.returncode == 0, (args, p.stderr[-800:]))
    else:
        check(p.returncode == 1 and not p.stdout and error in p.stderr, (args, error, p.stderr[-800:]))
    return p


def reference(op, n):
    words = []
    for i in range(n):
        a, b = (0x9e3779b9 * (i + 1)) & MASK, ((0xfeed0001 - 17 * i) ^ (i << 16)) & MASK
        x, y = (i % 61 - 30) / 4, (13 * i % 47 - 23) / 8
        if op in ("fadd", "fmul", "saxpy", "dot4"):
            v = {"fadd": x + y, "fmul": x * y, "saxpy": 1.5 * x + y}.get(op)
            if op == "dot4":
                v = sum((j % 61 - 30) * (13 * j % 47 - 23) for j in range(4*i, 4*i+4)) / 32
            words.append(struct.pack("<f", v))
        else:
            if op == "accumulate":
                v = a * sum(pow(b, k, 1 << 32) for k in range(1 + (b & 15)))
            else:
                v = {"add": a + b, "sub": a - b, "mul": a * b, "xor": a ^ b,
                     "choose": b if i & 1 else a}[op]
            words.append(struct.pack("<I", v & MASK))
    return b"".join(words)


def matrix(tmp):
    cases = {"pair_add": "fadd", "pair_mul": "fmul", "pair_uadd": "add", "pair_sub": "sub",
             "pair_umul": "mul", "pair_xor": "xor", "choose": "choose", "saxpy": "saxpy",
             "dot4": "dot4", "accumulate": "accumulate"}
    for entry, op in cases.items():
        expected = reference(op, 1003)
        targets = FILES.copy()
        if op in ("fadd", "fmul"):
            targets["v3d"] = ROOT / "examples/v3d/kernels.v3d"
        if op in ("add", "mul"):
            targets["v1"] = ROOT / ("examples/vector_" + op)
        for arch, path in targets.items():
            output = tmp / (arch + "-" + op)
            opts = ["--entry", entry] if arch != "v1" else []
            cmd = ["run", path, "--backend", arch, *opts, "--size", 1003,
                   "--check", op, "--json", "--dump", output]
            result = json.loads(invoke(*cmd).stdout)
            check(result["cpu_match"] and "model" not in result and result["guards"] == 21
                  and result["stores"] == 1003 and output.read_bytes() == expected, (arch, op, result))
            if op == "fadd":
                invoke(*cmd, error="new dump")
                check(output.read_bytes() == expected, "existing dump changed")


def trace(arch, path):
    for op, n in (("dot4", 65), ("accumulate", 33)):
        cmd = ["run", path, "--backend", arch, "--entry", op, "--check", op, "--size", n, "--json"]
        result = invoke(*cmd, "--trace", "--model", "--cost", "issue=2", "--cost", "sector_bytes=16",
                        "--cost", "load=3", "--cost", "sector=0x5")
        stats = json.loads(result.stdout)
        plain = invoke(*cmd, "--trace")
        check(plain.stderr == result.stderr, "model changed trace")
        check(all(stats[k] == v for k, v in json.loads(plain.stdout).items()), "model changed output")
        addresses, sectors, packets, branches = [], set(), set(), 0
        steps = 0
        for line in result.stderr.splitlines():
            row = dict(tok.split("=", 1) for tok in line.split() if "=" in tok)
            if "op" in row:
                steps += 1
                current = row
                branches += ("branch" in row["op"] or row["op"] == "bra")
                continue
            check(all(current[k] == row[k] for k in ("group", "wave", "pc")), "trace location")
            check(int(current["mask"], 16) & (1 << int(row["lane"])), "inactive memory operation")
            addr = int(row["address"], 16)
            sectors.add((steps, addr // 16))
            store = " store " in line
            packets.add((steps, store))
            if store:
                addresses.append(addr)
        loads = sum(not store for _, store in packets)
        stores = len(packets) - loads
        check(len(addresses) == n and sorted(addresses) == list(range(0x118000000, 0x118000000+4*n, 4)),
              "duplicate or missing stores")
        check(stats["steps"] == steps and stats["branches"] == branches and stats["sectors"] == len(sectors)
              and stats["load_packets"] == loads and stats["store_packets"] == stores
              and stats["model_cycles"] == steps*2 + branches + loads*3 + stores*4 + len(sectors)*5
              and stats["calibrated"] is False, (arch, stats))


def mutations(tmp, arch, original):
    path = tmp / "unrelated-name"
    data = original.read_bytes()
    cmd = ["run", path, "--backend", arch, "--entry", "pair_add"]
    path.write_bytes(data)
    invoke(*cmd, "--check", "fadd")
    if arch == "ptx":
        add, mul = b"add.rn.f32", b"mul.rn.f32"
    else:
        add, mul = (bytes.fromhex(x) for x in (("060f0402", "060f040a") if arch == "gfx900"
                                                else ("02070406", "02070410")))
    check(add in data, "missing test instruction")
    path.write_bytes(data.replace(add, mul, 1))
    invoke(*cmd, "--check", "fadd", error="reference mismatch")
    invoke(*cmd, "--check", "fmul")
    if arch == "ptx":
        for old, new, error in [
                (b"add.rn.f32", b"log.rn.f32", "unsupported opcode"),
                (b"sm_80", b"sm_11", "unsupported PTX target"),
                (b" .entry", b" .func", "expected .entry"),
                (b"pair_add_param_2,", b"pair_add_param_1,", "duplicate parameter"),
                (b"$L__BB0_2;", b"missing;", "branch target"),
                (b".b32 ", b".b16 ", "unsupported type"),
                (b"%r<9>", b"%r<999999>", "invalid integer"),
                (b"ret;", b"ret; bogus.u32 %r0, 0;", "unsupported opcode"),
                (b".address_size 64", b".address_size 32", "expected 64"),
                (b"//", b"/*", "unterminated comment"),
                (b".version", b"\x00.version", "invalid PTX")]:
            check(old in data, old)
            path.write_bytes(data.replace(old, new, 1))
            invoke(*cmd, "--check", "fadd", error=error)
        return
    # Locate sections independently, then vary container, relocation, metadata
    # and instruction fields separately, including the last instruction.
    section_at = struct.unpack_from("<Q", data, 40)[0]
    count = struct.unpack_from("<H", data, 60)[0]
    sections = [struct.unpack_from("<IIQQQQIIQQ", data, section_at + 64*i) for i in range(count)]
    code = next(row[4] for row in sections if row[2] == 6)
    rodata = next(row[4] for row in sections if row[1:3] == (1, 2))
    sym = next(row[4] for row in sections if row[1] == 2)
    rela = next(row[4] for row in sections if row[1] == 4)
    note = next(row[4] for row in sections if row[1] == 7)
    end = code + struct.unpack_from("<Q", data, sym+24+16)[0] - 4
    for off, fmt, value, error in [
            (0, "I", 0, "ELF64"), (8, "B", 3, "ELF64"), (48, "I", 0, "target"),
            (40, "Q", (1 << 64)-1, "truncated"), (60, "H", 0, "section count"),
            (section_at+64+32, "Q", 1 << 63, "truncated"), (sym+24, "I", MASK, "symbol offset"),
            (sym+24+8, "Q", 7, "symbol"), (rela+12, "I", 3, "another function"),
            (rela+16, "Q", 11, "relocation"), (rodata+8, "I", 0, "descriptor"),
            (rodata+56, "H", 0, "descriptor"), (note+20, "B", 0xc1, "MessagePack"),
            (code+4, "I", 0x12345, "kernarg load"), (code+28, "H", 1 if arch == "gfx900" else 2,
                                                      "invalid branch target"),
            (end, "I", MASK, "unsupported instruction"), (end, "I", 0xbf800000, "fall through")]:
        changed = bytearray(data)
        struct.pack_into("<" + fmt, changed, off, value)
        path.write_bytes(changed)
        result = invoke(*cmd, "--trace", "--check", "fadd", error=error)
        check(" store address=" not in result.stderr, "code was not prevalidated")
    # Force a legal back-edge to the same PC. The global step budget must
    # still apply when no lane is issuing a memory instruction.
    changed = bytearray(data)
    check(struct.unpack_from("<H", changed, code+30)[0] == 0xbf88, "expected EXECZ at PC 7")
    struct.pack_into("<I", changed, code+28, 0xbf82ffff)
    path.write_bytes(changed)
    invoke(*cmd, "--max-steps", 31, "--check", "fadd", error="pc=7: step limit")
    for end in (0, 1, 63, 1024, len(data)-1):
        path.write_bytes(data[:end])
        invoke(*cmd, "--check", "fadd", error="gemu:")


def packed(tmp, arch):
    image = HERE / ("packed.ptx" if arch == "ptx" else f"packed-{arch}.elf")
    cmd = ["run", image, "--backend", arch, "--entry", "rotate4", "--local", 128,
           "--size", 128, "--arg", "0x1000", "--arg", "0x2000", "--arg", "0x3000", "--arg", 1,
           "--buffer", "0x1000:4:0x40000000", "--buffer", "0x2000:4", "--buffer", "0x3000:1:0x40400000",
           "--trace", "--model", "--json"]
    p = invoke(*cmd)
    result = json.loads(p.stdout)
    scalar = [line for line in p.stderr.splitlines() if "scope=scalar" in line]
    count = 0 if arch == "ptx" else result["waves"]
    check(len(scalar) == count and all("load address=0x3000" in line for line in scalar), arch)
    check(result["sectors"] == result["waves"] + 2 and result["stores"] == 4, result)
    if arch == "ptx":
        return
    # Change the dispatch pointer load from grid_size_x to an unsupported field.
    data = image.read_bytes()
    instr = (struct.pack("<II", 0xc0020202, 12) if arch == "gfx900"
             else struct.pack("<II", 0xf4000102, 0xfa00000c))
    check(data.count(instr) == 1, "missing dispatch load")
    cmd[1] = tmp / "bad-grid"
    cmd[1].write_bytes(data.replace(instr, instr[:4] + b"\x10" + instr[5:]))
    invoke(*cmd, error="dispatch packet field")


def cli(tmp):
    rows = json.loads(invoke("backends", "--json").stdout)
    check([(r["name"], r["lanes"], r["address_bits"]) for r in rows] ==
          [("v1", 16, 64), ("v3d", 16, 32), ("ptx", 32, 64), ("gfx900", 64, 64),
           ("gfx1030", 32, 64)], rows)
    for option in ("--backend", "--entry", "--buffer", "--arg", "--cost", "--check", "--model"):
        check(option in invoke("run", "--help").stdout, option)
    invoke("backends", "--entry", error="usage")
    for arch, path in FILES.items():
        cmd = ["run", "--backend", arch, path, "--entry", "pair_uadd", "--size", 5]
        args = ["--arg", "0x1000", "--arg", "0x2000", "--arg", "0x3000", "--arg", 3]
        out = tmp / (arch + ".manual")
        result = invoke(*cmd, *args, "--buffer", "0x1000:3:17", "--buffer", "0x2000:3:0xffffffff",
                        "--buffer", "0x3000:5:42", "--dump", out, "--json")
        stats = json.loads(result.stdout)
        check(stats["cpu_match"] is None and stats["stores"] == 3, stats)
        check(struct.unpack("<11I", out.read_bytes()) == (17,)*3 + (MASK,)*3 + (16,)*3 + (42,)*2, arch)
        invoke(*cmd, *args, error="out of bounds")
        invoke(*cmd, "--check", "add", "--max-steps", 1, error="step limit")
        invoke(*cmd, "--check", "add", "--local", 32, error="size")
        invoke(*cmd, "--check", "add", "--arg", 2, error="manual")
        invoke(*cmd, "--check", "add", "--cost", "issue=2", error="requires")
        invoke(*cmd, "--check", "add", "--model", "--cost", "sector_bytes=6", error="model")
        invoke(*cmd, "--check", "add", "--model", "--cost", "issue=1", "--cost", "issue=2",
               error="unique")
        invoke(*cmd, "--arg", str(1 << 64), error="invalid number")
        invoke(*cmd, "--backend", "v3d", error="duplicate")
        invoke(*cmd, "--buffer", "0xff:0", error="invalid buffer")
        invoke("run", path, "--backend", arch, "--entry", "missing", error="gemu:")
    invoke("run", FILES["ptx"], "--backend", "cuda", error="unknown compute backend")
    invoke("run", FILES["gfx900"], "--backend", "gfx1030", "--entry", "pair_add", error="target")
    invoke("run", FILES["gfx1030"], "--backend", "ptx", "--entry", "pair_add", error="PTX")
    invoke("run", FILES["ptx"], "--backend", "gfx900", "--entry", "pair_add", error="ELF64")
    invoke("run", FILES["ptx"], error="GPUEMU-V1")


with tempfile.TemporaryDirectory() as folder:
    tmp = Path(folder)
    for line in (HERE / "SHA256SUMS").read_text().splitlines():
        digest, name = line.split()
        check(hashlib.sha256((HERE / name).read_bytes()).hexdigest() == digest, name)
    matrix(tmp)
    for arch, path in FILES.items():
        trace(arch, path)
        mutations(tmp, arch, path)
        packed(tmp, arch)
    cli(tmp)
print("PASS compute CLI, independent reference, trace accounting and mutations")
