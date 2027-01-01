# Run a kernel on several GPU architectures

[Documentation](README.md) · [简体中文](compute.zh-CN.md) · [CLI](cli.md) · [C++20 header](../include/gemu/backend.hpp)

GEMU runs the supplied program on the host CPU. Select a target explicitly. The same launch interface accepts V1 words, a V3D image, NVIDIA PTX text or an AMDGPU relocatable object. The PTX and AMDGPU paths support a **one-dimensional compute subset**. They need no driver, SDK or physical GPU.

[Select a target](#select-a-target) · [Bind inputs](#checked-and-manual-launches) · [Instruction coverage](#instruction-coverage) · [Serial costs](#estimate-serial-costs) · [Rebuild](#reproduce)

## One source, four targets

After the [default build](../README.md#quickstart), run from the repository root.

```sh
./build-release/gemu backends
./build-release/tests/compute_crosscheck examples
```

```text
PASS v3d entries=4 dispatches=97 outputs=18622 guards_per_dispatch=21 bitwise=yes
PASS ptx entries=4 dispatches=97 outputs=18622 guards_per_dispatch=21 bitwise=yes
PASS gfx900 entries=4 dispatches=97 outputs=18622 guards_per_dispatch=21 bitwise=yes
PASS gfx1030 entries=4 dispatches=97 outputs=18622 guards_per_dispatch=21 bitwise=yes
```

[One source file](../examples/v3d/kernels.cu) supplies vector addition, vector multiplication, a 16-element chunk reduction and matrix multiplication with bias. [The C++ example](../examples/compute/crosscheck.cpp) launches each compiled image with the same data, byte addresses and 128-thread groups. It checks every FP32 word against a separate double-precision calculation, both guard regions and transfer counts. Inputs are multiples of 1/8 and the intermediate results fit exactly in FP32. Every reduction pass consumes the previous **device readback**.

These are host checks of different compilations. The [Pi 5 capture](v3d-p2.md) is separate evidence for V3D. No NVIDIA or AMD hardware measurements are included.

## Select a target

| `--backend` | CLI file | Lanes | Address bits | Execution |
| --- | --- | ---: | ---: | --- |
| `v1` | [GPUEMU-V1 text](isa.md) | 16 | 64 | One dispatch, three slots, no entry name |
| `v3d` | [KFAT or KVD7](v3d-p1.md) | 16 | 32 | Existing QPU binder and scheduler |
| `ptx` | [PTX text](../examples/compute/shared.ptx) | 32 | 64 | Per-thread PCs and predicated warp issue |
| `gfx900` | [Vega ELF](../examples/compute/shared-gfx900.elf) | 64 | 64 | GCN wave64, separate scalar and vector state |
| `gfx1030` | [RDNA 2 ELF](../examples/compute/shared-gfx1030.elf) | 32 | 64 | RDNA wave32, generation-specific opcodes |

```sh
g=./build-release/gemu
d=examples/compute
"$g" run "$d/shared.ptx" --backend ptx \
  --entry pair_add --local 128 --check fadd
"$g" run "$d/shared-gfx900.elf" --backend gfx900 \
  --entry pair_add --local 128 --check fadd
"$g" run "$d/shared-gfx1030.elf" --backend gfx1030 \
  --entry pair_add --local 128 --check fadd
"$g" run examples/v3d/kernels.v3d --backend v3d \
  --entry pair_add --local 128 --check fadd
"$g" run examples/vector_add --backend v1 --check add
```

The first four commands produce `checksum=2171265482752` for 1,003 FP32 results. For a closer look, [trace output 1,002](debugging.md#trace-the-last-store) and [compare the wave boundaries](architecture.md#the-last-64-threads). V1 uses integer inputs.

`gemu backends --json` exposes formats, widths, entry requirements and availability of the serial cost model. The V1 format there describes the bytes accepted by the library. Without `--backend`, `gemu run FILE` retains the original V1 file check and repeated reductions. Use `gemu v3d` for raw QPU code, multidimensional launches and V3D-specific features.

## Checked and manual launches

The second set of inputs, [kernels.ptx](../examples/compute/kernels.ptx), [gfx900.elf](../examples/compute/gfx900.elf) and [gfx1030.elf](../examples/compute/gfx1030.elf), shares the following ten entries. Each uses 64-thread groups. `--check` selects the input layout and CPU calculation. The entry name selects the program independently. Changing an ADD to MUL changes the result even if the filename and entry stay the same.

| Entry | `--check` | Result at index `i` |
| --- | --- | --- |
| `pair_add`, `pair_mul` | `fadd`, `fmul` | FP32 sum or product |
| `saxpy` | `saxpy` | Fused `alpha * A[i] + B[i]` with a fifth parameter, FP32 `1.5` |
| `dot4` | `dot4` | Dot product of the four corresponding elements starting at `4*i` |
| `pair_uadd`, `pair_umul`, `pair_sub`, `pair_xor` | `add`, `mul`, `sub`, `xor` | Integer result modulo 2³² |
| `choose` | `choose` | A at even indices, B at odd indices |
| `accumulate` | `accumulate` | Starting at zero, apply `s = s * B[i] + A[i]` modulo 2³² for `1 + (B[i] & 15)` iterations |

For these ten entries, a checked launch binds read-only A and B, write-only C and the length N in that order. The V1 adapter omits N. `--size` counts outputs. `dot4` consumes 4N words per input. Every checked launch compares all N outputs, requires N stores and checks 8 leading and 13 trailing guard words. A successful check prints `PASS`. Use `--trace` for issue masks, PCs and memory operations on stderr. PTX PCs index instructions from zero. AMD PCs count 32-bit words from the entry.

```sh
./build-release/gemu run examples/compute/gfx1030.elf \
  --backend gfx1030 --entry accumulate --check accumulate --size 17 --trace
```

For manual launches pass one `--arg` per scalar or GPU byte address. A `--buffer ADDR:WORDS[:FILL]` maps read-write 32-bit words, filled with zero by default. Numbers accept decimal and `0x` hexadecimal. The launch size chooses the group count. The program reads its own length parameter. Here five requested threads cause a full group to run, but only three write.

```sh
./build-release/gemu run examples/compute/kernels.ptx \
  --backend ptx --entry pair_uadd --size 5 \
  --arg 0x1000 --arg 0x2000 --arg 0x3000 --arg 3 \
  --buffer 0x1000:3:17 --buffer 0x2000:3:25 --buffer 0x3000:5:7 \
  --dump build-release/words.bin --json
od -An -tu4 -j24 build-release/words.bin
```

The last five words are `42 42 42 7 7`. `--dump` requires a new path. It saves all manual buffers in binding order, or only C without guards in checked mode. Manual success means execution completed (`OK`, JSON `cpu_match: null`). The CLI allows 1–4,194,304 invocations and up to 256 manual mappings totaling 16,777,216 words. The global instruction budget defaults to 10,000,000.

## Library contract

Include [`<gemu/backend.hpp>`](../include/gemu/backend.hpp) and link [`gemu::gemu`](api.md). `backend(name)` returns capabilities. `run(dispatch, buffers)` borrows the image, scalar values, 32-bit word spans and optional controls until the synchronous call returns. Try the [minimal C++20 client](api.md#dispatch-a-compiled-kernel) or inspect [the complete cross-check](../examples/compute/crosscheck.cpp).

- Provide a nonempty image up to 64 MiB (4 MiB for PTX), a nonzero invocation count and a nonzero step limit. The library takes V1 words as little-endian bytes. Pass an exact entry name for every other target.
- Map nonzero, word-aligned, nonoverlapping GPU addresses. `Access` controls reads and writes. The total mapped budget is 256 MiB. Pointers are numeric GPU addresses. FP32 scalars use their low 32 bits. A dispatch accepts up to 256 arguments.
- With `local_size=0` the entry determines the group size. PTX honors `.reqntid`, otherwise uses 32 capped by `.maxntid`. AMD uses the required size or the metadata maximum. Supply the compiled group size explicitly when the code assumes it. Both new paths issue full groups, with a partial final warp or wave only if the **group size** requires it.
- Invalid inputs, unimplemented operations or runtime faults throw `std::runtime_error`. A failed launch retains previously committed stores. No backend substitutes a CPU reference. Trace and model controls are optional. The C11 interfaces retain their existing targets.

## Instruction coverage

**NVIDIA PTX**. The [parser and interpreter](../src/compute/ptx.cpp) accept a restricted grammar from PTX 7.0–7.8 and 8.0–8.8 with 64-bit addressing and targets `sm_70`, `sm_72`, `sm_75`, `sm_80`, `sm_86`, `sm_87`, `sm_89` and `sm_90`, subject to version checks. The bundled programs use PTX 7.0 for `sm_80` and PTX 7.4 for `sm_87`. All entries are checked before execution. The scheduler issues the lowest live PC, applies predicates per lane, and retires lanes on `ret` or `exit`.

- Scalar parameters, register banks, x-axis thread and block indices, lane IDs, guarded branches, selection and integer comparisons. Selected 32/64-bit moves, conversions, low and widening multiplies, shifts, bitwise operations, addition, subtraction, min/max, division and remainder. Division by zero and signed division overflow fault.
- FP32 addition, subtraction, multiplication and fused multiply-add. Register-based global loads and stores of one, two or four 32-bit words with optional immediate offsets. Vector transfers require natural alignment. PTX is a virtual instruction set. The loader does not accept SASS, CUDA fatbins or Jetson `.cubin` files. See the [NVIDIA PTX ISA](https://docs.nvidia.com/cuda/parallel-thread-execution/index.html).

**AMD GCN and RDNA 2**. The [loader](../src/compute/amd_image.cpp) accepts little-endian AMDHSA v6 **relocatable** ELF64 with MessagePack metadata 1.2. It checks the target, symbols, descriptor relocation, wave size, register counts and argument offsets. Only the selected function's words are [decoded](../src/compute/amd_decode.cpp), including untaken paths. Code relocations, linked HSACO, LDS, scratch and spills are unsupported. See [LLVM AMDGPU usage](https://llvm.org/docs/AMDGPUUsage.html) and [AMD's ISA references](https://gpuopen.com/amd-gpu-architecture-programming-documentation/).

- The [wave interpreter](../src/compute/amd.cpp) tracks SGPRs, VGPRs, EXEC, VCC and SCC. It supports selected scalar branches, mask operations, immediate-offset kernarg loads, integer ALU and comparisons, carry chains, FP32 ALU and conversions, and global loads and stores of one or four words. The dispatch packet exposes only `grid_size_x`. A scalar global dword load reads one word per wave. Unsupported hidden arguments stay undefined. Loads complete synchronously. Wait and clause instructions count as steps.
- FP32 uses the host's default floating-point environment. Reciprocal uses host division. Special values, GPU rounding modes, denormals and hardware approximation errors have no conformance claim. Neither vendor path implements cross-lane shuffles, inter-thread barriers, shared memory, atomics, graphics or driver/MMIO integration.

## Estimate serial costs

```sh
./build-release/gemu run examples/compute/gfx900.elf \
  --backend gfx900 --entry pair_add --check fadd --model --json
```

`serial-v1` is opt-in for PTX and AMDGPU. `model_cycles` sums steps × issue, branches × branch, nonempty global load and store packets × their costs, and sectors × sector. A predicated branch counts once per issue. A sector is one distinct aligned block touched by one memory instruction in one warp or wave. Word counts exclude parameter and grid size loads. A scalar AMD global load counts once per wave and its trace shows `scope=scalar`.

This table uses `pair_add` from `kernels.ptx`, `gfx900.elf` and `gfx1030.elf` with **64 threads per group**. The [quickstart](../README.md#quickstart) uses the separate `shared.ptx` program with **128 threads per group**. Its 704 PTX steps and the 608 below both produce the same 1,003 sums. Compare costs using the same compiled file, entry and launch shape.

| Default, N = 1,003 | Steps | Branches | Load / store packets | 32-byte sectors | Modeled cycles |
| --- | ---: | ---: | ---: | ---: | ---: |
| PTX | 608 | 32 | 64 / 32 | 378 | 1,658 |
| gfx900 | 416 | 16 | 32 / 16 | 378 | 1,130 |
| gfx1030 | 768 | 32 | 64 / 32 | 378 | 1,818 |

Override individual assumptions with `--cost KEY=N`. Defaults are `issue=1`, `branch=1`, `load=8`, `store=4`, `sector=1` and `sector_bytes=32`. The issue cost must be positive. Sector bytes must be a power of two from 4 through 4,096.

**Do not rank GPUs by this table.** It measures a chosen serial execution rule at different instruction levels. It has no overlap, caches, occupancy, bandwidth or hardware calibration. The [V3D model](v3d-p4.md) and [Pi measurements](v3d-p42.md) remain separate.

## Reproduce

```sh
ctest --test-dir build-release -R '^(compute\.|cli\.compute$)' --output-on-failure
```

[Library tests](../tests/compute.cpp) cover 19 sizes for each of the ten 64-thread kernels, 64-bit address carry, guards, permission faults, budget exhaustion, inactive waves and instrumented reruns. [CLI tests](../tests/compute.py) recompute output bytes and cost counts independently, mutate instructions and reject malformed inputs. Python 3.8+ enables the CLI test.

[rotate4](../examples/compute/packed.cu) exercises four-word transfers. Its [PTX](../examples/compute/packed.ptx), [GCN](../examples/compute/packed-gfx900.elf) and [RDNA 2](../examples/compute/packed-gfx1030.elf) builds rotate each group of four floats and apply an optional scale. One or two groups of 128 threads step through up to 1,003 records. The tests check lane tails, addresses crossing a 4 GiB boundary and a scale pointer whose low 32 bits are zero.

Regeneration requires LLVM with the NVPTX and AMDGPU targets. The nine [fixture hashes](../examples/compute/SHA256SUMS) were produced with Homebrew LLVM and Clang 23.1.6. [The generator](../examples/compute/generate.py) emits common LLVM IR and invokes `llc -O2`. For the original [V3D examples](v3d-p1.md#fixtures-and-reproduction), Clang uses [compile-time declarations](../examples/compute/clang_target.h) and `-O2 -fno-unroll-loops -ffreestanding`. It normalizes PTX whitespace. The AMD compilation fixes the group size at 128. Other releases can change code generation.

```sh
python3 -B examples/compute/generate.py --verify
python3 -B examples/compute/generate.py --output build-release/regenerated
```

Put matching tools on `PATH` or provide `--llc` and `--clang`. Verification compares bytes in a temporary directory. The output command requires a new directory and keeps both IR inputs and all nine programs.

## Check EwokOS KUDA sources

With a local [ewokos.projects checkout](https://github.com/yorkiemakoto/ewokos.projects/tree/128b333046a28672a6a1e30501b762fe83446be0/kuda/libs/kuda/ops) and the same Clang on `PATH`, run this optional check from GEMU. Replace the last argument with the checkout path. The [script](../examples/compute/kuda.py) verifies source hashes before compiling `vec_add`, `vec_mul`, `scale_f32` and `gemm` in a temporary directory. It uses the GPU branches with `KUDA_SIM` undefined.

```sh
python3 -B examples/compute/kuda.py build-release/gemu ../ewokos.projects
```

```text
PASS ptx sources=4 dispatches=27 outputs=12142 guards_per_dispatch=21 bitwise=yes
PASS gfx900 sources=4 dispatches=27 outputs=12142 guards_per_dispatch=21 bitwise=yes
PASS gfx1030 sources=4 dispatches=27 outputs=12142 guards_per_dispatch=21 bitwise=yes
```

For 1,024 elements and one 128-thread group, shifting only the first input by four bytes switches the vector kernels from four-word to scalar transfers. Store packets rise from 8 to 32 on PTX and gfx1030, and from 4 to 16 on gfx900. The independent checks include in-place scaling, null and non-null bias, zero inner dimension and a 17 × 59 output matrix.

Clang produces `sm_87` PTX and AMDGPU objects from the same source. This exercise leaves the Jetson SASS module loader, the KUDA runtime and physical GPUs outside the test. The optional dispatches are separate from CTest and the four-target example.

**Why is `gemv` missing?** The [GPU branch of `gemv.cu`](https://github.com/yorkiemakoto/ewokos.projects/blob/128b333046a28672a6a1e30501b762fe83446be0/kuda/libs/kuda/ops/gemv.cu#L54) uses `__shfl_down_sync` to reduce across lanes. The bundled Clang header and the PTX and AMDGPU interpreters lack this operation. The [V3D GEMV check](validation.md#evidence) runs a separate compiled image.
