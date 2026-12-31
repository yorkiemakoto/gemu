# V3D 7.1 compute subset

[Documentation](README.md) · [简体中文](v3d-p1.zh-CN.md) · [C++ API](api.md) · [Validation](validation.md)

Run native VideoCore VII compute code from a raw instruction stream or a named kudacc image entry. Start with a bundled kernel, then use [manual binding](#manual-image-binding) for your own parameters. Check the [support matrix](#support-matrix) before porting a new kernel. [GPUEMU-V1](isa.md) has its own loader, decoder and interpreter. The backends share checked memory.

Use the [same-binary Pi 5 comparison](v3d-p2.md) for `pair_add` hardware evidence. The commands below compare with CPU calculations on the host.

## Inputs and commands

After the [Release build](../README.md), run these commands from the repository root. The image contains [four kernels](../examples/v3d/kernels.cu).

```sh
./build-release/gemu v3d run examples/v3d/kernels.v3d --entry pair_add --check add
./build-release/gemu v3d run examples/v3d/kernels.v3d --entry pair_mul --check mul
./build-release/gemu v3d run examples/v3d/kernels.v3d --entry chunk_sum --check sum
./build-release/gemu v3d run examples/v3d/kernels.v3d --entry matrix_bias --check gemm --size 17
./build-release/gemu v3d disasm examples/v3d/kernels.v3d --entry chunk_sum
```

| Entry | Check | Observed result |
| --- | --- | --- |
| `pair_add`, `pair_mul` | `add`, `mul` | 1,003 FP32 values each, 8 groups, 64 waves and 2,099 steps. Bitwise agreement. |
| `chunk_sum` | `sum` | Each invocation sums at most 16 values in order. Repeated dispatch reduces 1,003 → 63 → 4 → 1 in 3,322 steps, with sum 1.9375. |
| `matrix_bias` | `gemm` | 17×7 times 7×5 plus column bias, 85 bitwise matches and 2,250 steps. Also tested with 3 and 4,097 rows. |

Each checked run should print `PASS` and `cpu_match=yes`. Disassembly prints one line per instruction. If an entry cannot be found, verify the exact name against the [source](../examples/v3d/kernels.cu) and check that you selected the right image.

`--entry` selects image mode. Without it the CLI reads raw QPU code. `disasm` only decodes instructions, taking `--entry NAME` for an image or `--hex` for raw text. The CLI accepts files from 1 byte to 64 MiB. V3D launch arguments accept decimal or `0x`-prefixed uint32 values. [Profile and timing options](cli.md#inspect-execution) use decimal settings. All runs accept a positive `--max-steps` budget shared by all passes and `--trace` for [instruction tracing](debugging.md) on stderr.

### Raw instructions

[lanes.bin](../examples/v3d/lanes.bin) contains 11 hand-encoded little-endian uint64 words. [lanes.hex](../examples/v3d/lanes.hex) has the same words, one per line with the most significant digit first. It accepts `#` comments.

```sh
./build-release/gemu v3d disasm examples/v3d/lanes.bin
./build-release/gemu v3d run examples/v3d/lanes.hex --hex --uniform 0x1000 --buffer 0x1000:16 --trace
```

A raw program defaults to one SIMD16 wave. Repeat `--uniform` in consumption order. `--buffer ADDR:WORDS[:FILL]` maps 32-bit words at the given GPU address, zero-filled by default. Manual mappings may total 2²⁴ words. The CLI prints all mapped words after execution. Use `--single` only for single-segment raw programs.

The trace reports the group, wave, uniform cursor, flag A mask, PC, raw word and decoded instruction before each step. The first word `39816184bb03f002` writes EIDX into rf4 and broadcasts the first uniform into rf5. The second computes the byte offset while writing TMUD. The next word submits the address. Memory then contains the lane IDs 0 through 15.

### Manual image binding

`--entry` matches the exact name in KFAT or raw KVD7. Repeat `--arg` in source order for pointer IOVAs or scalar bit patterns. `--size` requests 1–1,048,576 invocations (default 1,003). The program still needs its own `n` argument. This example adds two pairs of 1.0 and 2.0 and writes two `0x40400000` words.

```sh
./build-release/gemu v3d run examples/v3d/kernels.v3d --entry pair_add \
  --size 2 --arg 0x1000 --arg 0x2000 --arg 0x3000 --arg 2 \
  --buffer 0x1000:2:0x3f800000 --buffer 0x2000:2:0x40000000 --buffer 0x3000:2
```

`--check` supplies inputs, launch geometry, arguments, buffers and the CPU comparison. It cannot be combined with `--arg` or `--buffer`. Here `--size` sets input count or matrix rows and the check determines the invocation count. The program comes from the file. Execution errors and mismatches exit 1. [A regression test](../tests/v3d.cpp) retains the name and metadata of `pair_add` and changes only PC 23 from FADD to FMUL. With inputs 3 and 5 the result changes from 8 to 15.

## Support matrix

| Area | Implemented | Boundary |
| --- | --- | --- |
| [Image loading](../src/v3d/image.cpp) | KFAT v1 arch 71 / kind 4, KVD7 v1 with 580- or 584-byte records, GPD3 v6 compute payloads | Both layouts are checked. Ambiguous records fail. No KVD7 shared allocation, spills or row reshaping. |
| Dispatch | Reflected argument ordinals, uniform types 0, 1 and 19, grid-stride cap of 24 X groups | 1–3 dimensions, 1–65,535 groups per axis, 1–256 local invocations. Code must guard tail invocations. |
| [Decode](../src/v3d/decode.cpp) | Up to 65,536 words, dual ADD/MUL, signals, four read addresses and 48 small immediates | Unsupported operations, packing, magic targets and overlapping register writes fail with PC and word. Container and binding checks precede execution. |
| [Waves](../src/v3d/execute.cpp) | 64 registers of 16×32 bits per wave, EIDX, group X/Y in rf3, Z and linear local index in rf2. Both ALUs see old values and predicates. | Groups run sequentially, waves interleave. No physical QPU placement or pixel masks. [Timing](v3d-p4.md) is optional. |
| Integer and FP32 | MOV, add/subtract, min/max, shifts, ROR, bit operations, CLZ, SMUL24, MULTOP + UMUL24, FP32 add/subtract/multiply, min/max, flag-only FCMP, absolute inputs, conversions, reciprocal, rsqrt, exp2 and log2 | Host float and math library. FP32 operands can unpack binary16 `.l` and `.h` for [quantized kernels](v3d-p24.md). Packed output is unsupported. Subnormal values, NaN selection, signed zeros and exact SFU rounding remain unverified. Out-of-range float-to-integer conversions fail. |
| Control | A/B and inverted predicates, PUSHZ/N/C, selected updates, lane 0 and ANY/ALL branches, three delay slots | Relative targets only, MSFIGN none/p across active lanes, no link register or uniform operations in branch delay slots. Carry supported for MIN, SUB, ADD and FCMP. |
| Memory | LDUNIF, LDUNIFRF, UNIFA reads, TMUD, TMUA, TMUAU, LDTMU, TMUWT. Scalar and 2–4 component transfers return in issue order. | Aligned 32-bit GPU addresses, 256 MiB mapped per run. TMUWT drains pending stores. No textures. The optional model tracks cache tags. |
| [Workgroups](v3d-p23.md) | BARRIERID → SYNCB with THRSW, per-round release, private TMU window, 32-bit atomic INC/DEC, ADD, AND and OR with old-value return | One group per supergroup. No arbitrary TSY programs, compare-and-swap, float atomics or device-wide rendezvous. |
| Termination | Multi-segment code marks the last switch with two consecutive THRSWs. The next legal THRSW starts termination. Single-segment code starts at the first THRSW. Both execute two end delay slots. | Missing termination, illegal switches including three consecutive THRSWs and unconsumed TMU data fail. The default step limit is 10,000,000 across passes. |

A taken branch targets `PC + 4 + byte_offset / 8`. BU also consumes a uniform word. On a taken branch the signed byte displacement divided by four is added to the cursor **after** consumption. See Mesa's [branch scheduling](https://github.com/MisaZhu/ewokos.hardwares/blob/515ee781686b59284efb1446d0d04ea14485215a/raspi5/system/libs/v3dcompiler/mesa/src/broadcom/compiler/qpu_schedule.c#L2960-L2985) and [termination checks](https://github.com/MisaZhu/ewokos.hardwares/blob/515ee781686b59284efb1446d0d04ea14485215a/raspi5/system/libs/v3dcompiler/mesa/src/broadcom/compiler/qpu_validate.c#L349-L371). Ordinary THRSW instructions do not end execution. The [C++20 API](../include/gemu/v3d.hpp) accepts custom buffers, streams and launch geometry and returns the last wave's register snapshot. Faults throw `std::runtime_error` and earlier stores remain visible.

## Fixtures and reproduction

The [four original kernels](../examples/v3d/kernels.cu) were compiled with kudacc 0.1.0. The [raw KVD7 image](../examples/v3d/kernels.v3d) is 7,508 bytes with SHA-256 `fe39a8d83c9af81efedf8ea607664246ef9e35a8d382c7c6570529cf5eb1f014`. The matching verify_v3d tool validated all four entries against kmeta with no omissions. The driver, V3D writer, format headers and Mesa decoder sources matched the [revisions recorded in the image notes](v3d.md).

For an optional rebuild, set `KUDACC_BIN` to the absolute directory containing `kudacc`, `kudacc-v3d` and `verify_v3d`. Generated files stay in the build directory.

```sh
mkdir -p build-release/kudacc
(cd build-release/kudacc && \
  "$KUDACC_BIN/kudacc" -keep --target raspi5 -o bundle.kfatbin ../../examples/v3d/kernels.cu && \
  "$KUDACC_BIN/verify_v3d" kernels.v3d kernels.v3d.kmeta)
cmp build-release/kudacc/kernels.v3d examples/v3d/kernels.v3d
./build-release/gemu v3d run build-release/kudacc/bundle.kfatbin --entry chunk_sum --check sum
```

CLI inputs are periodic, signed and exactly representable in binary. The independent CPU reference compares every output and sums inputs in order using double precision. A passing result covers these inputs without assuming associativity for arbitrary floating-point reductions.

### Existing EwokOS images

The repository excludes external images. See [validation](validation.md) for file identities, `OPS55` and `OPS39` and the optional test builds. Once the variables are set, run individual entries as follows.

```sh
./build-release/gemu v3d run "$OPS55" --entry vec_add --check add --size 4097
./build-release/gemu v3d run "$OPS55" --entry vec_mul --check mul --size 16384
./build-release/gemu v3d run "$OPS55" --entry argmax_f32_parts --check argmax --size 4097
```

- The 55-kernel image has results for 13 entries including the two P2.3 probes. At size 4,097, vec_add, vec_mul, scale_f32, gemv, gemm and argmax_f32_parts match bit for bit using add, mul, scale, gemv, gemm and argmax respectively. GEMV uses seven columns and bias. Argmax checks values and indices for 1,024 partitions before the global reduction.
- The checks for silu, silu_mul, sigmoid_mul, gelu and gelu_mul have the same names as their entries. The reference uses double precision and converts to FP32. Across 4,097 inputs the largest absolute error was 1.90735e−6 against a limit of 1e−5. Numerical behavior remains unverified for the other 42 kernels.
- The 39-kernel image also passed vec_add and vec_mul. Both images cover 1, 4, 17, 128, 4,097 and 16,384 inputs, including scalar, vec4 and grid-stride loops. The raw 55-kernel KVD7 was also tested with vector addition and multiplication at 16,384 inputs.
- **Historical decode comparison.** A separate tool ran Mesa's `v3d_qpu_disasm` (ver=71, rev=10) on the 11 + 2 external entries, four bundled entries and lanes.bin. After normalizing whitespace, immediate number bases and relative uniform text, all 1,264 words matched. GEMU builds and runs without Mesa.
- **Historical board evidence.** The [EwokOS Pi 5 record](https://github.com/MisaZhu/ewokos/blob/9bd32e040022ccb0486e72a5c1f2197b23119d6f/docs/benchmark/raspi5-kuda-step-by-step.zh.md) summarizes passing runs. The host [offset test](../tests/v3d.cpp) reproduces the [board inputs](https://github.com/MisaZhu/ewokos.hardwares/blob/515ee781686b59284efb1446d0d04ea14485215a/raspi5/system/libs/kuda/test/vec_add.c#L36-L82) with 1,027 elements, byte offsets 0 and 4 and 5×256 requested invocations. The image determines group size. CPU results match bit for bit and guard words remain intact. There is no per-element board dump for the same binary and inputs, so direct hardware comparison is still pending.

### Native probe regressions

Both 55-kernel commands now succeed. `fence_probe` reaches the workgroup barrier at PC 24, `0x38203192bb03f00e`. At PC 25, `atomic_hist` issues `0x3828318d3803f011` with configuration `0xffffffc7` and no TMUD, an atomic increment. See the [same-code Pi 5 comparison](v3d-p23.md).

```sh
./build-release/gemu v3d run "$OPS55" --entry fence_probe --size 1 \
  --arg 0x1000 --arg 0x2000 --arg 0x3000 --arg 1 \
  --buffer 0x1000:16 --buffer 0x2000:16 --buffer 0x3000:16
./build-release/gemu v3d run "$OPS55" --entry atomic_hist --size 1 \
  --arg 0x1000 --arg 0x2000 --arg 1 --buffer 0x1000:16 --buffer 0x2000:256
```

## References and limits of the evidence

- The original investigation pinned [videocore7-exps](https://github.com/tonytsangzen/videocore7-exps/tree/7e09b34b2e348d53727f9db55b7a6b8c1d84d64d) at `7e09b34b`. Its review of license filenames and the assembler, simulator and kernel texts found no explicit grant covering that project's own code. It used public descriptions and observable behavior only. No code, generated arrays or test data from that project were copied or distributed.
- Its [qpuasm](https://github.com/tonytsangzen/videocore7-exps/blob/7e09b34b2e348d53727f9db55b7a6b8c1d84d64d/compiler/qpuasm.c) illustrates dual slots, signals, immediates and branches. The [simulator](https://github.com/tonytsangzen/videocore7-exps/blob/7e09b34b2e348d53727f9db55b7a6b8c1d84d64d/simulator/qpu_sim.c) shows experimental FIFO and predicate handling. The [fill test](https://github.com/tonytsangzen/videocore7-exps/blob/7e09b34b2e348d53727f9db55b7a6b8c1d84d64d/simulator/test_qpu_fill.c) covers a full 640×480 screen, a 17×13 tail and a 1×1 boundary. The [slice test](https://github.com/tonytsangzen/videocore7-exps/blob/7e09b34b2e348d53727f9db55b7a6b8c1d84d64d/simulator/hw_slice_test.c) compares 12 assembled slices with a single slice on the host. These examples belong to the reference project. GEMU uses independent compute kernels for numerical validation.
- The [kernel notes](https://github.com/tonytsangzen/videocore7-exps/blob/7e09b34b2e348d53727f9db55b7a6b8c1d84d64d/skills/kernel-writing/SKILL.md) and [fill termination sequence](https://github.com/tonytsangzen/videocore7-exps/blob/7e09b34b2e348d53727f9db55b7a6b8c1d84d64d/g2d/kernels/argb_fill.qpu) distinguish ordinary switches, the final-switch marker and thread end. Those experiments involve real CSDDONE and cross-dispatch behavior. The standalone interpreter models functional control flow and makes no prediction about hardware completion interrupts.
- Encoding and generation differences were checked against [Mesa 7.1 packing and unpacking](https://github.com/MisaZhu/ewokos.hardwares/blob/515ee781686b59284efb1446d0d04ea14485215a/raspi5/system/libs/v3dcompiler/mesa/src/broadcom/qpu/qpu_pack.c), [compute entry and TMU lowering](https://github.com/MisaZhu/ewokos.hardwares/blob/515ee781686b59284efb1446d0d04ea14485215a/raspi5/system/libs/v3dcompiler/mesa/src/broadcom/compiler/nir_to_vir.c), [the upstream 7.1 unpack fix](https://chromium.googlesource.com/external/gitlab.freedesktop.org/mesa/mesa/%2B/78425bb3d03e90842154a5dfd4d3ed234fe55840) and the [EwokOS loader](v3d.md). Pi 3 VC4 and Pi 4 V3D 4.2 encodings are outside this scope.
