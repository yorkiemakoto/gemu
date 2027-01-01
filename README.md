<p align="center">
  <img src="docs/gemu.svg" alt="GEMU · V3D 7.1 · 11 of 16 lanes write a result" width="100%">
</p>

<a name="gemu"></a>
<h1 align="center">Run GPU kernels on your CPU</h1>

<p align="center">
  Trace V3D 7.1, NVIDIA PTX and AMDGPU instructions. Replay captures from a Raspberry Pi 5.
</p>

<p align="center">
  <a href="README.zh-CN.md">简体中文</a> ·
  <a href="#quickstart">Start</a> ·
  <a href="#compare-targets">Targets</a> ·
  <a href="#replay-a-pi-5-capture">Replay</a> ·
  <a href="docs/README.md">Docs</a> ·
  <a href="CONTRIBUTING.md">Contribute</a>
</p>

<a name="build-and-test"></a>

## Quickstart

Use a little-endian host with **CMake 3.20+**, **Ninja** and **C11/C++20** compilers. From the repository root, run the [bundled image](examples/v3d/kernels.v3d). No Pi, EwokOS checkout, QEMU or kudacc is needed.

```sh
cmake -S . -B build-release -G Ninja \
  -DCMAKE_BUILD_TYPE=Release
cmake --build build-release
./build-release/gemu v3d run \
  examples/v3d/kernels.v3d \
  --entry pair_add --check add
```

Look for these fields in the `PASS` line.

```text
max_abs_error=0 cpu_match=yes
```

[`pair_add`](examples/v3d/kernels.cu) adds two FP32 vectors. The CLI checks all 1,003 sums against an independent CPU calculation. Of the 64 waves numbered 0–63, wave 62 is the last to write results. The banner shows its output mask. Lanes `0–A` write indices 992–1,002. The kernel's `i < n` guard skips lanes `B–F`.

<a name="run-a-program-on-each-backend"></a>

## Compare targets

Run the [same four kernels](examples/v3d/kernels.cu) as V3D 7.1, NVIDIA PTX, AMD GCN (`gfx900`) and RDNA 2 (`gfx1030`). The included programs run without a GPU or vendor SDK.

```sh
./build-release/gemu backends
./build-release/tests/compute_crosscheck examples
```

Look for four `bitwise=yes` lines. Each target checks 18,622 outputs across 97 dispatches. [Select an entry, inspect a wave or rebuild the programs](docs/compute.md). You can also [check four EwokOS KUDA kernels](docs/compute.md#check-ewokos-kuda-sources).

<a name="inspect-native-code"></a>

## Replay a Pi 5 capture

```sh
./build-release/gemu diff \
  examples/p2/pi.gemutrace
```

**`output_words=1024 bitwise=yes`** confirms that all 1,003 sums and 21 guard words match the [Pi 5 recording](docs/v3d-p2.md).

What if one bit differs? [Reproduce a mismatch at index 997](docs/debugging.md#captured-dispatches). GEMU reruns the dispatch and identifies the last instruction and lane that wrote that word. The trace shows the store at `0x40004f94`.

```text
group=7 wave=6 lane=5 pc=25
```

Index 997 is lane 5 in the banner. Wave 62 is wave 6 of group 7 because each group has eight waves.

<a name="run-a-kuda-application"></a>
<a name="compare-and-profile-dispatches"></a>
<a name="compare-cold-and-warm-caches"></a>

## Where to go next

- [Run your own kernel](docs/cli.md) or [embed GEMU in C11 or C++20](docs/api.md).
- [Profile memory access](docs/v3d-p25.md) and [compare cold and warm caches](docs/v3d-p4.md).
- [Run a host KUDA application](docs/v3d-p24.md) or [boot EwokOS in QEMU](ports/qemu/README.md).

## Scope

GEMU implements compute subsets of [V3D 7.1](docs/v3d-p1.md#support-matrix), [PTX and AMDGPU](docs/compute.md#instruction-coverage), plus the [experimental V1 ISA](docs/isa.md). Rendering and full GPU emulation are outside its scope. Device integration and [Pi 5 measurements](docs/v3d-p42.md) cover V3D only. Modeled cycles are uncalibrated. The [Pi 5 call estimate](docs/v3d-p41.md) includes IPC and waiting.

## Test and contribute

Run the host tests from the same build. Python 3.8+ enables extra checks.

```sh
ctest --test-dir build-release \
  --output-on-failure
```

[Validation](docs/validation.md#guest-irq-results) · [Contributing](CONTRIBUTING.md) · [AI contributions](AGENTS.md)
