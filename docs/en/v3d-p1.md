# V3D 7.1 compute subset

[Documentation](../README.md) · [简体中文](../v3d-p1.md) · [C++ API](api.md) · [Validation](../validation.md)

P1 interprets native VideoCore VII QPU words. Start with the [Release build](../../README.md) and the [four included kernels](../../examples/v3d/kernels.cu). The CLI reads files of 1 byte to 64 MiB. Numeric V3D arguments accept decimal or `0x`-prefixed uint32 values.

## Check an image

```sh
./build-release/gpuemu v3d run examples/v3d/kernels.v3d --entry pair_add --check add
./build-release/gpuemu v3d run examples/v3d/kernels.v3d --entry pair_mul --check mul
./build-release/gpuemu v3d run examples/v3d/kernels.v3d --entry chunk_sum --check sum
./build-release/gpuemu v3d run examples/v3d/kernels.v3d --entry matrix_bias --check gemm --size 17
./build-release/gpuemu v3d disasm examples/v3d/kernels.v3d --entry chunk_sum
```

| Entry | Check | Expected result |
| --- | --- | --- |
| `pair_add`, `pair_mul` | `add`, `mul` | 1,003 FP32 values each, 8 groups, 64 waves and 2,099 steps |
| `chunk_sum` | `sum` | 1,003 → 63 → 4 → 1 values, 3,322 steps, sum 1.9375 |
| `matrix_bias` | `gemm` | 17×7 times 7×5 plus column bias, 85 values, 2,250 steps |

`--entry` selects an exact name in KFAT or KVD7. `--check` supplies inputs, launch geometry, arguments, buffers and an independent CPU comparison. The kernel comes from the image. [A regression test](../../tests/v3d.cpp) changes only PC 23 of `pair_add` from FADD to FMUL. With arguments 3 and 5 the result changes from 8 to 15.

`--size` is 1–1,048,576 (default 1,003). With checks it sets input count or matrix rows. The check computes the invocation count. All runs accept `--trace` and a positive `--max-steps` (default 10,000,000 across all passes). `disasm` reads raw binary by default. Use `--entry NAME` for an image or `--hex` for raw text.

## Supply your own arguments

Omit `--check`. Repeat `--arg` in source order, using GPU byte addresses for pointers and bit patterns for scalars. Here `--size 2` requests two invocations and the last argument passes `n = 2` to the kernel. Each output word at `0x3000` should be `0x40400000` (3.0).

```sh
./build-release/gpuemu v3d run examples/v3d/kernels.v3d --entry pair_add \
  --size 2 --arg 0x1000 --arg 0x2000 --arg 0x3000 --arg 2 \
  --buffer 0x1000:2:0x3f800000 --buffer 0x2000:2:0x40000000 --buffer 0x3000:2
```

The `--buffer ADDR:WORDS[:FILL]` option maps writable 32-bit words, zero-filled by default. Manual mappings may total 2²⁴ words. After execution the CLI prints each buffer and `OK`. Combining `--check` with `--arg` or `--buffer` is an error.

## Run raw words

Without `--entry`, the CLI runs one SIMD16 wave. [lanes.bin](../../examples/v3d/lanes.bin) contains 11 little-endian words. [lanes.hex](../../examples/v3d/lanes.hex) has one 16-digit word per line, most significant digit first, with optional `#` comments. Repeat `--uniform` in consumption order. Use `--single` only for single-segment raw programs. See the [annotated trace](debugging.md).

```sh
./build-release/gpuemu v3d disasm examples/v3d/lanes.bin
./build-release/gpuemu v3d run examples/v3d/lanes.hex --hex --uniform 0x1000 --buffer 0x1000:16 --trace
```

## Support matrix

| Area | Implemented | Boundary |
| --- | --- | --- |
| [Image loading](../../src/v3d/image.cpp) | KFAT v1 arch 71 / kind 4, KVD7 v1 with 580- or 584-byte records, GPD3 v6 compute payloads | Both layouts are checked. Ambiguous records fail. No shared memory, spills or row reshaping at launch. |
| Dispatch | Reflected argument ordinals, uniform types 0, 1 and 19, grid-stride cap of 24 groups | 1D only, 1–65,535 groups, local size 16–256 in multiples of 16. Code must guard tail invocations. |
| [Decode](../../src/v3d/decode.cpp) | Up to 65,536 words, dual ADD/MUL, signals, four read addresses and 48 small immediates | Unsupported fields, magic targets and overlapping register writes fail before execution. |
| [Waves](../../src/v3d/execute.cpp) | 64 vector registers, EIDX, group X in rf3, local index in high bits of rf2. Both ALUs see old values and predicates. | Groups and waves run sequentially. No hardware scheduling, pixel masks or timing. |
| Integer and FP32 | MOV, add/subtract, min/max, shifts, ROR, bit operations, CLZ, SMUL24, MULTOP + UMUL24, FP32 add/subtract/multiply, min/max, flag-only FCMP, absolute inputs, conversions, reciprocal, rsqrt, exp2 and log2 | Host float and math library. No packed half inputs or outputs. Special values and hardware rounding remain unverified. Out-of-range float-to-integer conversions fail. |
| Control | A/B and inverted predicates, PUSHZ/N/C, selected updates, lane 0 and ANY/ALL branches, three delay slots | Relative targets only, MSFIGN none/p, no uniform operations in branch delay slots. Carry supported for MIN, SUB, ADD and FCMP. |
| Memory | LDUNIF, LDUNIFRF, UNIFA reads, TMUD, TMUA, TMUAU, LDTMU, TMUWT. Scalar and 2–4 component transfers. | Aligned 32-bit GPU addresses, 256 MiB mapped per run. Immediate store visibility. No textures, atomics, cache model or workgroup barriers. |
| Termination | Multi-segment code marks the last switch with two consecutive THRSWs. The next legal THRSW starts termination. Single-segment code starts at the first THRSW. Both execute two end delay slots. | Missing termination, illegal switches and unconsumed TMU data fail. |

A taken branch targets `PC + 4 + byte_offset / 8`. BU also consumes a uniform word. If taken, the signed byte displacement divided by four is added to the cursor **after** consumption.

## Rebuild the fixture (optional)

Set `KUDACC_BIN` to the absolute directory containing compatible `kudacc`, `kudacc-v3d` and `verify_v3d` tools. The checked-in [KVD7 image](../../examples/v3d/kernels.v3d) is 7,508 bytes. The matching toolchain validates all four entries and produces an identical image.

```sh
mkdir -p build-release/kudacc
(cd build-release/kudacc && \
  "$KUDACC_BIN/kudacc" -keep --target raspi5 -o bundle.kfatbin ../../examples/v3d/kernels.cu && \
  "$KUDACC_BIN/verify_v3d" kernels.v3d kernels.v3d.kmeta)
cmp build-release/kudacc/kernels.v3d examples/v3d/kernels.v3d
./build-release/gpuemu v3d run build-release/kudacc/bundle.kfatbin --entry chunk_sum --check sum
```

## Known unsupported cases

With [the 55-entry EwokOS image](../validation.md) set as `OPS55`, run these separately. Both should exit 1. `fence_probe` fails at PC 24 on the barrier instruction. `atomic_hist` fails at PC 25 on TMU configuration `0xffffffc7`.

```sh
./build-release/gpuemu v3d run "$OPS55" --entry fence_probe --size 1 \
  --arg 0x1000 --arg 0x2000 --arg 0x3000 --arg 1 \
  --buffer 0x1000:16 --buffer 0x2000:16 --buffer 0x3000:16
./build-release/gpuemu v3d run "$OPS55" --entry atomic_hist --size 1 \
  --arg 0x1000 --arg 0x2000 --arg 1 --buffer 0x1000:16 --buffer 0x2000:256
```

[Historical format research](../v3d.md) and [source comparisons](../v3d-p1.md) are available in Chinese. No same-binary hardware comparison has been completed.
