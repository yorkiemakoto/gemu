# GPUEMU-V1 instruction set

[Documentation](README.md) · [简体中文](isa.zh-CN.md) · [C ABI](api.md)

Use the [default build](../README.md#quickstart) from the repository root. V1 is a small unsigned integer ISA for experimenting with lanes, masks and reductions. For native QPU binaries, use [`gemu v3d`](v3d-p1.md).

## Run a text program

```sh
./build-release/gemu run examples/vector_add
./build-release/gemu run examples/vector_mul
./build-release/gemu run examples/reduce_sum --size 17
```

The checksums are `1511521`, `674194534` and `153`. The first two programs use 1,003 inputs. Specify `--size` in decimal from 1 to 4,194,304. The CLI generates `A[i] = i + 1` and `B[i] = 2*i + 3`. It puts A, B and the output in slots 0, 1 and 2.

## CLI file format

The first line must be `GPUEMU-V1 <elements|groups> <add|mul|sum>`. Remaining lines contain one 16-digit hex instruction each, most significant digit first, without `0x`. Blank lines after the header and `#` comments are allowed.

- `elements` produces one value per input in one pass. [vector_add](../examples/vector_add) and [vector_mul](../examples/vector_mul) differ at PC 3 and in their reference selection.
- `groups` produces one value per group. [reduce_sum](../examples/reduce_sum) keeps only lane 0 after reduction and stores by group index. The CLI reuses slot 2 as the next slot 0 and leaves slot 1 unchanged. Size 17 produces partials 136 and 17, then 153. Even size 1 runs once.
- `add`, `mul` and `sum` select the CPU comparison. Execution is determined by the instruction stream. A wrong output shape or value fails verification.

### Check a change to the instruction stream

Copy the program into the build directory and replace the ADD at PC 3 with MUL. Keep its `add` reference. The following run should exit 1 with `reference mismatch index=0 expected=4 actual=3`. The first inputs are 1 and 3. The comparison catches the changed opcode even though the header still selects addition.

```sh
sed 's/02010310/02010311/' examples/vector_add > build-release/changed-v1
./build-release/gemu run build-release/changed-v1
```

## Encoding

The [C encoder](../include/gemu/v1.h) packs each instruction into a `uint64_t`. [Decoding](../src/v1.cpp) requires 1–65,536 words, register indices 0–15 and zero in unused fields. The PC is a zero-based word index.

| Bits | 63…32 | 31…24 | 23…16 | 15…8 | 7…0 |
| --- | --- | --- | --- | --- | --- |
| Field | imm | b | a | dst | op |

For example, `gemu_v1_word(GEMU_ADD, 3, 1, 2, 0)` produces `0000000002010310`, adding r1 and r2 into r3.

## Semantics

The launch accepts 1 to 2³²−1 threads. Each group starts at PC 0 with 16 lanes, each with 16 zeroed `uint32_t` registers including writable r0. Only lanes with `16 * group + lane < threads` start active. Data instructions affect active lanes. Arithmetic wraps modulo 2³² and comparisons are unsigned.

| Hex op | Instruction | Fields | Effect |
| --- | --- | --- | --- |
| 01 | END | — | Complete this group |
| 02 | MOVI | dst, imm | r[dst] ← imm |
| 03 | TID | dst | Global index 16 × group + lane |
| 04 | LANE | dst | Lane index 0–15 |
| 05 | GROUP | dst | Zero-based group index |
| 10 | ADD | dst, a, b | r[dst] ← r[a] + r[b] |
| 11 | MUL | dst, a, b | r[dst] ← r[a] × r[b] |
| 12 | SUB | dst, a, b | r[dst] ← r[a] − r[b] |
| 13 | LT | dst, a, b | Write 1 if r[a] < r[b], else 0 |
| 20 | LD | dst, a, imm | Load a word from buffers[imm] + 4 × r[a] into r[dst] |
| 21 | ST | a, b, imm | Store r[a] at buffers[imm] + 4 × r[b] |
| 30 | MASK | a | Permanently disable lanes with r[a] equal to zero |
| 31 | JMP | imm | Jump to absolute PC imm |
| 32 | BANY | a, imm | Jump if any active lane has nonzero r[a] |
| 40 | REDUCE_ADD | dst, a | Sum all active r[a] before broadcasting to active r[dst] |

LD and ST select slots 0–2. Addresses are 64-bit and cannot wrap. Words are 4-byte aligned and little-endian. Branches use absolute PCs with no delay slots. Otherwise PC advances by one. With an empty mask BANY falls through, JMP and END still work. Falling off the end is an error.

Every successful instruction counts one step, including END and instructions with an empty mask. The C API accepts `max_steps = 0` for the default. CLI `--max-steps` requires a positive decimal integer and applies across passes. See [budget failures](debugging.md).
