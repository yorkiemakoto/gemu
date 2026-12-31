# GEMU 文档索引

[English](README.md) · [快速开始](../README.zh-CN.md)

- [构建并运行两个后端](../README.zh-CN.md)
- [从文件到访存的执行流程](architecture.zh-CN.md)
- [集成 C11 ABI 与 C++20 API](api.zh-CN.md)
- [编写 GPUEMU-V1 程序](isa.zh-CN.md)
- [运行 QPU 代码与查询 V3D 支持矩阵](v3d-p1.zh-CN.md)
- [读取跟踪记录与定位故障](debugging.zh-CN.md)
- [复现验证结果](validation.zh-CN.md)
- [参与开发](../CONTRIBUTING.zh-CN.md)
- [V3D 7.1 与 kudacc 镜像调研](v3d.zh-CN.md)

## 源码导航

| 层次 | GPUEMU-V1 (P0) | V3D 7.1 (P1) |
| --- | --- | --- |
| CLI | [run](../cli/main.cpp) | [run / disasm](../cli/v3d.cpp) |
| 接口 | [gemu.h](../include/gemu/gemu.h) · [v1.h](../include/gemu/v1.h) | [v3d.hpp](../include/gemu/v3d.hpp) |
| 派发 | [gemu.cpp](../src/gemu.cpp) · [api.cpp](../src/api.cpp) | [image.cpp](../src/v3d/image.cpp) |
| 解码 | [v1.cpp](../src/v1.cpp) | [decode.cpp](../src/v3d/decode.cpp) |
| 执行 | [interpreter.cpp](../src/interpreter.cpp) | [execute.cpp](../src/v3d/execute.cpp) |
| 示例 | [C11](../tests/c_smoke.c) · [V1](../examples/vector_add) | [C++20](../examples/v3d/pair_add.cpp) · [QPU](../examples/v3d/lanes.hex) |
| 测试 | [unit.cpp](../tests/unit.cpp) | [v3d.cpp](../tests/v3d.cpp) |

两个后端共用 [AddressSpace](../src/memory.cpp) 检查访存范围，由 [CTest](../tests/CMakeLists.txt) 注册回归测试。

[V3D 镜像格式调研](v3d.zh-CN.md)保留了早期调研与真机验收计划。当前支持范围以 [P1 支持矩阵](v3d-p1.zh-CN.md#执行范围)为准。
