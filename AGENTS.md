# AI contributions to GEMU

[简体中文](AGENTS.zh-CN.md) · [Quickstart](README.md) · [Contributing](CONTRIBUTING.md) · [Source map](docs/README.md#source-map)

## Locate the change

Check `git status --short --branch` and inspect staged and unstaged changes before editing. Preserve unrelated work. Reproduce the behavior with the smallest relevant program.

- `include/gemu/` exposes the public API. `include/gpuemu/` retains the original types. `cli/` owns argument parsing, input generation and CPU checks.
- `src/` holds GPUEMU-V1, the C boundary and checked memory. `src/v3d/` handles images, decoding, execution, queue, replay, profiling, MMIO, MMU and timing. `src/compute/` implements common dispatch and the PTX and AMDGPU interpreters. Keep each ISA decoder separate.
- `ports/kuda/` adapts the host runtime. `ports/qemu/` contains the optional device, guest patches and verifiers. `examples/` provides inputs and reference tools. [CTest](tests/CMakeLists.txt) registers the core tests.

## Build and select tests

Run from the repository root on a little-endian host with CMake 3.20+, Ninja and C11/C++20 compilers. Use a fresh directory to avoid cached external inputs. Python 3.8+ adds reference and CLI checks.

```sh
cmake -S . -B build-release -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build-release
ctest --test-dir build-release -R '^(abi|unit)\.' --output-on-failure
```

For focused checks, replace the `-R` expression above. Confirm CTest actually selected tests. Add a regression and a boundary or failure case for behavior changes. For lane changes, test N−1, N and N+1 inputs at each affected width N (16, 32 or 64).

| Area | Start with `-R` |
| --- | --- |
| ABI, V1 or CLI | `'^(abi\.|unit\.|cli\.)'` |
| PTX, AMDGPU or common dispatch | `'^(compute\.|cli\.compute$)'` |
| QPU, images, barriers | `'^v3d\.|^cli\.(error\.v3d|barriers|atomic|grid|waves_reference)'` |
| Queue, traces and profiles | `'device|trace|replay|diff|reference|profile|batch'` |
| MMU, DMA, IRQ or timing | `'mmio|timing|packets'` |
| External images or host KUDA | `'^(ewokos|legacy|kuda)\.'` after [optional setup](docs/validation.md#reproduce) |

For memory, parser or interpreter work, run [ASan/UBSan](docs/validation.md#reproduce). Host KUDA needs a [staged SDK](docs/v3d-p24.md), with pinned images and `waves.v3d` for full coverage. Device integration uses [QTest](ports/qemu/README.md) and, for guest behavior, matching EwokOS images. The [wake decoder](ports/qemu/wake_test.py) runs offline with `python3 -B ports/qemu/wake_test.py -v`.

## Preserve observable behavior

- Preserve the [C11 ABI and C++20 compatibility](docs/api.md#compatibility), legacy names, structure layouts, status codes and object lifetimes. Keep exceptions inside the C boundary. Update both help screens and their tests when affected.
- Keep default execution deterministic. Preserve step budgets, fault locations, committed stores and the default schedule. Tracing, profiling, timing, reverse scheduling and the QEMU device stay opt-in. Test output with instrumentation off and on.
- Execute supplied words. Reject unsupported encodings and devices explicitly. Never silently substitute a CPU operator, expected output or alternate backend. Keep references independent. Compare hardware only with matching code, inputs, arguments and grid. Check guards and integers exactly, document FP tolerances and validate legal atomic permutations. Label archived and live runs separately.
- Keep [modeled cycles](docs/v3d-p4.md) separate from logical counts and Pi calls including IPC. Check the cycle before completion, multiple budgets, reset, stale tokens and faults. DONE and unmasked IRQ follow successful DMA and the final deadline. Require [guest IRQ evidence](ports/qemu/timing.md) including GIC acknowledgement, ISR ticket, W1C and blocked release. Preserve rejected boots and report both strict and diagnostic results.

## Before handing off

Keep `<name>.md` and `<name>.zh-CN.md` complete and adjacent. Cross-link both versions, use same-language links, verify anchors and run documented examples. Keep generated files under `build-*/`. Exclude private logs, guest disks, SDK exports and credentials. For intentional fixture updates, record the producer, regeneration command and digest.

```sh
ctest --test-dir build-release --output-on-failure
git diff --check
git diff --cached --check
git status --short
```

Review the staged diff. Report commands, configuration, results, failures and any untested paths with reasons. Host tests, QTest, guest boots and real hardware support different claims.
