# Trace an instruction and diagnose a failure

[Documentation](README.md) · [简体中文](debugging.zh-CN.md) · [Support matrix](v3d-p1.md)

Run from the repository root after the [Release build](../README.md). CLI errors go to stderr and return exit code 1. A `diff` mismatch returns 2. V3D runs and capture replay support `--trace`. For V1, use the pass, group, PC and lane in the diagnostic.

## Follow a store

[lanes.bin](../examples/v3d/lanes.bin) and [lanes.hex](../examples/v3d/lanes.hex) encode the same 11 words. Disassembly shows static code. The trace shows instructions in execution order, before their effects.

```sh
./build-release/gemu v3d disasm examples/v3d/lanes.bin
./build-release/gemu v3d run examples/v3d/lanes.hex --hex \
  --uniform 0x1000 --buffer 0x1000:16 --trace 2>build-release/lanes.trace
head -n 3 build-release/lanes.trace
```

```text
group=0 wave=0 u=0 A=0x0 pc=0 word=0x39816184bb03f002 eidx rf4 ; nop ; ldunifrf.rf5
group=0 wave=0 u=1 A=0x0 pc=1 word=0x39e022c67c103102 shl rf6, rf4, 0x2 ; mov tmud, rf4
group=0 wave=0 u=1 A=0x0 pc=2 word=0x3800318c3803f146 add tmua, rf5, rf6 ; nop
```

`group` and `wave` are zero-based. `u` is the next uniform index. `A` is the 16-lane predicate mask for flag A. Match `pc` and `word` against the disassembly. The first word writes lane IDs to rf4 and broadcasts the uniform to rf5. PC 1 multiplies each ID by four for the byte offset and queues the ID as store data. PC 2 submits the address. Stdout shows 16 words from `0x0` through `0xf` and `steps=11`.

## Reproduce an out-of-bounds write

This command intentionally fails.

```sh
./build-release/gemu v3d run examples/v3d/lanes.bin --uniform 0x1000 --buffer 0x1000:15
```

```text
gemu: group=0 wave=0 pc=2 word=0x3800318c3803f146: TMU lane=15 out of bounds address=0x103c bytes=4 base=0x103c
```

The last lane writes at `0x1000 + 15 × 4`. A 15-word mapping ends just before that address. Restore `--buffer 0x1000:16`. Previous stores may remain after a runtime fault. Reset borrowed memory before retrying through the library.

## Distinguish budget exhaustion from a wrong result

Run these separately. Each should exit 1.

```sh
./build-release/gemu run examples/vector_add --size 17 --max-steps 6
./build-release/gemu v3d run examples/v3d/kernels.v3d --entry chunk_sum --check sum --max-steps 3
./build-release/gemu v3d run examples/v3d/kernels.v3d --entry pair_add --check mul
```

| Symptom | Interpretation and next check |
| --- | --- |
| `pass=1 group=1 pc=0` | Six instructions completed the first V1 group. The second group needs six more. Retry with `--max-steps 12`. |
| `wave=0 pc=3`, `step limit reached` | The next QPU word exceeded the remaining budget. Inspect a short trace for loops before increasing it. The default reduction needs 3,322 steps. |
| `CPU mismatch index=0` | The addition kernel ran with a multiplication reference. Use `--check add` and verify argument order. |
| `kernel not found` or `invalid KVD7 records` | Check the exact case-sensitive entry and image version. Without `--entry` the CLI interprets input as raw code. |
| `uniform stream exhausted` | Check repeated `--uniform` words and branch consumption. For images, inspect bound arguments and metadata. |
| `unsupported` or `missing thread end` | Check the ISA generation, PC, raw word and THRSW sequence. `--single` is for single-segment raw programs only. |

For a report, include the exact command, input identity, first failing PC and a short trace. See [contributing](../CONTRIBUTING.md).

## Captured dispatches

`gemu diff FILE.gemutrace --trace` prints relocation, reconstructed CFG, instructions and memory events. A difference reports the first mismatched output word and its last GEMU writer. See the [Pi 5 example](v3d-p2.md).

## Trace a workgroup

`gemu replay examples/p23/exchange.gemutrace --trace` reports `barrier-wait` and `barrier-release` with the round and issuing SYNCB PC. `tmuwt` waits for stores in this wave only. `atomic-old` and the following `store` show the values before and after an atomic operation. `group` is X-fastest and `wave` is group-relative. See [P2.3 verification](v3d-p23.md) for unordered returns.
