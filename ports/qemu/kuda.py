"""Verify the pinned guest KUDA module and every live input/output word."""
import hashlib
from pathlib import Path
import re
import shutil
import struct
import subprocess

OPS_SHA256 = "917fe6ee6a0fe3b98da3ff3505e70b7c635820d36768af2ec2abc129bff1d6cc"
N, WORDS = 1027, 1035


def module(disk):
    tool = shutil.which("debugfs") or "/opt/homebrew/opt/e2fsprogs/sbin/debugfs"
    if not Path(tool).is_file():
        raise RuntimeError("put e2fsprogs debugfs on PATH to read the guest module")
    raw = subprocess.check_output([tool, "-R", "cat /lib/kuda/ops.v3d", disk], timeout=30)
    if hashlib.sha256(raw).hexdigest() != OPS_SHA256:
        raise ValueError("unexpected /lib/kuda/ops.v3d")
    return raw


def floats(values):
    return struct.pack(f"<{len(values)}f", *values)


def pack(*values):
    return struct.pack(f"<{len(values)}I", *values)


def standalone(run, gemu, ops, name, offset, groups, buffers, params, result):
    # Synthetic GEMUTRCE source 2. Keep the guest KFAT intact and use
    # independent BO addresses. The CLI relocates the bindings again.
    count = len(buffers)
    entry = name.encode()
    record = b"GEMUTRCE" + pack(1, 71, 2, groups, 1, 1, 128, len(entry), len(ops),
                                len(params), count, count) + entry + ops + pack(*params)
    bindings = b""
    for i, (data, mode) in enumerate(buffers, 1):
        base = i << 16
        record += pack(base, len(data), mode) + data
        bindings += pack(base + offset, len(data) - offset)
    path = run / f"{name}-{offset}.gemutrace"
    path.write_bytes(record + bindings + pack(0, 0) + result)
    diff = subprocess.check_output([gemu, "diff", path], text=True)
    if "PASS diff" not in diff or "bitwise=yes" not in diff:
        raise ValueError(diff)
    print("standalone", diff.strip())


def readbacks(text, masked):
    """Require v5's complete, ordered report after all dispatches."""
    completed = masked - 1 if masked else 3
    assert text.count("P35 readback ") == completed * (WORDS // 9), "missing or duplicate readback"
    assert text.count("P35 result ") == (masked or 3) and text.count("P35 op=") == completed
    start = text.index("P35 readback " if completed else "P35 result ")
    if completed:
        assert start > text.rindex("P35 unpin ") > text.rindex("P35 isr=")
    lines = iter(text[start:].splitlines())
    results = []
    for case in range(completed):
        words = []
        for i in range(0, WORDS, 9):
            row = re.fullmatch(rf"P35 readback {case} {i:04d} ([0-9a-f]{{72}})", next(lines, ""))
            assert row, f"malformed KUDA case {case} row {i}"
            words.extend(int(row[1][k:k + 8], 16) for k in range(0, 72, 8))
        assert next(lines, "") == f"P35 result case={case} copied=1 bad=-1 line=0 rc=0"
        results.append(pack(*words))
    if masked:
        assert start > text.index("P35 FAIL id=")
        failed = re.fullmatch(rf"P35 result case={completed} copied=0 bad=-1 line=([1-9]\d*) rc=719",
                              next(lines, ""))
        assert failed, "timeout must reject readback and return 719"
        results.append(None)
    for name, offset in (("vec_add", 0), ("vec_add", 4), ("scale_f32", 0))[:completed]:
        assert next(lines, "") == f"P35 op={name} off={offset} checked=1027 guards=8"
    if masked:
        assert next(lines, "") == f"P35 KUDA FAIL case={completed} line={failed[1]} rc=719"
    else:
        assert next(lines, "") == "P35 KUDA PASS"
    return results


def verify_kuda(text, jobs, run, gemu, masked):
    assert "P35 kuda probe=0 version=71 count=1 device=VideoCore VII (V3D 7.1) forced=0" in text
    assert "kuda: g2d probe rc=0 version=71" in text and "P35 KUDA mismatch" not in text
    assert text.count("P35 KUDA PASS") == int(not masked)
    assert text.count("P35 KUDA FAIL") == int(bool(masked))
    if masked:
        assert "kuda: launch vec_add rc=-3" in text
    assert len(jobs) == (masked or 3)
    assert len(jobs) == 1 or jobs[0].cfg == jobs[1].cfg
    actual = readbacks(text, masked)
    ops = (run / "ops.v3d").read_bytes()
    assert hashlib.sha256(ops).hexdigest() == OPS_SHA256
    image = ops[40:]  # single arch=71 KFAT section
    assert image[:4] == b"KVD7"
    x = [(j % 251 - 125) * 0.25 for j in range(WORDS)]
    y = [(N - j) * 0.5 for j in range(WORDS)]
    previous = None
    owner = re.search(r"P35 pin owner=(\d+) ", text)
    assert owner and int(owner[1]) > 0
    records = re.findall(r"P35 (?:pin |ssbo=|unpin )[^\n]+|P35 (?:isr=|FAIL id=)\d+", text)
    bindings = []
    for job, offset, scale, serial in zip(jobs, (0, 4, 0), (False, False, True), actual):
        name = "scale_f32" if scale else "vec_add"
        record = 32 + 584 * (49 if scale else 0)
        assert image[record:record + len(name) + 1] == name.encode() + b"\0"
        blob = struct.unpack_from("<I", image, record + 128)[0]
        words = struct.unpack_from("<I", image, blob + 608)[0]
        code = struct.unpack_from(f"<{words}I", image, blob + 684)
        base = job.cfg[5] & ~7
        seen = {}
        for i in range(words):
            pa = job.translate(base + i * 4)
            if pa in job.reads:
                seen[i] = job.word(pa)
                assert seen[i] == code[i], f"{name} code word {i}"
        # The vec_add scalar path skips the packed loop. Check the exact
        # fetched subset. The full module above is checked against disk.
        assert set(seen) == set(range(words)) - (set() if scale else set(range(24, 120)))
        groups = 9 if scale else 10
        assert job.retired == ((2631 if scale else 6467), groups * 8, N)
        assert job.cfg[:4] == (groups << 16, 65536, 65536, (groups - 1) << 20 | 0x7180)
        assert job.cfg[7] == 0
        assert job.cfg[4] == groups * 8 and job.cfg[5] & 7 == (5 if scale else 4)
        uv = job.cfg[6]
        start = offset // 4
        if scale:
            params = (N, 128)
            assert job.fetch(uv, 5) == pack(65535, 25, 128, N, 8)
            a, b = struct.unpack("<2I", job.fetch(uv + 20, 2))
            out = a
            factor = floats([-0.375])
            assert job.fetch(b, 1) == factor
            expected = floats([v * -0.375 for v in x[:N]] + x[N:])
            buffers = [(floats(x), 3), (factor, 1)]
        else:
            params = (N, groups, 128)
            assert job.fetch(uv, 6) == pack(65535, 25, N, 128, groups, 40)
            zero, a, b, out, delta = struct.unpack("<5I", job.fetch(uv + 64, 5))
            assert (zero, delta) == (0, 0xffffffec)
            assert job.fetch(b, N) == floats(y[start:start + N])
            if previous is not None:
                assert (a, b, out) == tuple(v + 4 for v in previous)
            previous = (a, b, out)
            initial = [-6543.0] * WORDS
            result = initial.copy()
            for i in range(start, start + N):
                result[i] = x[i] + y[i]
            expected = floats(result)
            buffers = [(floats(x), 1), (floats(y), 1), (floats(initial), 2)]
        assert job.fetch(a, N) == floats(x[start:start + N])
        addresses = (a, b) if scale else (a, b, out)
        physical = [(job.binding(va, len(data) - offset, mode & 2), len(data) - offset, int(bool(mode & 2)))
                    for va, (data, mode) in zip(addresses, buffers)]
        bindings.extend(f"P35 pin owner={owner[1]} pa={pa:08x} bytes={size}"
                        for pa, size, _ in physical)
        bindings.extend(f"P35 ssbo={i} pa={pa:08x} size={size} write={write}"
                        for i, (pa, size, write) in enumerate(physical))
        if job.token == masked:
            # The driver quarantines the failed job and retains its pins.
            bindings.append(f"P35 FAIL id={job.token}")
            assert serial is None
            status = "readback=0 rejected=719"
        else:
            bindings.append(f"P35 isr={job.token}")
            bindings.extend(f"P35 unpin pa={pa:08x} ok=1" for pa, _, _ in physical)
            assert serial == expected, f"{name} offset {offset} guest readback or guard mismatch"
            (run / f"{name}-{offset}.bin").write_bytes(serial)
            status = f"readback={WORDS} guards=8 sha256={hashlib.sha256(serial).hexdigest()}"
        outputs = struct.unpack_from(f"<{N}I", expected, offset)
        wanted = {job.translate(out + i * 4, True): value for i, value in enumerate(outputs)}
        assert len(wanted) == len(job.writes) == N and dict(job.writes) == wanted
        standalone(run, gemu, ops, name, offset, groups, buffers, params, expected)
        print(f"PASS {name} offset={offset} token={job.token} code_words={len(seen)}/{words} "
              f"stores={N} A={a:#x} B={b:#x} out={out:#x} {status}")
    assert records == bindings, "unexpected pin, SSBO or unpin"
