<p align="center">
  <img src="docs/compute.svg" alt="GEMU · V3D, PTX, GCN and RDNA 2 split the last 64 threads into different waves. The same 43 threads write results." width="100%">
</p>

<a name="gemu"></a>
<h1 align="center">Run GPU kernels on&nbsp;your&nbsp;CPU</h1>

<p align="center">
  NVIDIA PTX · AMD GCN &amp; RDNA 2 · V3D 7.1<br>
  Trace instructions and check every output word.
</p>

<p align="center">
  <a href="README.zh-CN.md">简体中文</a> ·
  <a href="https://yorkiemakoto.github.io/gemu/">Website</a> ·
  <a href="#quickstart">Start</a> ·
  <a href="#compare-targets">Targets</a> ·
  <a href="https://yorkiemakoto.github.io/gemu/docs/">Docs</a> ·
  <a href="docs/api.md">API</a> ·
  <a href="CONTRIBUTING.md">Contribute</a>
</p>

<a name="build-and-test"></a>

## Quickstart

[Run the kernel in your browser](https://yorkiemakoto.github.io/gemu/?lang=en#playground) or follow the steps below to run it locally.

Build from the repository root on a little-endian host with **CMake 3.20+**, **Ninja** and **C11/C++20** compilers. The bundled kernels run without a GPU, driver or vendor SDK.

```sh
cmake -S . -B build-release \
  -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build-release
```

Run [vector addition](examples/v3d/kernels.cu) using PTX.

```sh
./build-release/gemu run \
  examples/compute/shared.ptx \
  --backend ptx --entry pair_add \
  --local 128 --check fadd
```

Look for **`PASS backend=ptx`** and **`cpu_match=yes`**. GEMU checks all 1,003 FP32 sums against an independent calculation and verifies that 21 guard words around the output stayed intact.

<a name="run-a-program-on-each-backend"></a>

## Compare targets

Choose a program and its matching `--backend`, or copy the [commands for all four targets](docs/compute.md#select-a-target). Each run launches eight groups of 128 threads.

| Program | `--backend` | Lanes |
| --- | --- | ---: |
| [NVIDIA PTX](examples/compute/shared.ptx) | `ptx` | 32 |
| [AMD GCN](examples/compute/shared-gfx900.elf) | `gfx900` | 64 |
| [AMD RDNA 2](examples/compute/shared-gfx1030.elf) | `gfx1030` | 32 |
| [Broadcom V3D 7.1](examples/v3d/kernels.v3d) | `v3d` | 16 |

The banner shows the [last 64 threads](docs/architecture.md#the-last-64-threads). Gaps mark wave or warp boundaries. Threads 960–1,002 write a result on all four targets. The remaining 21 skip the store.

List all backends, including the [experimental V1 ISA](docs/isa.md), then check four kernels built from [one source file](examples/v3d/kernels.cu).

```sh
b=./build-release
"$b/gemu" backends
"$b/tests/compute_crosscheck" \
  examples
```

Expect four lines ending in **`bitwise=yes`**. GEMU checks 18,622 outputs across 97 dispatches per target. [See the full results and commands](docs/compute.md) or [trace the last store](docs/debugging.md#trace-the-last-store).

<a name="inspect-native-code"></a>

## Replay a Pi 5 capture

For V3D, compare the emulator with an [EwokOS recording from a Raspberry Pi 5](docs/v3d-p2.md). Replay runs offline.

```sh
./build-release/gemu diff \
  examples/p2/pi.gemutrace
```

`output_words=1024 bitwise=yes` covers all 1,003 sums and 21 guards. [Change one expected bit](docs/debugging.md#captured-dispatches) to see GEMU locate the writer of output 997 at group 7, wave 6, lane 5.

<a name="run-a-kuda-application"></a>
<a name="compare-and-profile-dispatches"></a>
<a name="compare-cold-and-warm-caches"></a>

## Where to go next

- **Run your own code** — [Accepted formats](docs/compute.md#instruction-coverage) · [CLI](docs/cli.md) · [C++20 dispatch](docs/api.md#dispatch-a-compiled-kernel)
- **Test EwokOS kernels** — [Compile KUDA sources for PTX and AMDGPU](docs/compute.md#check-ewokos-kuda-sources) · [Run a V3D KUDA client](docs/v3d-p24.md)
- **Explore V3D** — [Cache timing](docs/v3d-p4.md) · [Pi 5 measurements](docs/v3d-p42.md) · [C11 device API](docs/v3d-p3.md) · [QEMU and EwokOS](ports/qemu/README.md)

## Scope

GEMU implements compute instruction subsets. PTX and AMDGPU support one-dimensional launches with PTX text or relocatable AMDHSA ELF objects. SASS, linked HSACO and graphics are outside the current scope. The [serial cost model](docs/compute.md#estimate-serial-costs) has no NVIDIA or AMD hardware calibration. Device emulation and board measurements cover V3D only.

## Test and contribute

```sh
ctest --test-dir build-release \
  --output-on-failure
```

Python 3.8+ enables additional tests when present at configure time.

[Documentation index](docs/README.md) · [Validation and known limits](docs/validation.md) · [Contributing](CONTRIBUTING.md) · [AI contributions](AGENTS.md)
