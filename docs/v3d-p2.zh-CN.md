# V3D 设备、Pi 5 捕获与回放

[文档索引](README.zh-CN.md) · [English](v3d-p2.md) · [QPU 指令](v3d-p1.zh-CN.md) · [验证记录](validation.zh-CN.md)

[随附记录](../examples/p2/pi.gemutrace)包含一次真实的 EwokOS 计算提交。2026-12-31，Raspberry Pi 5、arm64 Mac 上的 GEMU 与独立 CPU 参考的 **1003 个 FP32 加法结果逐位一致**。两端的 21 个尾部保护字均保持原值。该结论只覆盖一份原生入口、一种派发形状和一组输入。

## 离线回放

按[快速开始](../README.zh-CN.md#快速开始)构建后，在仓库根目录执行。只有最后一条命令需要 Python 3.8+。前两条使用随附捕获，无需 SDK 或 SSH 连接。

```sh
./build-release/gemu replay examples/p2/pi.gemutrace
./build-release/gemu diff examples/p2/pi.gemutrace --trace 2>build-release/dispatch.log
python3 examples/p2/verify.py ./build-release/gemu
```

```text
OK replay arch=71 entry=pair_add source=ewokos-g2d relocated=3 groups=8 waves=64 steps=2099 output_words=1024
PASS diff arch=71 entry=pair_add source=ewokos-g2d relocated=3 groups=8 waves=64 steps=2099 output_words=1024 bitwise=yes
```

`replay` 强制换址后执行记录中的代码。`diff` 还会按文件中的可写 BO 顺序，逐个比较每个 BO 内的字。两条命令均支持 `--dump NEW_FILE`，将所有可写 BO 的字节依次写入新文件。`--trace` 在标准错误流打印地址映射、重建的 CSD 字、展开后的 uniform、指令和访存。成功返回 0，文件、捕获或执行错误返回 1，发现差异返回 2。已存在的输出文件不会被覆盖。

[verify.py](../examples/p2/verify.py) 核对镜像摘要、绑定、状态、每个输入及初始保护值。脚本用双精度计算捕获的二进制分数之和，再一次性转成 FP32。它把 Pi 和 GEMU 的字节与参考值对比，然后**仅在临时副本中**翻转期望输出第 997 个字（从零计）的最低位。原记录和第二次 GEMU 输出必须保持不变。本次负例返回 2。

```text
mismatch bo=2 index=997 expected=0x41560001 actual=0x41560000
last GEMU writer thread=997 group=7 wave=6 lane=5 pc=25 word=0x3808318c3803f00c store address=0x40004f94 value=0x41560000
```

校验脚本自身应退出 0，末行显示 `negative_exit=2 replay_unchanged=yes original_unchanged=yes`。排查自己的差异时，可[核对写入者和映射](debugging.zh-CN.md#捕获记录)。

PC 是从零开始的 QPU 指令序号。线程号按线性组序（X 最快）与组内索引计算。诊断时以相同提交再次执行，监视差异地址，定位最后一次 GEMU 写入。若该字从未写入，会明确报告。事件来自解释器，板端捕获层无法观测通道或 PC。

## 设备与队列（P2.1）

接口见 [device.h](../include/gemu/device.h)，完整客户端见 [C11 测试](../tests/device.c)。用 C++ 链接器链接 `gemu_lib`。[device.cpp](../src/v3d/device.cpp) 调用与独立执行相同的 [QPU 解释器](../src/v3d/execute.cpp)。

缓冲区对象（BO）保存 GPU 可见的字节。计算着色器派发（CSD）描述作业。接入前先试运行队列客户端，成功时退出 0。

```sh
./build-release/tests/device_c11 examples/v3d/lanes.bin
```

1. 将 `gemu_v3d_device()` 传给 `gemu_v3d_create`。每个上下文独享 32 位地址空间、256 MiB BO 预算和先进先出队列。同一上下文上的调用需串行化。
2. `gemu_bo_alloc` 接收非零字节地址、长度与 GPU 读写执行权限。地址和长度均须为 4 的倍数。BO 初始清零。映射后由主机独占，在释放或提交前解除映射，此后指针失效。代码需要执行权限，uniform 需要读权限，TMU 访存检查权限与边界。
3. `gemu_submit_csd` 复制描述符并保留全部当前映射。释放未映射到主机的 BO 后，句柄立即失效。即使随后复用地址，队列仍保留原存储并计入预算。共享 BO 时后续任务可见前序写入。只要队列仍引用 BO，主机映射就会失败。
4. `gemu_fence_query` 仅查询待执行、完成或失败状态。`gemu_fence_wait` 依序执行到指定 Fence，返回该任务的状态，允许重复等待。描述符、指令和访存错误在等待时报告。失败前的写入保留，后续任务仍可执行。查询可获得错误文本以及已执行的步数和波次数。`gemu_last_error()` 有效至同一线程下一次返回状态的调用。
5. 用 `gemu_fence_free` 释放已完成或失败的 Fence。销毁上下文将取消待执行任务并释放存储。同步观察回调及用户数据必须保持有效直至等待结束，回调不可重入上下文。

### CSD 解释

八个 `cfg` 字使用 V3D 7.1 QUEUED_CFG 编码。代码和 uniform 的**字节长度**、步数限制（默认 10000000）与回调属于 GEMU 元数据。位域见 [Linux 寄存器定义](https://github.com/torvalds/linux/blob/master/drivers/gpu/drm/v3d/v3d_regs.h)、[Mesa 位移定义](https://github.com/MisaZhu/ewokos.hardwares/blob/515ee781686b59284efb1446d0d04ea14485215a/raspi5/system/libs/v3dcompiler/mesa/src/broadcom/common/v3d_csd.h) 与 [EwokOS CSD 写入路径](https://github.com/MisaZhu/ewokos.hardwares/blob/27a13c018caadb03ac4658a2bd33cbd76ed882cd/raspi5/system/libs/videocore/src/v3d_g2d.c#L1878-L1997)。

| 字 | 支持的 CL 子集 | 重建示例（十六进制） |
| --- | --- | --- |
| 0–2 | 高 16 位为 X/Y/Z 组数，低 16 位组偏移为零。每轴 1–65535 组。 | `80000 10000 10000` |
| 3 | 位 7:0 为组大小（0 表示 256），11:8 表示每个超级组仅含一组，19:12 表示批数减一。原始 CSD 的批数向上取整，G2D 捕获要求组大小是 16 的倍数。25:20 接受 0 或最后一个超级组编号，不支持重叠。 | `7180` |
| 4 | SIMD16 批次总数，使用驱动针对修订版 ≥6 的规则 | `40` |
| 5 | 8 字节对齐的代码地址，位 2 为 NaN 传播标志（要求置位），位 1 为单段标志，位 0 为四线程标志。未模拟硬件线程调度。 | `40006005` |
| 6–7 | uniform 字节地址，随后为零 | `40008000 0` |

捕获的请求送入 [g2dd](https://github.com/MisaZhu/ewokos/blob/eaf3e9feac1b2521d320e4f9edb3dc04fc890a9b/system/gui/drivers/g2dd/g2dd.c#L2337-L2456)。[vc_cl](https://github.com/MisaZhu/ewokos.hardwares/blob/27a13c018caadb03ac4658a2bd33cbd76ed882cd/raspi5/system/libs/videocore/src/vc_cl.c) 解析 SSBO，[v3d_3d_cl_dispatch](https://github.com/MisaZhu/ewokos.hardwares/blob/27a13c018caadb03ac4658a2bd33cbd76ed882cd/raspi5/system/libs/videocore/src/v3d_3d.c#L3111-L3179) 展开 uniform 并生成任务。[新版驱动](https://github.com/MisaZhu/ewokos.hardwares/blob/515ee781686b59284efb1446d0d04ea14485215a/raspi5/system/libs/videocore/src/v3d_g2d.c#L1983-L2018) 可设置 MAX_SG_ID。回放按锁定 SDK 的实现取零。CFG4 采用锁定的 EwokOS 驱动针对修订版 ≥6 的实际写法，Linux 头文件中较通用的减一注释不适用于这条路径。无法在此层观测实际常驻程序修订版、MMIO 内容、硬件虚拟地址、硬件完成信号或时序。

## GEMUTRCE 版本 1（P2.2）

单文件记录一次小端派发，各段无填充，最多 64 MiB。计数、偏移、标志和状态均为 32 位。[读取器](../src/v3d/trace.cpp) 拒绝未知版本和来源、非法计数、重叠、地址回绕、截断、缺失输出与尾随字节。

| 文件顺序 | 内容 |
| --- | --- |
| 文件头 | 8 个 ASCII 字节 `GEMUTRCE`，随后依次为 12 个无符号字。版本 1、架构 71、来源（1 为 EwokOS G2D 客户端，2 为主机样本）、X、Y、Z、组大小、入口名字节数、镜像字节数、标量字数、BO 数、绑定数。来源由生成者声明。 |
| 程序和请求 | 入口名（1–127 个非空格可打印 ASCII 字节，无终止符）、含原生 QPU 代码的完整 KVD7 或 KFAT 镜像、0–64 个任务 uniform 字。 |
| BO | 1–8 条记录。每条依次为逻辑基址、字节数、GPU 权限（1 读、2 写、3 读写）和对应长度的提交前字节。基址和长度非零，按字对齐。 |
| 绑定 | 依 SSBO 绑定顺序存 1–8 对逻辑指针与剩余字节数。范围必须延伸到所在 BO 末尾。内部指针按字对齐，别名引用同一条 BO 记录。 |
| 状态 | 同步派发和 finish 的两个有符号返回值。非零表示捕获未成功，在回放前拒绝。 |
| 输出 | 按 BO 顺序存每个可写 BO 的完整完成后数据，含保护区。至少一个。 |

[parse_trace](../include/gemu/trace.hpp) 构造 `Dispatch` 和独立的 `expected` 数组。`replay` 只接收 `Dispatch`。分配器避开所有原始区间，并在新映射间留出空隙。每个 BO 只映射一次，绑定偏移加在新基址上。[镜像绑定器](../src/v3d/image.cpp) 展开 GPD3 QUNIFORM 类型 0（常量）、1（任务 uniform 下标）和 19（换址后的 SSBO 绑定），直接使用捕获的组数。不会猜测标量或 BO 数据中可能存在的指针。

本例的任务 uniform 为 `1003, 128`。第一路输入偏移 4 字节。逻辑基址 `0x10000, 0x20000, 0x30000` 变为 `0x40000000, 0x40002000, 0x40004000`。重建后的 uniform 流（十六进制）为 `ffff 19 80 3eb c 40000004 40002000 40004000`。逻辑地址取代共享内存标识和物理地址，权限由客户端声明。

## 在获授权的 EwokOS Pi 5 上捕获

[示例](../examples/p2/capture.c) 从 [kernels.v3d](../examples/v3d/kernels.v3d) 上传 [pair_add](../examples/v3d/kernels.cu) 的 1012 字节 GPD3 数据，编译流程见 [kudacc 复现](v3d-p1.zh-CN.md#样本与复现)。可复用的 [trace_dispatch](../examples/p2/g2d_trace.h) 接收上传所用镜像、入口、同步 CL 请求、标量视图，以及带逻辑基址和权限的去重共享内存段。调用者须提供与上传和派发一致的数据。它会记录完整内存段，请仅使用合成或可分享的数据。上传和派发直接调用 libg2dclient，未链接 CPU 算子或 KUDA 模拟器。返回非零即失败。该路径的 CL_DISPATCH 同步完成，额外的 CL_FINISH 在部分实现中为空操作。

### 准备板端工具

在 macOS 上准备 AArch64 裸机 GNU 工具（`aarch64-elf-gcc` 与 binutils）、make、OpenSSH 和常用 shell 工具。将 `EWOKOS` 设为含提交 `eaf3e9feac1b2521d320e4f9edb3dc04fc890a9b` 的本地仓库绝对路径。其 hardwares 子模块或 `HARDWARES` 指定的 Git 仓库须包含 `27a13c018caadb03ac4658a2bd33cbd76ed882cd`。构建在本地构建目录中使用独立归档。板端需有兼容的 g2dd ABI。`PI_HOST` 指向获授权的板卡，`PI_ALIAS` 为已有的受信主机密钥别名。可选变量 `PI_USER` 与 `PI_SSH_CONFIG` 指定登录用户和 OpenSSH 配置。运行前导出这些环境变量。

```sh
bash examples/p2/build-board.sh
bash examples/p2/capture.sh
```

[脚本](../examples/p2/capture.sh) 强制严格核验主机密钥，核对镜像和传输文件，只删除本次创建的板端临时文件。它会在 `build-board` 下新建本次本地目录并打印路径。将 `RUN` 设为该路径后执行对比。

```sh
python3 examples/p2/verify.py ./build-release/gemu "$RUN/pi.gemutrace"
cmp examples/p2/pi.gemutrace "$RUN/pi.gemutrace"
```

相同的记录会让 `cmp` 静默退出 0。若两份文件不同，请保留原件，先核对镜像摘要、客户端返回码、派发形状和初始保护字，再判断结果差异。来源标签本身无法认证记录。

### 实测证据

本次也用 kudacc 从仓库源码重建了 7508 字节镜像，`verify_v3d` 验证全部 4 个入口，`cmp` 确认与板测镜像一致。

在 EwokOS raspberry-pi5-2g、AArch64 16 KiB 页的板上，两次独立捕获生成完全相同的 24032 字节文件。已移除临时目录，板上 `/lib/kuda/ops.v3d` 摘要未变。两次运行均打印如下结果。

```text
g2d_version=71 CL_PROGRAM=success blob_bytes=1012
CL_DISPATCH=0 CL_FINISH=0 groups=8 local=128
PASS synchronous_dispatch=1 fallback=none
```

| 样本 | SHA-256 |
| --- | --- |
| kudacc 镜像 | `fe39a8d83c9af81efedf8ea607664246ef9e35a8d382c7c6570529cf5eb1f014` |
| 33 条原生 64 位指令 | `626aaced20820ad1eac2e490824a1a2c5c879ab8ede8881548bd4e8770b0ecd9` |
| 捕获文件 | `c023e4948da69a86a6c87e2aab5602d678bc6225c619cb83f9e6b55b9a4ec043` |
| 全部 1024 个输出字 | `b7d0b00a9325f3bb7ff54e4af3889478bb2a6fdbb92a4b7e2bc88580378a9622` |

主机将 8 × 128 个调用分为 64 个波次，解释执行 2099 步。尾部始终为 `0xdeadbeef`。[队列测试](../tests/device.c)和[记录测试](../tests/trace.cpp)另覆盖故障、地址复用、别名、15/16/17 尾块与机器码改写。多维派发、屏障、原子操作与 `--reverse` 回放见 [工作组验证](v3d-p23.zh-CN.md)。仍不支持超级组打包、G2D 共享内存分配、寄存器溢出暂存、任意内嵌指针。运行应用另见[宿主 KUDA 移植](v3d-p24.zh-CN.md)。可选的回放时序见 [时序模型](v3d-p4.zh-CN.md)。
