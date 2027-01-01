# GEMU documentation

[简体中文](README.zh-CN.md) · [Search the docs online](https://yorkiemakoto.github.io/gemu/docs/) · [Quickstart](../README.md#quickstart) · [CLI](cli.md) · [Library API](api.md) · [Validation](validation.md)

Start with the [PTX quickstart](../README.md#quickstart), then [run the same kernel on four targets](compute.md#select-a-target). The bundled programs need only a CPU. Commands run from the repository root and use `build-release` by default.

## Choose a backend

| I have | Start here |
| --- | --- |
| NVIDIA PTX text | [Launch with `ptx`](cli.md#run-with-an-explicit-backend) · [Follow a warp](architecture.md#nvidia-ptx) |
| AMDHSA relocatable ELF | [Choose `gfx900` or `gfx1030`](compute.md#select-a-target) · [Understand wave masks](architecture.md#amd-gcn-and-rdna-2) |
| Broadcom V3D 7.1 code | [Launch an image or raw QPU words](v3d-p1.md#inputs-and-commands) · [Image layout](v3d.md) |
| A Pi 5 capture | [Replay offline](v3d-p2.md#replay-without-a-board) · [Find a mismatched word](debugging.md#captured-dispatches) |
| A GPUEMU-V1 program | [File format and opcodes](isa.md) · [Understand a reduction](architecture.md#gpuemu-v1) |

For `.cu` sources, [build PTX and AMDGPU objects with Clang](compute.md#reproduce) or [build a V3D image with kudacc](v3d-p1.md#fixtures-and-reproduction). Check [PTX and AMDGPU coverage](compute.md#instruction-coverage) and [V3D coverage](v3d-p1.md#support-matrix) before porting a kernel.

## Run and debug a kernel

| I want to… | Guide |
| --- | --- |
| Inspect individual threads in a browser | [Open the playground](https://yorkiemakoto.github.io/gemu/?lang=en#playground) · [Build the WebAssembly demo](../site/README.md) |
| Follow one thread across targets | [Move the thread selector](https://yorkiemakoto.github.io/gemu/?lang=en#explore) · [Replay a Pi 5 capture](https://yorkiemakoto.github.io/gemu/?lang=en#hardware) |
| Compare four compilations | [One source, four targets](compute.md) · [Read the banner](architecture.md#the-last-64-threads) |
| Supply my own data | [Manual bindings and dumps](compute.md#checked-and-manual-launches) · [C++20 client](api.md#dispatch-a-compiled-kernel) |
| Debug a wrong result | [PTX and AMDGPU store traces](debugging.md#trace-the-last-store) · [V3D bounds fault](debugging.md#reproduce-an-out-of-bounds-write) |
| Use V3D workgroups | [Barriers, atomics and 3D grids](v3d-p23.md) · [Queues and fences](v3d-p2.md#device-and-queue-p21) |
| Test EwokOS source kernels | [Compile four KUDA kernels for PTX and AMDGPU](compute.md#check-ewokos-kuda-sources) |

## Compare results and costs

| Question | Guide and scope |
| --- | --- |
| Did every target compute the right result? | [Cross-target checks](validation.md#cross-target-checks) verify each output and the surrounding guard words. |
| How does a PTX or AMDGPU instruction mix affect cost? | The [serial model](compute.md#estimate-serial-costs) assigns weights to issued steps, branches, memory packets and sectors. |
| Did V3D replay match? | Compare a [Pi capture](v3d-p2.md) or a [KUDA batch](v3d-p25.md#what-is-compared). Check allowed atomic permutations separately. |
| Which V3D addresses repeat? | [Profiles and events](v3d-p25.md#profile-without-the-sdk) show lane activity and memory reuse under a chosen schedule. |
| How do cache settings affect V3D? | [Timing](v3d-p4.md) models cycles, traffic and stalls without hardware calibration. |
| What can I measure on a Pi 5? | [Q6_K records](v3d-p25.md#measurements-and-limits) include IPC and waiting. See the [limits of comparing with model cycles](v3d-p4.md#independent-checks-and-recorded-samples). |
| How long might a Pi 5 call take? | [Call estimates](v3d-p41.md) report held-out errors. [Phase measurements](v3d-p42.md) cover sampled status intervals, entry clocks and return timing. |

## Choose an integration path

Use the [C++20 dispatch API](api.md#dispatch-a-compiled-kernel) for any backend. The paths below are specific to V3D.

- **Host application** — [Stage the KUDA runtime](v3d-p24.md#optional-host-build) to run a `ku*` client through GEMU's shared-memory transport. This needs the pinned SDK sources.
- **Device model** — [Drive MMIO from C11](v3d-p3.md) with caller-supplied RAM and interrupt callbacks. This needs only the default build.
- **Guest driver** — [Build QEMU and run QTest](../ports/qemu/README.md), then [boot EwokOS](../ports/qemu/README.md#rebuild-and-run-the-guest). Check [virtual time and rejected boots](../ports/qemu/timing.md) before interpreting IRQ results.
- **Physical Pi 5** — [Capture a dispatch](v3d-p2.md#capture-on-an-authorized-ewokos-pi-5) or [collect new KUDA samples](v3d-p25.md#collect-new-samples-on-an-authorized-pi) on an authorized board. Bundled captures can be replayed offline.

## Verify and contribute

[Host suites and fixture digests](validation.md) · [Contributing](../CONTRIBUTING.md) · [AI contributions](../AGENTS.md)

## Source map

The [common C++20 interface](../include/gemu/backend.hpp) connects all five backends. The [cross-check](../examples/compute/crosscheck.cpp) runs four compilations of one source.

| Target | Program | Code | Tests |
| --- | --- | --- | --- |
| PTX | [shared.ptx](../examples/compute/shared.ptx) | [Parser and warp execution](../src/compute/ptx.cpp) | [ISA tests](../tests/compute.cpp) |
| GCN and RDNA 2 | [GCN](../examples/compute/shared-gfx900.elf) · [RDNA](../examples/compute/shared-gfx1030.elf) | [ELF loader](../src/compute/amd_image.cpp) · [Decode](../src/compute/amd_decode.cpp) · [Wave execution](../src/compute/amd.cpp) | [ISA tests](../tests/compute.cpp) |
| Shared | [Build fixtures](../examples/compute/generate.py) · [Digests](../examples/compute/SHA256SUMS) | [Dispatch](../src/compute/backend.cpp) · [CLI](../cli/compute.cpp) | [Output and cost checks](../tests/compute.py) · [KUDA](../examples/compute/kuda.py) |

| Layer | GPUEMU-V1 | V3D 7.1 |
| --- | --- | --- |
| CLI | [run](../cli/main.cpp) | [run / disasm](../cli/v3d.cpp) · [replay / diff](../cli/replay.cpp) · [timing](../cli/timing.cpp) |
| Interface | [gemu.h](../include/gemu/gemu.h) · [v1.h](../include/gemu/v1.h) | [v3d.hpp](../include/gemu/v3d.hpp) · [device.h](../include/gemu/device.h) · [trace.hpp](../include/gemu/trace.hpp) · [mmio.h](../include/gemu/mmio.h) · [timing.h](../include/gemu/timing.h) · [profile.hpp](../include/gemu/profile.hpp) · [timing.hpp](../include/gemu/timing.hpp) |
| Dispatch | [gemu.cpp](../src/gemu.cpp) · [api.cpp](../src/api.cpp) | [image.cpp](../src/v3d/image.cpp) · [device.cpp](../src/v3d/device.cpp) · [trace.cpp](../src/v3d/trace.cpp) · [mmio.cpp](../src/v3d/mmio.cpp) · [mmu.cpp](../src/v3d/mmu.cpp) · [KUDA G2D](../ports/kuda/transport.cpp) |
| Decode | [v1.cpp](../src/v1.cpp) | [decode.cpp](../src/v3d/decode.cpp) |
| Execute | [interpreter.cpp](../src/interpreter.cpp) | [execute.cpp](../src/v3d/execute.cpp) · [profile.cpp](../src/v3d/profile.cpp) · [timing.cpp](../src/v3d/timing.cpp) |
| Examples | [C11](../tests/c_smoke.c) · [V1](../examples/vector_add) | [C++20](../examples/v3d/pair_add.cpp) · [QPU](../examples/v3d/lanes.hex) · [MMIO](../examples/p3/lanes.c) |
| Tests | [unit.cpp](../tests/unit.cpp) | [v3d.cpp](../tests/v3d.cpp) · [device.c](../tests/device.c) · [trace.cpp](../tests/trace.cpp) · [mmio.cpp](../tests/mmio.cpp) · [timing.cpp](../tests/timing.cpp) · [timing.py](../tests/timing.py) |

Host buffers use [AddressSpace](../src/memory.cpp). Guest DMA uses the [V3D MMU](../src/v3d/mmu.cpp). [CTest](../tests/CMakeLists.txt) registers the shared regression suite.
