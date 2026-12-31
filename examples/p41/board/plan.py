"""Fixed, data-independent workload selection. This module reads no observations."""
from hashlib import sha256

RUNS = ("A", "B", "C")
ROUNDS = 21


def workloads():
    cases = []

    def add(entry, label, groups, args, words=0, split="train", family=None):
        local = 16 if entry in ("minimal", "chain", "four", "chase") else 128
        dims = {"minimal": [], "chase": [], "gather": [groups, local],
                "stream": [groups, local], "q6k_gemv": [groups, local]}
        cases.append(dict(id=entry + "_" + label, split=split, family=family or entry,
                          entry=entry, groups=groups, local=local, args=args,
                          uniforms=args + dims.get(entry, [local]), words=words))

    for n in (0, 1, 16):
        add("minimal", str(n), 1, [n])
    for entry in ("chain", "four"):
        for n in (0, 64, 512, 2048, 8192):
            add(entry, str(n), 1, [n, 13])
        for groups in (4, 16, 64):
            add(entry, "g%d" % groups, groups, [512, 13])
        add(entry, "g8", 8, [1024, 13], split="holdout")

    # The bound allocation is constant across the working-set sweep.
    for words in (1024, 16384, 131072):
        for n in (0, 128, 1024):
            add("chase", "%d_%d" % (words, n), 1, [n], words)
    add("chase", "4096_384", 1, [384], 4096, "holdout")
    for entry in ("gather", "stream"):
        def sweep(label, groups, n, words, stride=1, split="train"):
            args = [n, words - 1] + ([stride] if entry == "gather" else [])
            add(entry, label, groups, args, words, split)

        for n in (0, 16, 128):
            sweep("n%d" % n, 8, n, 131072)
        for words in (1024, 4096, 16384, 65536):
            sweep("w%d" % words, 8, 128, words)
        # Identical total work. Only the group count and trip count vary.
        for groups in (1, 2, 4, 16, 32, 64, 128):
            sweep("g%d" % groups, groups, 1024 // groups, 131072)
        sweep("w8192", 8, 64, 8192, split="holdout")
        sweep("g256", 256, 4, 131072, split="holdout")
    for stride in (2, 4, 16, 17):
        add("gather", "s%d" % stride, 8, [128, 131071, stride], 131072)
    add("gather", "s7", 8, [128, 131071, 7], 131072, "holdout")

    for n in (1003, 32771):
        add("pair_add", str(n), (n + 127) // 128, [n], n, "holdout")
        add("chunk_sum", str(n), (n + 2047) // 2048, [n], n, "holdout")
    for rows, depth in ((17, 512), (64, 256), (129, 1024)):
        add("q6k_gemv", "%dx%d" % (rows, depth), (rows + 127) // 128,
            [rows, depth], split="holdout")
    return cases


def order(run, round_no, cases):
    # Portable permutation, independent of Python's PRNG implementation.
    def key(i):
        return sha256(("p41-v1/%s/%d/%s" % (run, round_no, cases[i]["id"])).encode()).digest()
    return sorted(range(len(cases)), key=key)
