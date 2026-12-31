# GEMU documentation

[简体中文](README.zh-CN.md) · [Quickstart](../README.md)

- [Build and run both backends](../README.md)
- [Follow a dispatch from file to memory](architecture.md)
- [Embed the C11 or C++20 library](api.md)
- [Encode a GPUEMU-V1 program](isa.md)
- [Run QPU code and check V3D support](v3d-p1.md)
- [Read a trace and isolate a fault](debugging.md)
- [Reproduce validation results](validation.md)
- [Contribute changes](../CONTRIBUTING.md)
- [V3D 7.1 and kudacc image research](v3d.md)

## Source map

| Layer | GPUEMU-V1 (P0) | V3D 7.1 (P1) |
| --- | --- | --- |
| CLI | [run](../cli/main.cpp) | [run / disasm](../cli/v3d.cpp) |
| Interface | [gemu.h](../include/gemu/gemu.h) · [v1.h](../include/gemu/v1.h) | [v3d.hpp](../include/gemu/v3d.hpp) |
| Dispatch | [gemu.cpp](../src/gemu.cpp) · [api.cpp](../src/api.cpp) | [image.cpp](../src/v3d/image.cpp) |
| Decode | [v1.cpp](../src/v1.cpp) | [decode.cpp](../src/v3d/decode.cpp) |
| Execute | [interpreter.cpp](../src/interpreter.cpp) | [execute.cpp](../src/v3d/execute.cpp) |
| Examples | [C11](../tests/c_smoke.c) · [V1](../examples/vector_add) | [C++20](../examples/v3d/pair_add.cpp) · [QPU](../examples/v3d/lanes.hex) |
| Tests | [unit.cpp](../tests/unit.cpp) | [v3d.cpp](../tests/v3d.cpp) |

Both engines use [AddressSpace](../src/memory.cpp) for checked memory access. [CTest](../tests/CMakeLists.txt) registers the shared regression suite.

The [V3D format notes](v3d.md) preserve the original research and hardware validation plan. Consult the [P1 support matrix](v3d-p1.md#support-matrix) for current behavior.
