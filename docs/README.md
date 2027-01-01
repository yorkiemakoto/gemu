# GEMU documentation

[简体中文](README.zh-CN.md) · [Quickstart](../README.md#quickstart) · [CLI](cli.md) · [Library API](api.md) · [Validation](validation.md)

Start with the [bundled vector addition](../README.md) to check your build. Run commands from the repository root. Examples use `build-release` unless a guide configures its own directory.

## Run and debug a kernel

| I want to… | Guide |
| --- | --- |
| Compare V3D, NVIDIA PTX, AMD GCN and RDNA 2 | [One source, four targets](compute.md) · [Instruction coverage](compute.md#instruction-coverage) |
| Run an image or raw QPU words | [Inputs and arguments](v3d-p1.md#inputs-and-commands) · [Instruction coverage](v3d-p1.md#support-matrix) · [Image layout](v3d.md) |
| Write a small integer program | [GPUEMU-V1 file format and opcodes](isa.md) |
| Follow one dispatch | [Execution model](architecture.md) · [Workgroups, barriers, atomics and 3D grids](v3d-p23.md) |
| Find a fault or a wrong result | [Lane and PC tracing](debugging.md) · [Replay and diff](v3d-p2.md#replay-without-a-board) |
| Call GEMU from another program | [Link C11 or C++20](api.md) · [Submit jobs and wait for fences](v3d-p2.md#device-and-queue-p21) |

## Compare results and costs

| Question | What to use | What it establishes |
| --- | --- | --- |
| Did every word match? | [Pi capture](v3d-p2.md) · [KUDA batch comparison](v3d-p25.md#what-is-compared) | Compare readbacks and guards. Check allowed atomic permutations separately |
| What does a PTX or AMDGPU run cost under fixed assumptions? | [Serial cost model](compute.md#estimate-serial-costs) | Issued steps, branches and memory packets with configurable weights |
| Which addresses repeat? | [`--profile` and `--events`](v3d-p25.md#profile-without-the-sdk) | Logical instructions, lane activity and memory reuse under a chosen schedule |
| How does a cache setting change the result? | [`--timing`](v3d-p4.md) | Uncalibrated model cycles, traffic and stalls |
| How long might a synchronous Pi 5 call take? | [`--timing-sync`](v3d-p41.md) | An optional estimate from Pi 5 measurements, with held-out errors |
| Where does that time go? | [Pi 5 phase measurements](v3d-p42.md) | Sampled status intervals, return timing, clock controls and independent estimates |
| What did the board timer measure? | [Pi 5 Q6_K samples](v3d-p25.md#measurements-and-limits) · [Comparison limits](v3d-p4.md#independent-checks-and-recorded-samples) | Historical synchronous G2D calls including IPC and waiting |

## Choose an integration path

- **Host application** — [Stage the KUDA runtime](v3d-p24.md#optional-host-build) to run a `ku*` client through GEMU's shared-memory transport. This needs the pinned SDK sources.
- **Device model** — [Drive MMIO from C11](v3d-p3.md) with caller-supplied RAM and interrupt callbacks. This needs only the default build.
- **Guest driver** — [Build QEMU and run QTest](../ports/qemu/README.md), then [boot EwokOS](../ports/qemu/README.md#rebuild-and-run-the-guest). Check [virtual time and rejected boots](../ports/qemu/timing.md) before interpreting IRQ results.
- **Physical Pi 5** — [Capture a dispatch](v3d-p2.md#capture-on-an-authorized-ewokos-pi-5) or [collect new KUDA samples](v3d-p25.md#collect-new-samples-on-an-authorized-pi) on an authorized board. Bundled captures can be replayed offline.

## Verify and contribute

[Host suites and fixture digests](validation.md) · [Contributing](../CONTRIBUTING.md) · [AI contributions](../AGENTS.md)

## Source map

The [common C++20 interface](../include/gemu/backend.hpp) connects the [CLI](../cli/compute.cpp) to the [dispatch layer](../src/compute/backend.cpp). Inspect the [PTX interpreter](../src/compute/ptx.cpp) or the AMDGPU [ELF loader](../src/compute/amd_image.cpp), [decoder](../src/compute/amd_decode.cpp) and [wave interpreter](../src/compute/amd.cpp). The [cross-check](../examples/compute/crosscheck.cpp) runs four compilations of one source.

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
