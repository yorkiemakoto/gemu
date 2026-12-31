# GPUEMU documentation · 文档索引

| English | 简体中文 |
| --- | --- |
| [Build and run both backends](../README.md) | [构建并运行两个后端](../README.zh-CN.md) |
| [Follow a dispatch from file to memory](en/architecture.md) | [从文件到访存的执行流程](architecture.md) |
| [Embed the C11 or C++20 library](en/api.md) | [集成 C11 ABI 与 C++20 API](api.md) |
| [Encode a GPUEMU-V1 program](en/isa.md) | [编写 GPUEMU-V1 程序](isa.md) |
| [Run QPU code and check V3D support](en/v3d-p1.md) | [运行 QPU 代码与查询 V3D 支持矩阵](v3d-p1.md) |
| [Read a trace and isolate a fault](en/debugging.md) | [读取跟踪记录与定位故障](debugging.md) |
| [Reproduce validation results](validation.md) | [复现验证结果](validation.md) |
| [Contribute changes](../CONTRIBUTING.md) | [参与开发](../CONTRIBUTING.zh-CN.md) |

## Source map · 源码导航

| Layer · 层次 | GPUEMU-V1 (P0) | V3D 7.1 (P1) |
| --- | --- | --- |
| CLI | [run](../cli/main.cpp) | [run / disasm](../cli/v3d.cpp) |
| Interface · 接口 | [gpuemu.h](../include/gpuemu/gpuemu.h) · [v1.h](../include/gpuemu/v1.h) | [v3d.hpp](../include/gpuemu/v3d.hpp) |
| Dispatch · 派发 | [api.cpp](../src/api.cpp) | [image.cpp](../src/v3d/image.cpp) |
| Decode · 解码 | [v1.cpp](../src/v1.cpp) | [decode.cpp](../src/v3d/decode.cpp) |
| Execute · 执行 | [interpreter.cpp](../src/interpreter.cpp) | [execute.cpp](../src/v3d/execute.cpp) |
| Examples · 示例 | [C11](../tests/c_smoke.c) · [V1](../examples/vector_add) | [C++20](../examples/v3d/pair_add.cpp) · [QPU](../examples/v3d/lanes.hex) |
| Tests · 测试 | [unit.cpp](../tests/unit.cpp) | [v3d.cpp](../tests/v3d.cpp) |

Both engines use [AddressSpace](../src/memory.cpp) for checked memory access. [CTest](../tests/CMakeLists.txt) registers the shared regression suite.

两个后端共用 [AddressSpace](../src/memory.cpp) 检查访存范围，由 [CTest](../tests/CMakeLists.txt) 注册回归测试。

The [historical V3D format notes](v3d.md) preserve the original research and hardware validation plan in Chinese. Consult the P1 support matrix for current behavior.

[V3D 镜像格式调研](v3d.md)保留了早期调研与真机验收计划。当前支持范围以 P1 支持矩阵为准。
