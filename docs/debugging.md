# Trace an instruction and diagnose a failure

[Documentation](README.md) · [简体中文](debugging.zh-CN.md) · [PTX and AMDGPU](compute.md#instruction-coverage) · [V3D](v3d-p1.md)

Run from the repository root after the [Release build](../README.md). CLI errors go to stderr and return exit code 1. A `diff` mismatch returns 2. Use `--trace` with an explicit `--backend`, `v3d run`, `replay` or `diff`. For the original V1 command, use the pass, group, PC and lane in the diagnostic.

| Symptom | First check |
| --- | --- |
| A kernel works on one backend only | [Check the file, reference and final lane](#trace-the-last-store) |
| Exit 1 with a lane and address | [Compare the last active address with the mapping](#reproduce-an-out-of-bounds-write) |
| Exit 1 with a limit or CPU mismatch | [Check the budget and reference mode](#distinguish-budget-exhaustion-from-a-wrong-result) |
| Exit 2 from `diff` | [Locate the last GEMU writer](#captured-dispatches), then check the kernel's ordering rules |
| Guest completed stores but did not wake | [Check IRQ masking, acknowledgement and wait state](../ports/qemu/README.md#combined-run-and-irq-timeouts) |

## Trace the last store

Run the [same kernel](compute.md#select-a-target) on three targets. The summaries go to stdout. Save stderr separately for each run and inspect its last store.

```sh
g=./build-release/gemu
d=examples/compute
"$g" run "$d/shared.ptx" --backend ptx \
  --entry pair_add --local 128 --check fadd --trace 2>build-release/ptx.trace
"$g" run "$d/shared-gfx900.elf" --backend gfx900 \
  --entry pair_add --local 128 --check fadd --trace 2>build-release/gcn.trace
"$g" run "$d/shared-gfx1030.elf" --backend gfx1030 \
  --entry pair_add --local 128 --check fadd --trace 2>build-release/rdna.trace
for target in ptx gcn rdna; do
  grep ' store address=' "build-release/$target.trace" | tail -1
done
```

```text
group=7 wave=3 pc=20 lane=10 store address=0x118000fa8 value=0xc0400000
group=7 wave=1 pc=31 lane=42 store address=0x118000fa8 value=0xc0400000
group=7 wave=3 pc=34 lane=10 store address=0x118000fa8 value=0xc0400000
```

The last three lines identify output 1,002 at `0x118000000 + 4 × 1002`. All three store `0xc0400000` (FP32 −3). [The wave widths](architecture.md#the-last-64-threads) explain the different lanes. Compare the output index and bits first. PCs are local to each compiled program.

| Diagnostic | What to check |
| --- | --- |
| `AMDGPU: ELF target mismatch` | Match `shared-gfx900.elf` to `gfx900` and `shared-gfx1030.elf` to `gfx1030`. Renaming the file leaves its target unchanged. |
| `reference mismatch index=0` | For FP32 `pair_add` use `--check fadd` with `run --backend`. The same spelling `--check add` selects integers here and FP32 with `v3d run`. |
| `step limit reached` | Inspect the reported group, wave and PC. The dispatch shares one budget across all waves. |
| `unsupported opcode` or `unsupported instruction` | Check [instruction coverage](compute.md#instruction-coverage). The loader can reject an instruction on a path the inputs would skip. |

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

Start with a known-good capture. The [independent verifier](../examples/p2/verify.py) also changes a single expected bit in a temporary copy. Use Python 3.8+ for that step. Choose an unused dump path.

```sh
./build-release/gemu diff examples/p2/pi.gemutrace --dump build-release/out.bin \
  --trace 2>build-release/writers.log
grep 'store address=0x40004f94' build-release/writers.log
python3 examples/p2/verify.py ./build-release/gemu
```

The original passes. In the deliberate mismatch, `bo=2 index=997` means word 997 of the third buffer. Its relocated address is `0x40004000 + 4 × 997 = 0x40004f94`. Match that store in the trace with `group=7 wave=6 lane=5 pc=25`. The [V3D output mask](gemu.svg) shows lanes 0–10 writing indices 992–1,002 in this wave. The verifier should finish with `negative_exit=2 replay_unchanged=yes original_unchanged=yes`. The [capture guide](v3d-p2.md#replay-without-a-board) shows the full diagnostic.

For your own failure, start with the reported BO and index. Inspect the relocated base, reconstructed CFG and expanded uniforms at the top of the log. If GEMU never wrote that word, check the launch extent, guard region and predicate before looking at arithmetic. The trace identifies the emulator writer only.

## Trace a workgroup

`gemu replay examples/p23/exchange.gemutrace --trace` reports `barrier-wait` and `barrier-release` with the round and issuing SYNCB PC. `tmuwt` waits for stores in this wave only. `atomic-old` and the following `store` show the values before and after an atomic operation. `group` is X-fastest and `wave` is group-relative. See [workgroup verification](v3d-p23.md) for unordered returns.

### When two valid runs differ

Run these separately. The first command exits 2 at `bo=1 index=1`. The second accepts both streams of old values as legal permutations and checks final counters and guards. Apply that rule only to the unordered ticket fields.

```sh
./build-release/gemu diff examples/p23/tickets.gemutrace
python3 -B examples/p23/verify.py --gemu ./build-release/gemu examples/p23/tickets.gemutrace
```
