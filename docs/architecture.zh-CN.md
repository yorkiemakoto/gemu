# 架构与执行流程

[文档索引](README.zh-CN.md) · [English](architecture.md) · [库接口](api.zh-CN.md)

两个后端都在 CPU 上逐组执行。一个**向量（wave）**包含 16 条共享程序计数器（PC）的通道。一个向量执行一个指令字计**一步（step）**，双发射也只计一步。CLI 每轮（pass）派发一次，逐轮累加统计，并把剩余步数预算传到下一轮。

```text
V1 text ------> load -> gemu_dispatch -> v1::decode -> execute

KFAT / KVD7 --> bind --+
Raw QPU words ---------+-> Program -> run -> decode -> Group::advance

.gemutrace -> bind_cl -> BOs + CSD -> submit -> wait -> decode -> Group::advance

MMIO -> CFG0 snapshot -> step -> Group::advance -> GPU MMU -> guest DMA
```

两种 ISA 的指令字都是 64 位，编码各自独立，共用带范围检查的内存实现和 C 接口错误处理。CLI 显式选择后端，负责生成输入、多轮派发和独立校验。

## GPUEMU-V1

1. [CLI](../cli/main.cpp) 从首行读取输出形状与校验方式，生成 `A[i] = i + 1` 和 `B[i] = 2*i + 3`。槽 0、1 绑定输入，槽 2 绑定输出。
2. [gemu_dispatch](../src/gemu.cpp) 转发给 [C ABI 实现](../src/api.cpp)，由后者复制派发参数。[解码器](../src/v1.cpp) 在首次写入前检查所有指令，包括不会执行的分支路径。
3. [解释器](../src/interpreter.cpp) 每组启动一个向量，每条通道有 16 个清零的寄存器。末组仅启用有效线程，`MASK` 可以进一步关闭通道。按通道号升序写入，同一地址以最后一次活跃写入为准。
4. `elements` 为每个输入返回一个结果。`groups` 为每组写出一个部分结果，CLI 将它作为下一轮的槽 0，重复执行同一份代码直到只剩一个值。CPU 参考计算不提供中间结果。

[reduce_sum](../examples/reduce_sum) 取 17 个线程时，首轮两组写出 136 和 17，末轮写出 153。三组各执行十条指令，包含 `END`。校验时逐项比较低 32 位，checksum 则是所有输出字的 64 位和。

## V3D 7.1

1. [CLI](../cli/v3d.cpp) 读取原始 QPU 字或按名称精确选取镜像入口。[绑定器](../src/v3d/image.cpp) 校验容器、展开 uniform 并设置组数和组大小。反汇编路径只需 `extract` 和逐字解码，无需启动内核。
2. [run](../src/v3d/execute.cpp) 映射借用的缓冲区，检查派发形状并[预解码](../src/v3d/decode.cpp)整个入口。[P2.3 调度器](v3d-p23.zh-CN.md)交错执行组内 `ceil(local_size / 16)` 个波。每个向量重新初始化寄存器、谓词、uniform 游标和 TMU 队列。超出逻辑长度的线程由内核自行屏蔽。
3. 两个 ALU 槽读取旧状态。取完信号输入后依次提交 ADD、MUL 和信号结果。相对分支有三条延迟槽，线程结束有两条。具体限制见[支持矩阵](v3d-p1.zh-CN.md)。
4. 原始代码或手工绑定的程序运行后打印缓冲区与 `OK`。指定 `--check` 后 CLI 配置已知的参数布局，执行内核并比较全部输出。`chunk_sum` 的**一次调用**顺序处理至多 16 个输入。每组 128 个调用，默认三轮每轮只需一组，共执行 24 个向量。

[P2 设备路径](v3d-p2.zh-CN.md)用独立的队列管理映射。等待 Fence 时，设备从提交时保留的 BO 读取代码和 uniform，再进入同一个 QPU 解释器。

[P3](v3d-p3.zh-CN.md) 复用同一 CSD 解码和工作组调度器。CFG0 仅保存寄存器快照。每次步进都保留当前工作组、波、发射进度和待写 TMU 数据，按需通过页表读取指令和 uniform。最后一次 DMA 写入成功后才锁存完成中断。复位丢弃待写数据并使旧调度令牌失效。

[P4](v3d-p4.zh-CN.md) 可选地用同一组解码操作数、掩码和 TMU 地址安排发射与完成时刻。各波分别维护就绪状态，驻留组共享缓存标签和 DRAM 总线。MMIO 采用虚拟时间后，待提交操作须到期才能生效，且须到达最后模拟周期才能报告完成。

## 错误边界

[AddressSpace](../src/memory.cpp) 检查字节范围、溢出与字对齐。V1 访存不能越过绑定槽地址所在的区间。QPU 指令自行提供 32 位 GPU 地址。两者遇错立即停止，已提交的写入保留。复现方法见[跟踪与排错](debugging.zh-CN.md)。
