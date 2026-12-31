# GEMU documentation

[简体中文](README.zh-CN.md) · [Quickstart](../README.md)

- [Build and run both backends](../README.md)
- [Follow a dispatch from file to memory](architecture.md)
- [Embed the C11 or C++20 library](api.md)
- [Encode a GPUEMU-V1 program](isa.md)
- [Run QPU code and check V3D support](v3d-p1.md)
- [Submit CSD jobs, capture a Pi 5 dispatch, relocate and compare outputs](v3d-p2.md)
- [Verify cross-wave barriers, atomic returns and 3D coordinates](v3d-p23.md)
- [Run EwokOS KUDA applications and compare Mac, Pi 5 and CPU results](v3d-p24.md)
- [Compare KUDA batches, replay a mismatch and profile SIMD16 and memory reuse](v3d-p25.md)
- [Run a native CSD job through MMIO, GPU page tables and interrupts](v3d-p3.md)
- [Build the QEMU virt device, run QTest and verify EwokOS IRQ delivery](../ports/qemu/README.md)
- [Model cache traffic, DRAM contention, dependencies and virtual-time completion](v3d-p4.md)
- [Read a trace and isolate a fault](debugging.md)
- [Reproduce validation results](validation.md)
- [Contribute changes](../CONTRIBUTING.md)
- [V3D 7.1 and kudacc image research](v3d.md)

## Source map

| Layer | GPUEMU-V1 (P0) | V3D 7.1 (P1 / P2 / P3 / P4) |
| --- | --- | --- |
| CLI | [run](../cli/main.cpp) | [run / disasm](../cli/v3d.cpp) · [replay / diff](../cli/replay.cpp) |
| Interface | [gemu.h](../include/gemu/gemu.h) · [v1.h](../include/gemu/v1.h) | [v3d.hpp](../include/gemu/v3d.hpp) · [device.h](../include/gemu/device.h) · [trace.hpp](../include/gemu/trace.hpp) · [mmio.h](../include/gemu/mmio.h) · [timing.h](../include/gemu/timing.h) · [timing.hpp](../include/gemu/timing.hpp) |
| Dispatch | [gemu.cpp](../src/gemu.cpp) · [api.cpp](../src/api.cpp) | [image.cpp](../src/v3d/image.cpp) · [device.cpp](../src/v3d/device.cpp) · [trace.cpp](../src/v3d/trace.cpp) · [mmio.cpp](../src/v3d/mmio.cpp) · [mmu.cpp](../src/v3d/mmu.cpp) · [KUDA G2D](../ports/kuda/transport.cpp) |
| Decode | [v1.cpp](../src/v1.cpp) | [decode.cpp](../src/v3d/decode.cpp) |
| Execute | [interpreter.cpp](../src/interpreter.cpp) | [execute.cpp](../src/v3d/execute.cpp) · [profile.cpp](../src/v3d/profile.cpp) · [timing.cpp](../src/v3d/timing.cpp) |
| Examples | [C11](../tests/c_smoke.c) · [V1](../examples/vector_add) | [C++20](../examples/v3d/pair_add.cpp) · [QPU](../examples/v3d/lanes.hex) · [MMIO](../examples/p3/lanes.c) |
| Tests | [unit.cpp](../tests/unit.cpp) | [v3d.cpp](../tests/v3d.cpp) · [device.c](../tests/device.c) · [trace.cpp](../tests/trace.cpp) · [mmio.cpp](../tests/mmio.cpp) · [timing.cpp](../tests/timing.cpp) · [timing.py](../tests/timing.py) |

Host buffers use [AddressSpace](../src/memory.cpp). Guest DMA uses the [V3D MMU](../src/v3d/mmu.cpp). [CTest](../tests/CMakeLists.txt) registers the shared regression suite.

The [V3D format notes](v3d.md) preserve the original research and hardware validation plan. Consult the [P1 support matrix](v3d-p1.md#support-matrix) for native instruction support.
