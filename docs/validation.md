# Validation

[Documentation](README.md) · [简体中文](validation.zh-CN.md) · [PTX and AMDGPU](compute.md#instruction-coverage) · [V3D support](v3d-p1.md)

Start with the [default build](../README.md#quickstart). For a focused run, choose a [test filter](../AGENTS.md#build-and-select-tests). The results below separate host regression tests, recorded Pi 5 comparisons and guest interrupt delivery.

## Cross-target checks

| Check | Per target | Evidence |
| --- | --- | --- |
| [Same source](compute.md#one-source-four-targets) on V3D, PTX, gfx900 and gfx1030 | 97 dispatches, 18,622 outputs | Bitwise FP32 reference checks, 21 guard words per dispatch, load and store counts |
| [KUDA sources](compute.md#check-ewokos-kuda-sources) on PTX, gfx900 and gfx1030 | 27 dispatches, 12,142 outputs | Compiled `vec_add`, `vec_mul`, `scale_f32` and `gemm` with independent checks |
| [Pi 5 replay](v3d-p2.md) on V3D | One archived `pair_add` dispatch, 1,024 words | 1,003 outputs and 21 guards match an EwokOS board capture |

The first two rows run on the host CPU. No NVIDIA or AMD device was used. The first is part of CTest as `compute.same_source`. The second needs a separate source checkout and runs outside CTest. The third reuses a recording. None of these checks measures hardware throughput.

## Host results

The optional [QEMU and EwokOS runs](../ports/qemu/README.md) record QTest, guest DMA, GIC acknowledgements and CPU fallback controls separately from the CTest counts below.

macOS arm64 · Apple Clang 21.0.0 · CMake 4.5.1 · Ninja 1.13.2

| Build | Included inputs | With both EwokOS images | Both images + KUDA + waves |
| --- | ---: | ---: | ---: |
| Release | 134/134 | 173/173 | 179/179 |
| Debug + ASan/UBSan | 134/134 | 173/173 | 179/179 |

[CTest](../tests/CMakeLists.txt) includes seven [P3 checks](v3d-p3.md) and seven [timing checks](v3d-p4.md) in the default build. The optional images add 26 and 13 tests respectively. Counts include Python 3.8+ tests. The table counts host tests. See the separate [Pi 5 addition record](v3d-p2.md) and [workgroup measurements, digests and rebuild](v3d-p23.md). Linux remains unverified. Step counts do not predict GPU performance.

The six configurations above passed 972 tests in total. A separate Release configuration without Python passed 126/126. Together these are 1,098 test runs, with many of the same cases repeated across builds.

The [KUDA build and board procedure](v3d-p24.md) uses staged KUDA sources and a fresh `waves.v3d`. Five `kuda.*` tests cover device selection, disabled fallback, the original graph application, recovery and per-dispatch comparisons. CLI kernel counts below are separate.

The sixth, [P2.5 batch test](../tests/batch.py), restores two recorded Pi runs, executes both on GEMU, replays all dispatches and exercises negative cases. See [build, collection, archive digests and timing](v3d-p25.md). All six clean host configurations passed. No test in CTest initiates an SSH session.

## Guest IRQ results

The [QTest checks](../ports/qemu/README.md) exercise the device and GIC without a guest interrupt handler. Strict EwokOS acceptance also requires an intact readback, a matching ISR ticket and a blocked waiter released for every job. The recorded cold boots include failures even when all output words match.

| Recorded series | Strict passes | Did not pass |
| --- | ---: | --- |
| [Native v5](../ports/qemu/timing.md#fixed-cold-boots-and-wake-evidence) including the earlier control | 21/25 | 4/25 lacked evidence of a blocked release. Timed runs passed 2/5 normally and 4/5 with deferred stdout |
| [Instrumented wake-v5](../ports/qemu/timing.md#optional-wake-v5-lock-trace) | 8/10 | 2/10 failed. One wake arrived before blocking, one shell timed out before submission. Timed runs passed 3/5 |

The lock trace explains one instrumented run only. The four original failures remain unresolved. Separate earlier captures with mixed serial lines or missing block evidence also remain rejected. A successful diagnostic replay does not change a strict verdict.

## Reproduce

Use the [KUDA batch setup](v3d-p25.md#reproduce-with-local-images) for the rightmost column. A smaller count can mean Python or optional inputs were unavailable at configure time. Inspect the registered tests before comparing counts. Without Python the default build registers 126 tests.

```sh
ctest --test-dir build-release -N
ctest --test-dir build-release --output-on-failure
```

For Release, follow the [quickstart](../README.md). For sanitizers, use Clang or GCC with the corresponding runtimes in a separate build directory.

```sh
cmake -S . -B build-sanitize -G Ninja -DCMAKE_BUILD_TYPE=Debug -DGEMU_SANITIZE=ON
cmake --build build-sanitize
ctest --test-dir build-sanitize --output-on-failure
```

### External images

The optional images are external inputs. Set `OPS55` and `OPS39` to absolute paths for the matching `ops.v3d` files before running the following commands. Either CMake file option may be used alone. A fresh build directory avoids cached paths.

| Variable | Kernels | KVD7 record | KFAT SHA-256 |
| --- | ---: | ---: | --- |
| `OPS55` | 55 | 584 B | `cc20e0edacb93aa97ac535dc00dda697e688cf65751f67ea18a5d7b3cf699df9` |
| `OPS39` | 39 | 580 B | `00586f9d0213b47cfc0e86036f38fc6fb0f651b6ea1ac40bc3657e967a570498` |

```sh
cmake -S . -B build-extra -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DGEMU_EWOKOS_IMAGE="$OPS55" -DGEMU_EWOKOS_LEGACY_IMAGE="$OPS39"
cmake --build build-extra
ctest --test-dir build-extra --output-on-failure

cmake -S . -B build-extra-san -G Ninja -DCMAKE_BUILD_TYPE=Debug -DGEMU_SANITIZE=ON \
  -DGEMU_EWOKOS_IMAGE="$OPS55" -DGEMU_EWOKOS_LEGACY_IMAGE="$OPS39"
cmake --build build-extra-san
ctest --test-dir build-extra-san --output-on-failure
```

## Evidence

| Tests | What they establish |
| --- | --- |
| [`cli.timing_sync`](../tests/sync.py) | Output and P4 invariance, malformed coefficients, known slopes and training separation for [Pi 5 call estimates](v3d-p41.md) |
| [`v3d.timing_stages`](../tests/stages.py) | [Pi 5 clock and stage estimates](v3d-p42.md), rejected samples, frozen split, observation bounds and P4.1 compatibility |
| [`v3d.timing`](../tests/timing.cpp) · [`cli.timing`](../tests/timing.py) · [`abi.timing`](../examples/p3/lanes.c) · [`v3d.mmio.timing / packets`](../tests/mmio.cpp) | Hand counts, independent LRU, contention, timing invariance across budgets, DMA ordering and reset. [P2.5 archives](../examples/p4/compare.py) are also checked by `kuda.batch`. |
| [`abi.mmio`](../examples/p3/lanes.c) · [`v3d.mmio.*`](../tests/mmio.cpp) | External page tables, noncontiguous DMA, identical resubmissions, reset, faults, independent IRQ events, 1,003 results and 21 guards against Pi and CPU |
| [`v3d.profile`](../tests/profile.py) · [`cli.batch_policy` and `kuda.batch`](../tests/batch.py) | Hand counts, independent reuse stack, trace equivalence, masks, atomic accounting, guarded tolerances, ticket permutations, stale records and the last writer at the first difference |
| [`abi.device`](../tests/device.c) · [`v3d.trace_format`](../tests/trace.cpp) · [`cli.pi_reference`](../examples/p2/verify.py) | BO lifetime, fences, permissions, format and relocation failures, reference and mismatch diagnostics |
| [`compute.*`](../tests/compute.cpp) · [`cli.compute`](../tests/compute.py) | Six host tests cover target selection, instructions, faults and costs. The [same-source check](compute.md) compares 18,622 outputs bitwise over 97 dispatches per target and verifies 21 guards per dispatch on four targets. No NVIDIA or AMD hardware measurements |
| [`abi.compat`](../tests/api_compat.cpp) · [`cli.compat`](../tests/check_compat.cmake) | Shared C contexts, compatible C++ types, identical output and errors for both CLI names |
| [`abi.c11`](../tests/c_smoke.c) · [`unit.*`](../tests/unit.cpp) | C linkage, borrowed memory, region bounds, overflow, masks, control flow, partial progress and repeatability |
| [`cli.*`](../tests/CMakeLists.txt) | V1 sizes around 16 and 256, default checksums, renamed code, changed opcode, malformed inputs, budgets and both help screens |
| [`v3d.*`](../tests/v3d.cpp) | Raw and image execution, dual issue, predicates, delay slots, TMU, corrupt images, offset guards and a changed FADD at PC 23 |
| `v3d.barriers` · `v3d.atomics` · `v3d.workgroups` · [`cli.waves_reference`](../examples/p23/verify.py) | Barrier rounds, missing rendezvous, group isolation, atomic permissions and old values, grid boundaries, alternate scheduling and guards |
| `ewokos.*` · `legacy.*` | Both images run `vec_add` and `vec_mul` at 1, 4, 17, 128, 4,097 and 16,384 elements. Offset tests use 1,027 values and 0/4-byte offsets. |

[The V3D CLI checks](../cli/v3d.cpp) compare all output words bit for bit except for the five activation modes below. The 55-entry image covers 13 entries including `fence_probe` and `atomic_hist`. The 39-entry image covers two. Parsing an image does not establish correctness for its remaining kernels.

- `scale_f32`, `gemv`, `gemm` and `argmax_f32_parts` use checks `scale`, `gemv`, `gemm` and `argmax`. Argmax verifies 1,024 partial value/index pairs. GEMV and GEMM use depth 7 and bias.
- `silu`, `silu_mul`, `sigmoid_mul`, `gelu` and `gelu_mul` use double precision for the reference, convert it to FP32 and apply an absolute tolerance of `1e-5`. Across the 4,097-element runs the largest observed absolute error was `1.90735e-6`.

## Fixture identity

The three PTX files and six AMDGPU ELF objects have [SHA-256 digests](../examples/compute/SHA256SUMS). [Recreate them with the pinned LLVM toolchain](compute.md#reproduce).

| Input | SHA-256 |
| --- | --- |
| [pi.gemutrace](../examples/p2/pi.gemutrace) | `c023e4948da69a86a6c87e2aab5602d678bc6225c619cb83f9e6b55b9a4ec043` |
| [kernels.v3d](../examples/v3d/kernels.v3d) | `fe39a8d83c9af81efedf8ea607664246ef9e35a8d382c7c6570529cf5eb1f014` |
| [lanes.bin](../examples/v3d/lanes.bin) | `60a64271b7fd3877ca4335bbb66e69d73aa5ae48728c64abe377e3e9d6ef819f` |

See the [fixture rebuild](v3d-p1.md) for kudacc commands. The earlier [Mesa disassembly comparison and board references](v3d-p1.md) are separate historical evidence.
