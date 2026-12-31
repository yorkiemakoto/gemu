# GEMU

English · [简体中文](README.zh-CN.md) · [Documentation](docs/README.md) · [Contributing](CONTRIBUTING.md) · [GitHub](https://github.com/yorkiemakoto/gemu)

GEMU runs SIMD16 compute programs on a CPU. Use it to test small kernels against a CPU reference, inspect QPU instructions and reproduce memory faults without a GPU.

| Backend | Input | Interface |
| --- | --- | --- |
| [GPUEMU-V1 (P0)](docs/isa.md) | Experimental 64-bit instructions in hex text, unsigned 32-bit arithmetic | `gemu run` · [C11 ABI](include/gemu/gemu.h) |
| [V3D 7.1 (P1)](docs/v3d-p1.md) | A subset of native QPU integer and FP32 instructions, raw or in kudacc KFAT/KVD7 images | `gemu v3d run` / `disasm` · [C++20 API](include/gemu/v3d.hpp) |
| [V3D 7.1 (P2.1 / P2.2)](docs/v3d-p2.md) | Ordered CSD queue, buffer objects, fences and EwokOS captures | `gemu replay` / `diff` · [C11 ABI](include/gemu/device.h) |
| [V3D 7.1 (P2.3)](docs/v3d-p23.md) | Multi-wave groups, barriers, integer atomics and 3D grids | `gemu diff examples/p23/exchange.gemutrace` |
| [KUDA Runtime (P2.4)](docs/v3d-p24.md) | EwokOS KUDA applications, raspi5 BSP and V3D compute queue | `KUDA_DEVICE=gemu` · optional CMake target `gemu::kuda` |
| [Differential testing and profiling (P2.5)](docs/v3d-p25.md) | Pi 5 KUDA, native GEMU, replay and CPU reference | `examples/p25/batch.py` · `--profile` · `--events` |
| [V3D 7.1 MMIO (P3.1–P3.3)](docs/v3d-p3.md) | Guest RAM, 4 KiB GPU pages, stepped CSD execution and level IRQs | [C11 ABI](include/gemu/mmio.h) · [example](examples/p3/lanes.c) |
| [QEMU virt and EwokOS (P3.4–P3.6)](ports/qemu/README.md) | Optional in-process SysBus device, QTest and guest IRQ checks | [Build](ports/qemu/build.sh) · [QTest](ports/qemu/qtest.py) · [Guest tests](ports/qemu/accept.py) |
| [V3D timing (P4)](docs/v3d-p4.md) | Optional cache, DRAM and pipeline model, virtual-time completion | `--timing` · [C11](include/gemu/timing.h) · [C++20](include/gemu/timing.hpp) |

## Build and test

Start in the repository root with a fresh `build-release` directory. Use a little-endian host, CMake 3.20+, Ninja and compilers for C11 and C++20. The default examples include their inputs. You can build without kudacc, Mesa or external images.

```sh
cmake -S . -B build-release -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build-release
ctest --test-dir build-release --output-on-failure
```

The build produces `build-release/gemu` and `build-release/libgemu.a`. See [validation](docs/validation.md) for the tested host and optional EwokOS suites.

Existing `gpuemu` commands and library clients still work. Keep the `GPUEMU-V1` header in program files. See [compatibility](docs/api.md#compatibility) for the old and new names.

## Run a program on each backend

```sh
./build-release/gemu run examples/reduce_sum
./build-release/gemu v3d run examples/v3d/kernels.v3d --entry chunk_sum --check sum
```

```text
PASS examples/reduce_sum n=1003 SIMD=16 passes=3 groups=68 steps=680 outputs=1 checksum=503506 cpu_match=yes
PASS V3D 7.1 entry=chunk_sum check=sum n=1003 outputs=1 max_abs_error=0 sum=1.9375 cpu_match=yes passes=3 groups=3 waves=24 steps=3322
```

Both programs reduce 1,003 values to 63, then 4, then 1. [V1](examples/reduce_sum) sums integers from 1 to 1,003. The [QPU kernel](examples/v3d/kernels.cu) sums signed FP32 inputs supplied by `--check sum`. The CLI compares the final output with an independent calculation. Each pass executes the program again.

## Inspect native code

```sh
./build-release/gemu --help
./build-release/gemu v3d --help
./build-release/gemu v3d disasm examples/v3d/lanes.bin
./build-release/gemu v3d run examples/v3d/lanes.bin --uniform 0x1000 --buffer 0x1000:16
```

The raw program writes lane IDs `0x0` through `0xf` in 11 steps. `OK` reports execution only. Add `--trace` to inspect each instruction on stderr.

## Run a KUDA application

The [runtime and Pi 5 guide](docs/v3d-p24.md) stages an external SDK in a private build directory. The upstream graph application and a [KUDA client](examples/p24/check.c) run on both GEMU on the Mac and V3D on the Pi. In each of two Pi runs, all 126,720 words read after the client's 15 dispatches matched the CPU reference bit for bit.

## Compare and profile dispatches

The [P2.5 guide](docs/v3d-p25.md) reproduces two Pi runs with 16 dispatches and 135,168 checked words per run. To profile a bundled capture without an SDK, choose new output paths.

```sh
./build-release/gemu diff examples/p2/pi.gemutrace --profile build-release/pair.jsonl --events build-release/pair.csv
```

The JSON record counts 2,099 GEMU instructions, 2,006 loads and 1,003 stores. The CSV contains one row per logical memory operation. Both options default to off.

## Compare cold and warm caches

The [P4 model](docs/v3d-p4.md) estimates cycles using the decoded instructions and active memory addresses. It is off by default and uncalibrated. The bundled addition gives 15,656 modeled cycles cold and 3,371 warm with identical results.

```sh
./build-release/gemu diff examples/p2/pi.gemutrace --timing build-release/pair-p4.jsonl --timing-set keep_cache=1 --timing-repeat 2
```

## Scope

P0 and P1 run synchronously. A fence wait drives the P2 device queue. See the [Pi 5 addition record](docs/v3d-p2.md) and [Pi 5 workgroup, atomic and 3D checks](docs/v3d-p23.md). The group-private memory window has host coverage only. The [MMIO device](docs/v3d-p3.md) covers one compute path. Rendering, a complete SoC and cycle-accurate hardware timing are outside its scope. Step counts cannot predict GPU performance.

[Execution model](docs/architecture.md) · [Library examples](docs/api.md) · [Tracing and errors](docs/debugging.md)
