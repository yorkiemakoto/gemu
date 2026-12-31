# Validation

[Documentation](README.md) · [简体中文](validation.zh-CN.md) · [V3D support](v3d-p1.md)

## Host results

macOS arm64 · Apple Clang 21.0.0 · CMake 4.5.1 · Ninja 1.13.2

| Build | Included inputs | With both EwokOS images |
| --- | ---: | ---: |
| Release | 96/96 | 132/132 |
| Debug + ASan/UBSan | 96/96 | 132/132 |

[CTest](../tests/CMakeLists.txt) started with 92 default tests. The CLI help and C++ example tests brought the count to 94. The GEMU rename adds two compatibility tests for a total of 96. The optional images add 23 and 13 tests respectively. These are host checks. Linux and same-binary GPU differential testing remain unverified. No performance conclusions follow from these counts.

## Reproduce

For Release, follow the [quickstart](../README.md). For sanitizers, use Clang or GCC with the corresponding runtimes in a separate build directory.

```sh
cmake -S . -B build-sanitize -G Ninja -DCMAKE_BUILD_TYPE=Debug -DGEMU_SANITIZE=ON
cmake --build build-sanitize
ctest --test-dir build-sanitize --output-on-failure
```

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
| [`abi.compat`](../tests/api_compat.cpp) · [`cli.compat`](../tests/check_compat.cmake) | Shared C contexts, compatible C++ types, identical output and errors for both CLI names |
| [`abi.c11`](../tests/c_smoke.c) · [`unit.*`](../tests/unit.cpp) | C linkage, borrowed memory, region bounds, overflow, masks, control flow, partial progress and repeatability |
| [`cli.*`](../tests/CMakeLists.txt) | V1 sizes around 16 and 256, default checksums, renamed code, changed opcode, malformed inputs, budgets and both help screens |
| [`v3d.*`](../tests/v3d.cpp) | Raw and image execution, dual issue, predicates, delay slots, TMU, corrupt images, offset guards and a changed FADD at PC 23 |
| `ewokos.*` · `legacy.*` | Both images run `vec_add` and `vec_mul` at 1, 4, 17, 128, 4,097 and 16,384 elements. Offset tests use 1,027 values and 0/4-byte offsets. |

[The CLI checks](../cli/v3d.cpp) compare all output words bit for bit except for the five activation modes below. The 55-entry image covers 11 entries in total. The 39-entry image covers two. Parsing an image does not establish correctness for its remaining kernels.

- `scale_f32`, `gemv`, `gemm` and `argmax_f32_parts` use checks `scale`, `gemv`, `gemm` and `argmax`. Argmax verifies 1,024 partial value/index pairs. GEMV and GEMM use depth 7 and bias.
- `silu`, `silu_mul`, `sigmoid_mul`, `gelu` and `gelu_mul` use double precision for the reference, convert it to FP32 and apply an absolute tolerance of `1e-5`. Across the 4,097-element runs the largest observed absolute error was `1.90735e-6`.

## Fixture identity

| Input | SHA-256 |
| --- | --- |
| [kernels.v3d](../examples/v3d/kernels.v3d) | `fe39a8d83c9af81efedf8ea607664246ef9e35a8d382c7c6570529cf5eb1f014` |
| [lanes.bin](../examples/v3d/lanes.bin) | `60a64271b7fd3877ca4335bbb66e69d73aa5ae48728c64abe377e3e9d6ef819f` |

See the [fixture rebuild](v3d-p1.md) for kudacc commands. The earlier [Mesa disassembly comparison and board references](v3d-p1.md) are separate historical evidence.
