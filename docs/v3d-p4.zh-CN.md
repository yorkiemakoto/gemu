# V3D 7.1 缓存、带宽与流水线时序

[文档索引](README.zh-CN.md) · [English](v3d-p4.md) · [性能分析](v3d-p25.zh-CN.md) · [MMIO](v3d-p3.zh-CN.md) · [QEMU](../ports/qemu/README.zh-CN.md)

时序模型用整数周期估算每次派发的成本。**参数未经真机校准。** 可以在给定假设下研究局部性、资源争用与依赖。默认仍走原有功能模拟路径。MMIO 启用时序后，虚拟时间决定 DMA 写入何时可以提交、设备何时可以报告完成。

如需估算含进程间通信和等待的时间，参见[树莓派 5 同步调用校准](v3d-p41.zh-CN.md)。该选项保留这里的周期计数和设备完成时刻。

## 运行一次冷缓存和一次暖缓存

按[快速开始](../README.zh-CN.md#快速开始)完成构建，从仓库根目录执行，报告文件请使用新路径。只有下方读取 JSON 的命令需要 Python 3。

```sh
b=build-release
ctest --test-dir "$b" -R 'timing|packets' --output-on-failure
"$b/tests/mmio_c11" examples/v3d/lanes.bin --timing
"$b/gemu" diff examples/p2/pi.gemutrace --timing "$b/pair-p4.jsonl" \
  --timing-repeat 2 --timing-set keep_cache=1 --profile "$b/pair-p25.jsonl"
python3 -c 'import json,sys
for row in map(json.loads, open(sys.argv[1])):
    print(row["repetition"], row["cycles"], row["l1"]["misses"])' "$b/pair-p4.jsonl"
```

预期看到 `1 15656 189` 和 `2 3371 0`。对这组输入，保留缓存标签消除了冷未命中。模拟周期改变，功能结果相同。接下来更换工作负载。

```sh
b=build-release
"$b/gemu" v3d run examples/v3d/kernels.v3d --entry matrix_bias --check gemm \
  --size 17 --timing "$b/matrix-p4.jsonl"
"$b/gemu" v3d run examples/v3d/lanes.bin --uniform 0x1004 --buffer 0x1004:16 \
  --timing-set dram_outstanding=1 --timing "$b/cross-p4.jsonl"
```

| 作业 | 功能核对 | 模拟周期 | 逻辑字节 | L1 事务 | DRAM 读 / 写字节 |
| --- | --- | ---: | ---: | ---: | ---: |
| [pair_add](../examples/p2/pi.gemutrace)，冷缓存 | 1003 个和、21 个保护字与 Pi 一致 | 15,656 | 12,036 | 251 | 12,096 / 0 |
| 相同输入，暖缓存 | 同样发射 2099 次 | 3,371 | 12,036 | 251 | 0 / 0 |
| [matrix_bias](../examples/v3d/kernels.cu)，17×5，深度 7 | 85 个 FP32 输出与 CPU 一致 | 4,903 | 5,440 | 150 | 1,152 / 0 |
| [lanes](../examples/v3d/lanes.hex)，偏移 4 字节，DRAM 并发上限 1 | 16 个通道编号 | 198 | 64 | 2 | 128 / 0 |

地址对齐的 C11 示例在第 114 周期完成。写未命中时采用写分配，先读入整行。这几项小作业完成时脏数据仍驻留在缓存，模拟的 DRAM 写流量为零。功能内存路径仍会写入所有实际输出。

### 解读 JSONL

`v3d run`、`replay` 和 `diff` 均支持 `--timing NEW_JSONL`。每次成功执行写一行，含模型版本、完整配置、调度、入口、从 1 开始的派发及重复序号、波数和计数器。`--timing-repeat N` 用相同初始字节重复执行每个作业 1 至 1000 次。只有最后一次向后续轮次、文本跟踪、输出转储及 [性能分析](v3d-p25.zh-CN.md) 统计提供结果。各次使用相同的剩余指令上限。`keep_cache=1` 时，以同一虚拟地址执行的后续轮次也会继承标签和脏位。执行失败不会写完成记录。执行成功后的输出对比仍可能发现差异。

- `cycles` 等于 `issue_cycles` 与五项互斥的 `stall_*` 之和。`bottleneck` 取占比最大的项，并列时按发射、依赖、流水线、访存、屏障、排空的顺序选取。归因只解释当前运行。可单独改变一项配置再运行，验证改进假设。
- `loads`、`stores`、`atomics` 按 P2.5 规则统计访问的 4 字节对齐字。`logical_bytes` 对一次原子读改写只计一次。`shared_words` 为其中的组内私有访问。`packets` 统计 TMUA/TMUAU 请求和标量 UNIFA 读取。`transactions` 是合并后对全局地址的 L1 探测次数。`transaction_bytes` 将探测次数乘以行宽，表示包含命中的缓存行覆盖量。
- 每级分别报告命中、未命中、合并、替换和脏行写回。命中率等于命中数除以全部探测数，无探测时取零。访问尚在填充的缓存行会合并请求并等待。L2 读取对应 L1 填充，L2 写入对应 L1 写回。DRAM 统计外部填充和 L2 脏行替换。模型带宽为外部读写总字节除以作业周期。
- `dram_busy_cycles` 统计数据总线占用周期。`dram_queue_cycles` 累加各请求在传输之前扣除固有延迟的等待时间。等待允许重叠，总和可能超过作业周期。`dram_peak` 是最大在途请求数。`dual_issues` 统计两个槽位都有活动通道的指令字，`overlap_issues` 统计另一个波有在途访存时发射的指令字。以上仅供诊断，计入总周期会造成重复计算。

若两轮冷未命中数相同，请核对 `keep_cache=1`，确保在同一条命令中重复运行。时序行宽用 `line_bytes` 设置，`--line-size` 仅影响统计。

## 模型假设与参数

用多个 `--timing-set KEY=N` 设置不同参数，值为十进制无符号整数。未知字段与越界值会报错。[默认值](../src/v3d/timing.cpp) 供复现实验。64 字节行能容纳 16 个相邻字，与 [P2.5 分析](v3d-p25.zh-CN.md)的默认值一致。两级容量用于区分大小工作集。递增的服务延迟以及每行默认 4 个数据节拍，便于在短程序中观察争用。标称 1 GHz 使每个模拟周期对应 1 纳秒。这些选择不能推断 Pi 的频率、缓存组织或延迟。P2.5 的 `--line-size` 保持独立。

| 参数 | 默认值 | 含义与范围 |
| --- | --- | --- |
| `clock_mhz`、`keep_cache` | 1000，0 | 1 至 10000 MHz，仅供换算。0 表示每次派发清空，1 表示保留 |
| `line_bytes` | 64 | 两级共用，4 至 4096 字节，取 2 的幂 |
| `l1_sets`、`l1_ways`、`l2_sets`、`l2_ways` | 64，4，512，8 | 16 KiB 和 256 KiB。组数取 2 的幂，1 至 32 路，每级最多 1048576 行 |
| `l1_latency`、`l2_latency`、`dram_latency` | 3，12，80 | 各级额外的查找和外部服务周期 |
| `dram_bytes_per_cycle`、`dram_outstanding` | 16，8 | 共享读写总线，每周期 1 至 4096 字节，同时处理 1 至 256 行 |
| `add_latency`、`mul_latency`、`sfu_latency` | 2，3，8 | ADD、MUL 和特殊函数的结果可用延迟 |
| `add_interval`、`mul_interval`、`sfu_interval` | 1，1，4 | 同一单元两次使用的最小间隔 |
| `shared_latency`、`atomic_latency`、`barrier_latency` | 2，4，6 | 组内私有访存包、每个原子通道的额外开销、每轮屏障释放 |

所有延迟和间隔均为 1 至 1000000 周期。作业使用 64 位相对时钟。`modeled_us = cycles / clock_mhz`。

### 执行顺序

[执行器](../src/v3d/execute.cpp)向[模型](../src/v3d/timing.cpp)提供解码后的操作数、发射前谓词和活动掩码。直接执行、BO 回放和客体 CSD 都沿用各自实际执行的指令、TMU 地址、分量宽度和控制流。入口名不参与成本判断。

1. 每次驻留一个工作组。共享的顺序发射流沿用原来的正向 8 条或反向 64 条调度量子。每次发射接受一个 QPU 字，包括双槽位、信号、分支、延迟槽与 NOP。独立指令和后续波可以与在途操作重叠。队首指令停顿会阻止后续发射，没有绕过队首的就绪波调度。
2. 逐波跟踪各寄存器通道、保守地视为一对的标志位、MULTOP/UMUL24 状态、TMUD、UNIFA 和 TMU 响应队列。依次检查写后读、通道重叠的写后写、单元可用性和访存就绪。各项只累加额外等待区间。RECIP、RSQRT、LOG、EXP 同时占用 SFU。普通 uniform 信号下一周期可用。标量 UNIFA 会阻塞当前波，直至数据返回。
3. 地址结果就绪时发起 TMU 请求。先遍历分量，再按从低到高的顺序遍历活动通道。同一包的普通访问按行合并，包括重复地址及重叠的向量分量，按首次访问顺序预留每个不同行。读取在整包完成时放行所有分量。存储在下一个提交点等待。TMUWT 等待本波此前的访存。原子通道逐一串行处理，不合并，到包完成时按序执行实际读改写。仅主机支持的组内私有窗口绕过两级缓存。
4. 两级均采用非包含式组织，以 GPU 虚拟行号对组数取模，使用 LRU、写分配和写回。每级每周期接收一次探测，按预留顺序处理。替换在途行需等待填充，脏行先写回再填充新行。L1 整行写回可直接在 L2 分配，无需读取旧内容。选择最早空闲的 DRAM 槽，并列时选最小编号。每个 FIFO 请求在固有延迟及 `ceil(line_bytes / dram_bytes_per_cycle)` 个传输周期内占用一个槽。两个方向共享一条总线。
5. 全组屏障或工作组结束时，先等在途访存，再等剩余 ALU 结果。排空只统计尚未被覆盖的尾部时间。每轮共同屏障增加一次释放延迟。缓存标签不保存实际数据。复位或失效会丢弃脏位等元数据，不额外模拟流量。

未建模项包括指令和普通 uniform 流量、页表遍历、存储体及行缓冲效应、实际缓存一致性、按范围刷新的成本、多 QPU 分配、动态调频、固件、主机启动、IPC 和 IRQ 投递延迟。[P3 标识寄存器](v3d-p3.zh-CN.md)不能决定调度模型。不同虚拟地址指向同一物理位置、回放时重定位地址都可能影响模拟局部性。指令与故障范围沿用 [P1](v3d-p1.zh-CN.md) 和 [P2.3](v3d-p23.zh-CN.md)。

## 主机与虚拟时间接口

[C++20 会话](../include/gemu/timing.hpp)通过 `Timing::run` 接收绑定后的程序，通过 `Timing::replay` 接收派发。无效配置或执行故障抛出异常，失败会清空时序状态。同一会话串行调用。若无关工作负载复用相同地址，应先复位。

```cpp
#include <array>
#include <gemu/timing.hpp>

auto measure(const gemu::v3d::Dispatch &job) {
    auto config = gemu_timing_default();
    config.keep_cache = 1;
    gemu::v3d::Timing timing(config);
    timing.replay(job);
    auto cold = timing.stats();
    timing.replay(job);
    auto warm = timing.stats();
    timing.reset();
    return std::array{cold.cycles, warm.cycles};
}
```

[C11 MMIO](../include/gemu/timing.h) 用法见[可运行客户端](../examples/p3/lanes.c)和 [QEMU 适配层](../ports/qemu/README.zh-CN.md)。

1. 复制 `gemu_timing_default()`，修改字段，用 `gemu_timing_validate` 校验，再在设备空闲时调用 `gemu_mmio_set_timing`。传入空配置指针恢复功能步进。时序模式拒绝 `gemu_mmio_step`。
2. CFG0 写入成功后保存虚拟起点和提交令牌。从零开始调用 `gemu_mmio_advance(dev, token, elapsed_cycles, budget, &next)`。指令预算须为正。已过周期自提交起算，不能倒退。将已过纳秒数乘以 MHz 再除以 1000，向下取整，使用足够宽的中间值。
3. 出错或返回 `UINT64_MAX` 时停止。若 `next <= elapsed_cycles`，在相同虚拟时刻继续。否则在起点加 `ceil(next * 1000 / clock_mhz)` 纳秒处调度。迟到的回调可以追赶进度。读寄存器和查询均不推进作业。过期令牌无效果。复位或销毁时取消外部定时器。
4. 按需取指。加载在发射时读取实际数据，响应到期才放行。存储在发射时检查权限，到期后才能提交。即使一条指令跨多次调用，仍保持 DMA 顺序。最后一次 DMA 成功且到达最终模拟时刻，才能更新完成数、置 DONE 和拉起未屏蔽的 IRQ。故障保留此前的写入，放弃待提交操作，不置 DONE。复位还会清除缓存状态及待处理事件，并保留时序配置。空闲时写页表基址、清除 L2 或刷新和清理 L2T 均丢弃两级标签。
5. `gemu_mmio_timing` 返回当前或最近作业的计数。执行中游标可能已指向下一事件。只有到达 `GEMU_MMIO_COMPLETE` 后才能把 `cycles` 当作最终时长。

## 独立核对与历史样本

[手算测试](../tests/timing.cpp)中，EIDX 在周期 0 发射，移位在 2，TMUA 在 4，地址在 6 就绪。冷行在 6 + 3 + 12 + 80 + 4 = 105 返回。LDTMU 加六条结束序列指令后，作业在 **112** 完成。偏移 4 字节需两行，在 **116** 完成。只有一个 DRAM 槽时为 **196**。[CLI 测试](../tests/timing.py)用独立的每组最近访问栈核对 300 个请求。[设备测试](../tests/mmio.cpp)与功能执行对比每次 DMA 的地址和方向，覆盖三种预算、完成前一周期、故障、旧令牌，以及原子包和存储包仍待提交时复位。

对照历史 Q6_K 结果时，先用本版本代码、两版固定镜像与 KUDA 执行 [P2.5 恢复与批量验证命令](v3d-p25.zh-CN.md)，再运行[离线比较](../examples/p4/compare.py)。

```sh
python3 -B examples/p4/compare.py build-p25-full-rel/gemu build-p25-report build-p4-comparison
```

脚本核对记录摘要，逐份对比每个存档的 16 项时序回放输出、统计与功能回放。[A](../examples/p25/a/check.log) 和 [B](../examples/p25/b/check.log) 的 Q6_K 调用形状相同，均为 17×512，一个组含 128 个调用，模拟发射 32428 次。模型冷缓存为 48734 周期，第二次保留 147 行后为 46040 周期。每份真机样本包含一次预热和 15 次同步重复，计时器频率为 54 MHz。

| 样本 | Pi 历史同步调用中位数（微秒） | 模拟暖缓存（微秒，1 GHz） | 模拟值 / 中位数 − 1 |
| --- | ---: | ---: | ---: |
| A | 96.556 | 46.040 | −52.32% |
| B | 171.222 | 46.040 | −73.11% |

真机计时包含 G2D、IPC、等待与读计时器开销。没有独立观测 GPU 时间、硬件缓存状态和工作频率。模型在重定位后的虚拟地址上回放相同输入字节。百分比展示的是两个计时范围之间的差距，不能据此判断 GPU 周期精度或推断加速比。
