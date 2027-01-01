# 验证记录

[文档索引](README.zh-CN.md) · [English](validation.md) · [PTX 与 AMDGPU](compute.zh-CN.md#指令覆盖范围) · [V3D 支持矩阵](v3d-p1.zh-CN.md)

先完成[默认构建](../README.zh-CN.md#快速开始)。只验证某一模块时可按需[筛选测试](../AGENTS.zh-CN.md#构建与选择测试)。下文分别记录主机回归测试、树莓派 5 历史比较和客体中断投递。

## 多架构核对

| 验证内容 | 每个目标的规模 | 核对依据 |
| --- | --- | --- |
| V3D、PTX、gfx900、gfx1030 [同源对照](compute.zh-CN.md#同一份源码四个目标) | 97 次派发，18,622 个输出 | 逐位核对 FP32 参考结果、每次派发的 21 个保护字和读写计数 |
| PTX、gfx900、gfx1030 [运行 KUDA 源码的编译产物](compute.zh-CN.md#验证-ewokos-kuda-源码) | 27 次派发，12,142 个输出 | 编译 `vec_add`、`vec_mul`、`scale_f32` 和 `gemm`，独立校验输出 |
| V3D [回放树莓派 5 记录](v3d-p2.zh-CN.md) | 一次 `pair_add` 派发，1,024 个字 | 1,003 个输出与 21 个保护字均匹配 EwokOS 真机记录 |

前两项在主机 CPU 上运行，没有使用 NVIDIA 或 AMD 真机。第一项已计入 CTest 的 `compute.same_source`。第二项需要单独准备源码，在 CTest 之外运行。第三项复用历史记录。三项均未测量硬件吞吐量。

## 主机结果

可选的 [QEMU 与 EwokOS 验收](../ports/qemu/README.zh-CN.md)单独记录 QTest、客体 DMA、GIC 应答和 CPU 回退对照。下表仅统计 CTest。

macOS arm64 · Apple Clang 21.0.0 · CMake 4.5.1 · Ninja 1.13.2

| 构建 | 仓库样本 | 含两版镜像 | 两版镜像、KUDA 和 waves |
| --- | ---: | ---: | ---: |
| Release | 134/134 | 173/173 | 179/179 |
| Debug + ASan/UBSan | 134/134 | 173/173 | 179/179 |

[CTest](../tests/CMakeLists.txt) 默认构建含七项 [P3 测试](v3d-p3.zh-CN.md)和七项[时序测试](v3d-p4.zh-CN.md)。两版可选镜像分别增加 26 和 13 项。计数含 Python 3.8+ 测试。表中仅统计主机测试。另见 [Pi 5 加法对拍](v3d-p2.zh-CN.md)与[工作组实测、样本摘要及重建](v3d-p23.zh-CN.md)。尚未复验 Linux，步数无法预测 GPU 性能。

上表六套配置共通过 972 项次。另一次无 Python 的 Release 构建通过 126/126。七套构建合计通过 1,098 项次，含相同用例在不同配置下的重复运行。

[KUDA 构建与板测](v3d-p24.zh-CN.md)需要独立导出的 KUDA 源码及新编译的 `waves.v3d`。新增的五项 `kuda.*` 测试涵盖设备选择、禁止回退、原版图应用、错误恢复及逐次派发对拍。下方 CLI 覆盖数单独统计。

第六项 [P2.5 批量测试](../tests/batch.py)恢复两轮真机记录，在 GEMU 上执行、回放全部派发并运行负例。详见[构建、采集、存档摘要和计时](v3d-p25.zh-CN.md)。六套全新主机构建均通过。CTest 无需建立 SSH 连接。

## 客体中断验证结果

[QTest](../ports/qemu/README.zh-CN.md) 验证设备和 GIC，不执行客体中断处理程序。EwokOS 的严格验收还要求每个作业都有完整读回、匹配的 ISR 票号以及等待者先阻塞再被唤醒的证据。即使所有输出字都正确，也有冷启动未通过验收。

| 历史批次 | 严格通过 | 未通过 |
| --- | ---: | --- |
| [原始 v5](../ports/qemu/timing.zh-CN.md#固定次数冷启动与唤醒证据)，含早期对照组 | 21/25 | 4/25 未观测到阻塞后释放。时序模式常规输出通过 2/5，延后输出通过 4/5 |
| [插桩 wake-v5](../ports/qemu/timing.zh-CN.md#可选-wake-v5-锁内诊断) | 8/10 | 2/10 未通过。一次在阻塞前收到唤醒，另一次在提交前等待 shell 超时。时序模式通过 3/5 |

锁内跟踪只能解释其中一次插桩运行。原始四次失败的具体原因仍未查明。更早的串口混行或缺少阻塞证据的记录另计，仍未通过。诊断回放成功不会改变严格验收结果。

## 复现

最右一列使用 [KUDA 批量验证配置](v3d-p25.zh-CN.md#用本地镜像复现)。若测试数量偏少，检查配置时是否缺少 Python 或可选输入。未检测到 Python 时，默认构建注册 126 项。可先列出测试再比较。

```sh
ctest --test-dir build-release -N
ctest --test-dir build-release --output-on-failure
```

Release 见[快速开始](../README.zh-CN.md)。使用带有相应运行库的 Clang 或 GCC，在独立目录中启用地址和未定义行为检查。

```sh
cmake -S . -B build-sanitize -G Ninja -DCMAKE_BUILD_TYPE=Debug -DGEMU_SANITIZE=ON
cmake --build build-sanitize
ctest --test-dir build-sanitize --output-on-failure
```

### 外部镜像

外部镜像不随仓库分发。先把 `OPS55` 和 `OPS39` 设为对应 `ops.v3d` 文件的绝对路径，再执行下列命令。也可只传其中一个 CMake 文件选项。新建构建目录可避免沿用旧路径。

| 变量 | 内核数 | KVD7 记录长度 | KFAT SHA-256 |
| --- | ---: | ---: | --- |
| `OPS55` | 55 | 584 B | `cc20e0edacb93aa97ac535dc00dda697e688cf65751f67ea18a5d7b3cf699df9` |
| `OPS39` | 39 | 580 B | `00586f9d0213b47cfc0e86036f38fc6fb0f651b6ea1ac40bc3657e967a570498` |

```sh
cmake -S . -B build-extra -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DGEMU_EWOKOS_IMAGE="$OPS55" -DGEMU_EWOKOS_LEGACY_IMAGE="$OPS39"
cmake --build build-extra
ctest --test-dir build-extra --output-on-failure

cmake -S . -B build-extra-san -G Ninja -DCMAKE_BUILD_TYPE=Debug -DGEMU_SANITIZE=ON \
  -DGEMU_EWOKOS_IMAGE="$OPS55" -DGEMU_EWOKOS_LEGACY_IMAGE="$OPS39"
cmake --build build-extra-san
ctest --test-dir build-extra-san --output-on-failure
```

## 验证依据

| 测试 | 验证内容 |
| --- | --- |
| [`cli.timing_sync`](../tests/sync.py) | [树莓派 5 同步调用估算](v3d-p41.zh-CN.md)的输出与 P4 计数等价、非法配置、已知系数恢复、训练与留出隔离 |
| [`v3d.timing_stages`](../tests/stages.py) | [树莓派 5 时钟和阶段估算](v3d-p42.zh-CN.md)、无效样本、冻结拆分、观测边界与 P4.1 兼容性 |
| [`v3d.timing`](../tests/timing.cpp) · [`cli.timing`](../tests/timing.py) · [`abi.timing`](../examples/p3/lanes.c) · [`v3d.mmio.timing / packets`](../tests/mmio.cpp) | 手算、独立 LRU、争用、不同预算下的时序一致性、DMA 顺序与复位。`kuda.batch` 同时核对 [P2.5 存档](../examples/p4/compare.py)。 |
| [`abi.mmio`](../examples/p3/lanes.c) · [`v3d.mmio.*`](../tests/mmio.cpp) | 外部页表、非连续跨页 DMA、相同配置再提交、复位、故障、独立 IRQ 事件，以及与 Pi 和 CPU 逐位比对 1,003 项和 21 个保护字 |
| [`v3d.profile`](../tests/profile.py) · [`cli.batch_policy` 和 `kuda.batch`](../tests/batch.py) | 手算、独立复用栈、跟踪一致性、掩码和原子计数、限定输出区的容差、旧值排列、过期记录及首差异的最后写入者 |
| [`abi.device`](../tests/device.c) · [`v3d.trace_format`](../tests/trace.cpp) · [`cli.pi_reference`](../examples/p2/verify.py) | BO 生命周期、Fence、权限、格式与重定位错误、独立参考与差异定位 |
| [`compute.*`](../tests/compute.cpp) · [`cli.compute`](../tests/compute.py) | 六项主机测试涵盖目标选择、指令执行、错误与成本统计。[同源对照](compute.zh-CN.md)覆盖四个目标，每个目标 97 次派发，逐位比较 18,622 个输出，每次检查 21 个保护字。没有 NVIDIA 或 AMD 真机数据 |
| [`abi.compat`](../tests/api_compat.cpp) · [`cli.compat`](../tests/check_compat.cmake) | 新旧 C 接口共用上下文、C++ 类型兼容、两套命令的输出与错误一致 |
| [`abi.c11`](../tests/c_smoke.c) · [`unit.*`](../tests/unit.cpp) | C 链接、借用存储、区间边界、溢出、掩码、控制流、出错进度和重复执行 |
| [`cli.*`](../tests/CMakeLists.txt) | 16 和 256 附近的长度、默认校验和、改名及篡改指令、错误输入、预算和两级帮助 |
| [`v3d.*`](../tests/v3d.cpp) | 原始代码和镜像执行、双发射、谓词、延迟槽、TMU、损坏镜像、偏移哨兵和 PC 23 改写实验 |
| `v3d.barriers` · `v3d.atomics` · `v3d.workgroups` · [`cli.waves_reference`](../examples/p23/verify.py) | 分轮会合、缺失屏障、共享窗口隔离、原子权限和旧值、多维边界、两种交错及输出保护区 |
| `ewokos.*` · `legacy.*` | 两版镜像的 `vec_add` 和 `vec_mul` 都覆盖 1、4、17、128、4097、16384 个元素。偏移测试另用 1027 个值和 0、4 字节偏移。 |

[V3D 命令行校验](../cli/v3d.cpp)除下列五种激活函数外，对所有输出逐字逐位比较。计入 `fence_probe` 和 `atomic_hist`，55 核版共校验 13 个入口，39 核版校验 2 个入口。镜像解析成功不能证明其他入口计算正确。

- `scale_f32`、`gemv`、`gemm` 和 `argmax_f32_parts` 分别对应 `scale`、`gemv`、`gemm` 和 `argmax`。argmax 仅比较 1024 个分片的值与索引。GEMV 和 GEMM 的内积长度为 7，均带偏置。
- `silu`、`silu_mul`、`sigmoid_mul`、`gelu` 和 `gelu_mul` 五种激活函数以 double 计算再转 FP32，绝对误差上限为 `1e-5`。在各 4097 个元素的测试中，实测最大绝对误差为 `1.90735e-6`。

## 样本标识

随附的三份 PTX 和六份 AMDGPU ELF 均有 [SHA-256 摘要](../examples/compute/SHA256SUMS)。可用[固定版本的 LLVM 工具链复验](compute.zh-CN.md#复验)。

| 输入 | SHA-256 |
| --- | --- |
| [pi.gemutrace](../examples/p2/pi.gemutrace) | `c023e4948da69a86a6c87e2aab5602d678bc6225c619cb83f9e6b55b9a4ec043` |
| [kernels.v3d](../examples/v3d/kernels.v3d) | `fe39a8d83c9af81efedf8ea607664246ef9e35a8d382c7c6570529cf5eb1f014` |
| [lanes.bin](../examples/v3d/lanes.bin) | `60a64271b7fd3877ca4335bbb66e69d73aa5ae48728c64abe377e3e9d6ef819f` |

样本重建命令见 [P1 指南](v3d-p1.zh-CN.md)。其中的 Mesa 反汇编比对及板端资料属于历史记录。
