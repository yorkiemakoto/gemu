# GEMU 文档索引

[English](README.md) · [在线搜索文档](https://yorkiemakoto.github.io/gemu/docs/zh/) · [快速开始](../README.zh-CN.md#快速开始) · [命令行](cli.zh-CN.md) · [库接口](api.zh-CN.md) · [验证记录](validation.zh-CN.md)

先按[快速开始](../README.zh-CN.md#快速开始)运行 PTX，再用[四个目标运行同一内核](compute.zh-CN.md#选择目标)。随附程序只需 CPU。所有命令都从仓库根目录执行，默认使用 `build-release`。

## 选择后端

| 已有输入 | 推荐入口 |
| --- | --- |
| NVIDIA PTX 文本 | [使用 `ptx` 派发](cli.zh-CN.md#显式指定后端) · [理解线程束](architecture.zh-CN.md#nvidia-ptx) |
| AMDHSA 可重定位 ELF | [选择 `gfx900` 或 `gfx1030`](compute.zh-CN.md#选择目标) · [理解波掩码](architecture.zh-CN.md#amd-gcn-与-rdna-2) |
| Broadcom V3D 7.1 程序 | [运行镜像或原始 QPU 指令](v3d-p1.zh-CN.md#输入与命令) · [镜像布局](v3d.zh-CN.md) |
| 树莓派 5 捕获记录 | [离线回放](v3d-p2.zh-CN.md#离线回放) · [定位差异](debugging.zh-CN.md#捕获记录) |
| GPUEMU-V1 程序 | [文件格式与操作码](isa.zh-CN.md) · [理解归约](architecture.zh-CN.md#gpuemu-v1) |

如果手中是 `.cu` 源码，可以[用 Clang 生成 PTX 和 AMDGPU 程序](compute.zh-CN.md#复验)，或[用 kudacc 生成 V3D 镜像](v3d-p1.zh-CN.md#样本与复现)。移植内核前请核对 [PTX 和 AMDGPU](compute.zh-CN.md#指令覆盖范围)与 [V3D](v3d-p1.zh-CN.md#执行范围) 的指令支持范围。

## 运行与调试内核

| 任务 | 指南 |
| --- | --- |
| 在浏览器中查看单个线程 | [打开内核实验台](https://yorkiemakoto.github.io/gemu/?lang=zh#playground) · [构建 WebAssembly 演示](../site/README.zh-CN.md) |
| 跨架构跟踪同一线程 | [拖动线程选择器](https://yorkiemakoto.github.io/gemu/?lang=zh#explore) · [回放树莓派 5 记录](https://yorkiemakoto.github.io/gemu/?lang=zh#hardware) |
| 对照四种编译产物 | [同一份源码，四个目标](compute.zh-CN.md) · [读懂页首图](architecture.zh-CN.md#最后-64-个线程) |
| 传入自己的数据 | [手工绑定与导出](compute.zh-CN.md#自动校验与手工派发) · [C++20 客户端](api.zh-CN.md#派发已编译的内核) |
| 定位错误结果 | [PTX 和 AMDGPU 写入跟踪](debugging.zh-CN.md#跟踪最后一次写入) · [V3D 越界写入](debugging.zh-CN.md#复现一次越界写入) |
| 使用 V3D 工作组 | [屏障、原子操作与三维网格](v3d-p23.zh-CN.md) · [队列与栅栏](v3d-p2.zh-CN.md#设备与队列p21) |
| 验证 EwokOS 内核源码 | [将四个 KUDA 内核编译为 PTX 和 AMDGPU 程序](compute.zh-CN.md#验证-ewokos-kuda-源码) |

## 比较结果与开销

| 问题 | 指南与结论范围 |
| --- | --- |
| 各目标的结果都正确吗？ | [多架构核对](validation.zh-CN.md#多架构核对)逐字检查输出和前后保护区。 |
| PTX 或 AMDGPU 的指令组合如何影响成本？ | [串行模型](compute.zh-CN.md#串行成本估算)为发射步数、分支、访存指令和扇区设置权重。 |
| V3D 回放结果一致吗？ | 对照[树莓派捕获](v3d-p2.zh-CN.md)或 [KUDA 批量记录](v3d-p25.zh-CN.md#比对范围)，单独检查原子返回值的合法排列。 |
| V3D 重复访问了哪些地址？ | [统计与事件](v3d-p25.zh-CN.md#无需-sdk-的统计示例)展示给定调度顺序下的通道活动与访存复用。 |
| V3D 缓存参数如何影响开销？ | [时序模型](v3d-p4.zh-CN.md)给出模拟周期、流量与停顿，尚未用硬件周期校准。 |
| 树莓派 5 的计时覆盖了什么？ | [Q6_K 记录](v3d-p25.zh-CN.md#数据和限制)包含进程间通信和等待。另见[与模拟周期比较的限制](v3d-p4.zh-CN.md#独立核对与历史样本)。 |
| 树莓派 5 同步调用可能耗时多久？ | [调用耗时估算](v3d-p41.zh-CN.md)给出留出误差。[阶段实测](v3d-p42.zh-CN.md)涵盖状态采样区间、入口时钟和返回时间。 |

## 选择接入路径

所有后端都可使用 [C++20 派发接口](api.zh-CN.md#派发已编译的内核)。下面的路径仅适用于 V3D。

- **宿主应用**可[准备 KUDA 运行时](v3d-p24.zh-CN.md#可选主机构建)，通过 GEMU 的共享内存传输层运行 `ku*` 客户端。需要指定版本的 SDK 源码。
- **设备模型**可用 [C11 驱动 MMIO](v3d-p3.zh-CN.md)，由调用方提供内存和中断回调。只需默认构建。
- **客体驱动**需先[构建 QEMU 并运行 QTest](../ports/qemu/README.zh-CN.md)，再[启动 EwokOS](../ports/qemu/README.zh-CN.md#重建和运行客体)。解读中断结果前请查阅[虚拟时间与被拒绝的启动记录](../ports/qemu/timing.zh-CN.md)。
- **树莓派 5 真机**可在获授权的设备上[捕获一次派发](v3d-p2.zh-CN.md#在获授权的-ewokos-pi-5-上捕获)或[采集新一批 KUDA 样本](v3d-p25.zh-CN.md#在授权的-pi-上重新采集)。仓库随附的捕获记录可以离线回放。

## 验证与贡献

[主机测试与样本摘要](validation.zh-CN.md) · [贡献指南](../CONTRIBUTING.zh-CN.md) · [AI 贡献指南](../AGENTS.zh-CN.md)

## 源码导航

五个后端共用[统一 C++20 接口](../include/gemu/backend.hpp)。[同源对照示例](../examples/compute/crosscheck.cpp)运行一份源码的四种编译产物。

| 目标 | 程序 | 实现 | 测试 |
| --- | --- | --- | --- |
| PTX | [shared.ptx](../examples/compute/shared.ptx) | [解析与线程束执行](../src/compute/ptx.cpp) | [指令测试](../tests/compute.cpp) |
| GCN 和 RDNA 2 | [gfx900](../examples/compute/shared-gfx900.elf) · [gfx1030](../examples/compute/shared-gfx1030.elf) | [ELF 加载](../src/compute/amd_image.cpp) · [解码](../src/compute/amd_decode.cpp) · [波执行](../src/compute/amd.cpp) | [指令测试](../tests/compute.cpp) |
| 共用部分 | [生成样例](../examples/compute/generate.py) · [摘要](../examples/compute/SHA256SUMS) | [派发](../src/compute/backend.cpp) · [命令行](../cli/compute.cpp) | [输出和成本校验](../tests/compute.py) · [KUDA](../examples/compute/kuda.py) |

| 层次 | GPUEMU-V1 | V3D 7.1 |
| --- | --- | --- |
| CLI | [run](../cli/main.cpp) | [run / disasm](../cli/v3d.cpp) · [replay / diff](../cli/replay.cpp) · [timing](../cli/timing.cpp) |
| 接口 | [gemu.h](../include/gemu/gemu.h) · [v1.h](../include/gemu/v1.h) | [v3d.hpp](../include/gemu/v3d.hpp) · [device.h](../include/gemu/device.h) · [trace.hpp](../include/gemu/trace.hpp) · [mmio.h](../include/gemu/mmio.h) · [timing.h](../include/gemu/timing.h) · [profile.hpp](../include/gemu/profile.hpp) · [timing.hpp](../include/gemu/timing.hpp) |
| 派发 | [gemu.cpp](../src/gemu.cpp) · [api.cpp](../src/api.cpp) | [image.cpp](../src/v3d/image.cpp) · [device.cpp](../src/v3d/device.cpp) · [trace.cpp](../src/v3d/trace.cpp) · [mmio.cpp](../src/v3d/mmio.cpp) · [mmu.cpp](../src/v3d/mmu.cpp) · [KUDA G2D](../ports/kuda/transport.cpp) |
| 解码 | [v1.cpp](../src/v1.cpp) | [decode.cpp](../src/v3d/decode.cpp) |
| 执行 | [interpreter.cpp](../src/interpreter.cpp) | [execute.cpp](../src/v3d/execute.cpp) · [profile.cpp](../src/v3d/profile.cpp) · [timing.cpp](../src/v3d/timing.cpp) |
| 示例 | [C11](../tests/c_smoke.c) · [V1](../examples/vector_add) | [C++20](../examples/v3d/pair_add.cpp) · [QPU](../examples/v3d/lanes.hex) · [MMIO](../examples/p3/lanes.c) |
| 测试 | [unit.cpp](../tests/unit.cpp) | [v3d.cpp](../tests/v3d.cpp) · [device.c](../tests/device.c) · [trace.cpp](../tests/trace.cpp) · [mmio.cpp](../tests/mmio.cpp) · [timing.cpp](../tests/timing.cpp) · [timing.py](../tests/timing.py) |

主机缓冲区使用 [AddressSpace](../src/memory.cpp)，客体 DMA 使用 [V3D MMU](../src/v3d/mmu.cpp)。由 [CTest](../tests/CMakeLists.txt) 注册回归测试。
