# GPUEMU

English · [简体中文](README.zh-CN.md) · [Documentation](docs/README.md) · [Contributing](CONTRIBUTING.md)

GPUEMU runs one-dimensional SIMD16 compute programs on a CPU. Use it to test small kernels against a CPU reference, inspect QPU instructions and reproduce memory faults without a GPU.

| Backend | Input | Interface |
| --- | --- | --- |
| [GPUEMU-V1 (P0)](docs/en/isa.md) | Experimental 64-bit instructions in hex text, unsigned 32-bit arithmetic | `gpuemu run` · [C11 ABI](include/gpuemu/gpuemu.h) |
| [V3D 7.1 (P1)](docs/en/v3d-p1.md) | A subset of native QPU integer and FP32 instructions, raw or in kudacc KFAT/KVD7 images | `gpuemu v3d run` / `disasm` · [C++20 API](include/gpuemu/v3d.hpp) |

## Build and test

Start in the repository root with a fresh `build-release` directory. Use a little-endian host, CMake 3.20+, Ninja and compilers for C11 and C++20. All example inputs are included. You can build without kudacc, Mesa or external images.

```sh
cmake -S . -B build-release -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build-release
ctest --test-dir build-release --output-on-failure
```

The build produces `build-release/gpuemu` and `build-release/libgpuemu.a`. See [validation](docs/validation.md) for the tested host and optional EwokOS suites.

## Run a program on each backend

```sh
./build-release/gpuemu run examples/reduce_sum
./build-release/gpuemu v3d run examples/v3d/kernels.v3d --entry chunk_sum --check sum
```

```text
PASS examples/reduce_sum n=1003 SIMD=16 passes=3 groups=68 steps=680 outputs=1 checksum=503506 cpu_match=yes
PASS V3D 7.1 entry=chunk_sum check=sum n=1003 outputs=1 max_abs_error=0 sum=1.9375 cpu_match=yes passes=3 groups=3 waves=24 steps=3322
```

Both programs reduce 1,003 values to 63, then 4, then 1. [V1](examples/reduce_sum) sums integers from 1 to 1,003. The [QPU kernel](examples/v3d/kernels.cu) sums signed FP32 inputs supplied by `--check sum`. The CLI compares the final output with an independent calculation. Each pass executes the program again.

## Inspect native code

```sh
./build-release/gpuemu --help
./build-release/gpuemu v3d --help
./build-release/gpuemu v3d disasm examples/v3d/lanes.bin
./build-release/gpuemu v3d run examples/v3d/lanes.bin --uniform 0x1000 --buffer 0x1000:16
```

The raw program writes lane IDs `0x0` through `0xf` in 11 steps. `OK` reports execution only. Add `--trace` to inspect each instruction on stderr.

## Scope

Execution is synchronous. P1 lacks barriers, atomics and shared memory. GPUEMU does not model rendering, drivers, MMIO or timing. Step counts cannot predict GPU performance. Validation covers host results only. Hardware equivalence remains unverified.

[Execution model](docs/en/architecture.md) · [Library examples](docs/en/api.md) · [Tracing and errors](docs/en/debugging.md)
