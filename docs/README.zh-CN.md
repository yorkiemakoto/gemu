# GEMU 文档索引

[English](README.md) · [快速开始](../README.zh-CN.md#快速开始) · [命令行](cli.zh-CN.md) · [库接口](api.zh-CN.md) · [验证记录](validation.zh-CN.md)

先运行[随附的向量加法内核](../README.zh-CN.md)检查构建。所有命令都从仓库根目录执行。除非指南另行配置，示例均使用 `build-release`。

## 运行与调试内核

| 任务 | 指南 |
| --- | --- |
| 对照 V3D、NVIDIA PTX、AMD GCN 和 RDNA 2 | [同一份源码，四个目标](compute.zh-CN.md) · [指令覆盖范围](compute.zh-CN.md#指令覆盖范围) |
| 运行镜像或原始 QPU 指令 | [输入与参数](v3d-p1.zh-CN.md#输入与命令) · [指令支持范围](v3d-p1.zh-CN.md#执行范围) · [镜像布局](v3d.zh-CN.md) |
| 编写整数小程序 | [GPUEMU-V1 文件格式与操作码](isa.zh-CN.md) |
| 理解一次派发 | [执行流程](architecture.zh-CN.md) · [工作组、屏障、原子操作与三维网格](v3d-p23.zh-CN.md) |
| 定位故障或错误结果 | [通道和 PC 跟踪](debugging.zh-CN.md) · [回放与差异比较](v3d-p2.zh-CN.md#离线回放) |
| 从应用调用 GEMU | [链接 C11 或 C++20](api.zh-CN.md) · [提交作业与等待栅栏](v3d-p2.zh-CN.md#设备与队列p21) |

## 比较结果与开销

| 问题 | 工具或记录 | 结论范围 |
| --- | --- | --- |
| 按给定假设估算 PTX 或 AMDGPU 的成本 | [串行成本模型](compute.zh-CN.md#串行成本估算) | 记录步数、分支和访存指令，按自定义权重估算 |
| 输出逐字一致吗？ | [树莓派捕获](v3d-p2.zh-CN.md) · [KUDA 批量差分](v3d-p25.zh-CN.md#比对范围) | 核对读回数据与保护字，单独检查原子返回值的合法排列 |
| 哪些地址被重复访问？ | [`--profile` 与 `--events`](v3d-p25.zh-CN.md#无需-sdk-的统计示例) | 特定调度下的逻辑指令、通道活动与访存复用 |
| 缓存参数如何影响开销？ | [`--timing`](v3d-p4.zh-CN.md) | 未经校准的模拟周期、流量和停顿 |
| 树莓派 5 同步调用可能耗时多久？ | [`--timing-sync`](v3d-p41.zh-CN.md) | 基于真机采样的可选估算与留出误差 |
| 同步调用的时间花在哪里？ | [树莓派 5 阶段实测](v3d-p42.zh-CN.md) | 状态采样区间、返回时间、时钟对照及独立估算 |
| 板端计时覆盖了什么？ | [树莓派 5 的 Q6_K 样本](v3d-p25.zh-CN.md#数据和限制) · [比较边界](v3d-p4.zh-CN.md#独立核对与历史样本) | 历史 G2D 同步调用，包括进程间通信和等待 |

## 选择接入路径

- **宿主应用**可[准备 KUDA 运行时](v3d-p24.zh-CN.md#可选主机构建)，通过 GEMU 的共享内存传输层运行 `ku*` 客户端。需要指定版本的 SDK 源码。
- **设备模型**可用 [C11 驱动 MMIO](v3d-p3.zh-CN.md)，由调用方提供内存和中断回调。只需默认构建。
- **客体驱动**需先[构建 QEMU 并运行 QTest](../ports/qemu/README.zh-CN.md)，再[启动 EwokOS](../ports/qemu/README.zh-CN.md#重建和运行客体)。解读中断结果前请查阅[虚拟时间与被拒绝的启动记录](../ports/qemu/timing.zh-CN.md)。
- **树莓派 5 真机**可在获授权的设备上[捕获一次派发](v3d-p2.zh-CN.md#在获授权的-ewokos-pi-5-上捕获)或[采集新一批 KUDA 样本](v3d-p25.zh-CN.md#在授权的-pi-上重新采集)。仓库随附的捕获记录可以离线回放。

## 验证与贡献

[主机测试与样本摘要](validation.zh-CN.md) · [贡献指南](../CONTRIBUTING.zh-CN.md) · [AI 贡献指南](../AGENTS.zh-CN.md)

## 源码导航

[统一 C++20 接口](../include/gemu/backend.hpp)连接[命令行](../cli/compute.cpp)与[派发层](../src/compute/backend.cpp)。可分别阅读 [PTX 解释器](../src/compute/ptx.cpp)，以及 AMDGPU 的 [ELF 加载器](../src/compute/amd_image.cpp)、[解码器](../src/compute/amd_decode.cpp)和[波执行器](../src/compute/amd.cpp)。[同源对照示例](../examples/compute/crosscheck.cpp)运行一份源码的四种编译产物。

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
