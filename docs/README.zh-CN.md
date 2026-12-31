# GEMU 文档索引

[English](README.md) · [快速开始](../README.zh-CN.md)

- [构建并运行两个后端](../README.zh-CN.md)
- [从文件到访存的执行流程](architecture.zh-CN.md)
- [集成 C11 ABI 与 C++20 API](api.zh-CN.md)
- [编写 GPUEMU-V1 程序](isa.zh-CN.md)
- [运行 QPU 代码与查询 V3D 支持矩阵](v3d-p1.zh-CN.md)
- [提交 CSD、捕获 Pi 5 派发、换址回放与逐位对拍](v3d-p2.zh-CN.md)
- [验证跨波屏障、原子返回值和三维坐标](v3d-p23.zh-CN.md)
- [接入 EwokOS KUDA Runtime 并对比 Mac、Pi 5 和独立 CPU 参考](v3d-p24.zh-CN.md)
- [批量差分 KUDA、定位首个差异、统计 SIMD16 和访存复用](v3d-p25.zh-CN.md)
- [通过 MMIO 运行原生 CSD、转换 GPU 地址与验证中断](v3d-p3.zh-CN.md)
- [构建 QEMU virt 设备，运行 QTest 并验证 EwokOS 中断投递](../ports/qemu/README.zh-CN.md)
- [模拟缓存流量、DRAM 争用、流水线依赖和虚拟时间完成事件](v3d-p4.zh-CN.md)
- [读取跟踪记录与定位故障](debugging.zh-CN.md)
- [复现验证结果](validation.zh-CN.md)
- [参与开发](../CONTRIBUTING.zh-CN.md)
- [V3D 7.1 与 kudacc 镜像调研](v3d.zh-CN.md)

## 源码导航

| 层次 | GPUEMU-V1 (P0) | V3D 7.1 (P1 / P2 / P3 / P4) |
| --- | --- | --- |
| CLI | [run](../cli/main.cpp) | [run / disasm](../cli/v3d.cpp) · [replay / diff](../cli/replay.cpp) |
| 接口 | [gemu.h](../include/gemu/gemu.h) · [v1.h](../include/gemu/v1.h) | [v3d.hpp](../include/gemu/v3d.hpp) · [device.h](../include/gemu/device.h) · [trace.hpp](../include/gemu/trace.hpp) · [mmio.h](../include/gemu/mmio.h) · [timing.h](../include/gemu/timing.h) · [timing.hpp](../include/gemu/timing.hpp) |
| 派发 | [gemu.cpp](../src/gemu.cpp) · [api.cpp](../src/api.cpp) | [image.cpp](../src/v3d/image.cpp) · [device.cpp](../src/v3d/device.cpp) · [trace.cpp](../src/v3d/trace.cpp) · [mmio.cpp](../src/v3d/mmio.cpp) · [mmu.cpp](../src/v3d/mmu.cpp) · [KUDA G2D](../ports/kuda/transport.cpp) |
| 解码 | [v1.cpp](../src/v1.cpp) | [decode.cpp](../src/v3d/decode.cpp) |
| 执行 | [interpreter.cpp](../src/interpreter.cpp) | [execute.cpp](../src/v3d/execute.cpp) · [profile.cpp](../src/v3d/profile.cpp) · [timing.cpp](../src/v3d/timing.cpp) |
| 示例 | [C11](../tests/c_smoke.c) · [V1](../examples/vector_add) | [C++20](../examples/v3d/pair_add.cpp) · [QPU](../examples/v3d/lanes.hex) · [MMIO](../examples/p3/lanes.c) |
| 测试 | [unit.cpp](../tests/unit.cpp) | [v3d.cpp](../tests/v3d.cpp) · [device.c](../tests/device.c) · [trace.cpp](../tests/trace.cpp) · [mmio.cpp](../tests/mmio.cpp) · [timing.cpp](../tests/timing.cpp) · [timing.py](../tests/timing.py) |

主机缓冲区使用 [AddressSpace](../src/memory.cpp)，客体 DMA 使用 [V3D MMU](../src/v3d/mmu.cpp)。由 [CTest](../tests/CMakeLists.txt) 注册回归测试。

[V3D 镜像格式调研](v3d.zh-CN.md)保留了早期调研与真机验收计划。原生指令支持范围见 [P1 支持矩阵](v3d-p1.zh-CN.md#执行范围)。
