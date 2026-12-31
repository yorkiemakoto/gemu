# QEMU 11.1.4 上的 P4 虚拟时间

[English](timing.md) · [构建、平台与客体设置](README.zh-CN.md) · [时序 API](../../include/gemu/timing.h)

在[客体运行命令](README.zh-CN.md#重建和运行客体)中使用 `-machine virt-11.1,accel=tcg,gic-version=3,gemu-v3d=on`，另加 `-global gemu-v3d.timing=on`。省略全局选项时保留功能步进。机器开关仍决定是否创建设备。两种模式共用 MMIO 窗口、MMU、仅限 RAM 的 DMA 及 CORE0/HUB 两条中断线。

用 [QTest](#在仓库根目录复验) 检查精确的虚拟时间期限，用 [EwokOS](#ewokos-v5-验收)确认中断能否唤醒阻塞中的客体进程。[原始 25 次启动](#固定次数冷启动与唤醒证据)中 **21 次严格通过，4 次未通过**。另有 [10 次插桩启动](#可选-wake-v5-锁内诊断)，**8 次严格通过，2 次未通过**。

## 选项和时钟约定

在设备实例化前以 `-global gemu-v3d.NAME=VALUE` 设置各属性。[设备](gemu-v3d.c)从链接的核心取得默认模型参数并由核心校验。无需新增客体寄存器。

| 属性 | 默认值 | 时序模式下的含义 |
| --- | ---: | --- |
| `timing` | off | 启用核心时序模型 |
| `clock-mhz` | 1000 | 每微秒的模型周期数，范围为 1–10000 |
| `budget` | 128 | 每次调用的指令上限，须为正数 |
| `dram-bytes-per-cycle` | 16 | DRAM 共享传输能力 |
| `mul-interval` | 1 | 乘法流水线最小发射间隔，单位为周期 |
| `keep-cache` | 0 | 设为 1 可跨作业保留时序标签。数据仍从客体 DMA 读取 |

接受 CFG0 时记录令牌与 `QEMU_CLOCK_VIRTUAL` 起点，首次在第 0 周期调用 `gemu_mmio_advance`。此后每次采样，传入的已过周期为 `floor((now_ns − origin_ns) × MHz / 1000)`。核心选出下个事件。若其周期 C 尚未到达，定时器到期点为 `origin_ns + ceil(C × 1000 / MHz)`。双向换算都用整数商和余数。超出有符号 64 位虚拟时间范围的到期点只记日志，停止调度，避免回绕或提前完成。

`UINT64_MAX` 表示调度结束。若下一个周期已经到达，定时器在当前采样时刻重新排队，排在该时刻已入队的事件之后。下一段沿用同一采样值。设备自身不会推进时钟。QEMU 大锁串行化 MMIO、回调与复位。QTest 每次推进时会在下一条命令前执行所有到期事件。复位取消定时器和续算，撤销两条中断，保留时序配置。此前已写入 RAM 的数据仍然有效。

## 在仓库根目录复验

先准备[构建依赖](README.zh-CN.md#在仓库根目录构建和运行-qtest)。若已构建当前版本，可复用目录并跳过构建命令。[构建脚本](build.sh)将 PIC 库、系统模拟器、时序头文件、设备及补丁的 SHA-256 写入 `logs/link.sha256`。

```sh
Q=build-p4-qemu
./ports/qemu/build.sh "$Q"
(cd "$Q" && shasum -a 256 -c logs/link.sha256)
ctest --test-dir "$Q/gemu" --output-on-failure
python3 -B ports/qemu/qtest.py "$Q/obj/qemu-system-aarch64" --logs "$Q/logs"
python3 -B ports/qemu/qtest_timing.py --build "$Q"
```

[时序 QTest](qtest_timing.py) 运行同一次构建的 C11 lanes 和 C++ MMIO pair 用例取得参考周期。它独立检查各虚拟到期点，覆盖完成前 1 纳秒、单指令预算、同一纳秒多个事件及有符号时钟上限。还检查 DMA 期间复位、退役前 1 纳秒更换作业、屏蔽 DONE、解屏蔽后补送、屏蔽时 W1C 以及写入 512 字后仅触发 HUB 的故障。

| 实测用例 | 模型周期 | 到 DONE 的虚拟纳秒 |
| --- | ---: | ---: |
| 16 个通道，1000 / 333 / 2500 MHz | 114 | 114 / 343 / 46 |
| 16 次原子递增，1000 MHz | 218 | 218 |
| 最后一个延迟槽执行存储，1000 MHz | 108 | 108 |
| 冷缓存 pair_add，1000 MHz | 15656 | 15656 |
| 仅改为 DRAM 每周期 1 字节 | 26996 | 26996 |
| 仅改为乘法发射间隔 8 | 16603 | 16603 |
| 保留标签，更换 B 后第二次执行 pair_add | 3371 | 3371 |

[整包操作用例](../../tests/mmio.cpp)的目标是同一个字。16 次写入对原子递增在第 211 纳秒可见，对末条存储在第 108 纳秒可见。QTest 重放各边界，逐次核对写入顺序，另在可见前 1 纳秒取消作业。取消后未写 RAM，也未通知完成。冷缓存 pair 的 L1 未命中次数为 189，保留标签后为 0，仍然读到变化后的输入。这些都是未经硬件校准的模型结果。

## EwokOS v5 验收

复用原 v5 目录或按[客体构建说明](README.zh-CN.md#重建和运行客体)生成镜像，将 `G` 设为这些目录的父目录。脚本使用独立快照，比较运行前后的内核和磁盘哈希，日志写入 `$Q/logs`。跟踪内容请勿公开。

两种模式请分别执行。函数在每种模式内遇到首个失败配置即停止。若需保留失败在内的完整计数，请用下文固定次数的启动测试。

```sh
G="$Q/ewokos"
python3 -B ports/qemu/guest/check.py "$G"
check_v5() {
    python3 -B ports/qemu/accept.py "$G/native-v5" --build "$Q" --test all "$@" &&
    python3 -B ports/qemu/accept.py "$G/native-v5" --build "$Q" --test pair "$@" &&
    python3 -B ports/qemu/accept.py "$G/native-v5" --build "$Q" --test kuda "$@" &&
    python3 -B ports/qemu/accept.py "$G/native-v5" --build "$Q" --test bounds "$@" &&
    python3 -B ports/qemu/accept.py "$G/masked-v5" --build "$Q" --test masked "$@" &&
    python3 -B ports/qemu/accept.py "$G/masked-v5" --build "$Q" --test kuda-masked "$@" &&
    python3 -B ports/qemu/accept.py "$G/second-v5" --build "$Q" --test kuda-second "$@"
}
check_v5
check_v5 --timing
python3 -B ports/qemu/accept.py "$G/native-v5" --build "$Q" --test pair --timing --clock-mhz 333 --budget 1
```

要核验已有的时序 pair 或 KUDA 记录，给 [verify.py](verify.py) 和 [reject.py](reject.py) 传入相同的时序参数。后者先核验原件，再测试损坏副本，覆盖事件缺失、过早完成、周期换算错误、错误的缓存计数及 [P3 负例](README.zh-CN.md#证据与边界)。

```sh
RUN=$(python3 -B ports/qemu/boot.py "$G/native-v5" --build "$Q" --test kuda --timing)
python3 -B ports/qemu/verify.py "$RUN" --gemu "$Q/gemu/gemu" --test kuda --timing
python3 -B ports/qemu/reject.py "$RUN" --gemu "$Q/gemu/gemu" --test kuda --timing
```

通过验收的联合运行中，两种模式各有 5,087 次 DMA 写入、含保护字的 5,153 个读回字、五对 INTID 281 的 GIC IAR1/EOIR1、五次 ISR 序号递增、五次 W1C 确认和五次阻塞后唤醒。两份 G2D 和三份 KUDA 结果在两种模式间逐字节相同。只有第一组 G2D 向量与历史 Pi 记录匹配。这里的时序、MMIO、DMA 和中断观测全部来自模拟。

[核验工具](timing.py)逐作业与对应输入的独立 `gemu diff --timing` 比较，核对周期、内存和流水线停顿、DRAM 忙碌周期及 L1 未命中数。对比前提是固定布局、冷缓存及频率之外均采用默认模型配置。五次观测的周期数依次为 15656、15656、16856、16743 和 4619。屏蔽 G2D 或 KUDA 的第一项、或仅屏蔽 KUDA 第二项时，写入仍然正确。各被屏蔽的完成事件均未送达中断，也未唤醒等待者。客体拒绝该操作并隔离设备。

**时钟和证据边界。** `earliest_ns` 由模型周期计算，`sample_ns` 是最后一次推进使用的虚拟时钟采样值，`retire_ns` 在该次推进后读取。QTest 要求三者相等。TCG 回调可能迟到，跟踪也会耗时。核验要求 `earliest_ns ≤ sample_ns ≤ retire_ns`。宿主墙钟仅限制串口会话时长。精确时序以 QTest 为准。

## 固定次数冷启动与唤醒证据

[stability.py](stability.py) 在启动前写入计划，记录镜像及可执行文件哈希。按下表顺序运行五轮，每次以同一个 native-v5 镜像创建全新的双 vCPU TCG 快照，依次执行两项 G2D 和三项 KUDA。若没有基于 `1b99dce7` 的独立 P3 构建，可省略 `--p3-build`。省略 `--compare-serial` 会跳过最后两组。工具保留全部样本，任一次拒绝都会导致最终退出码非零。即使被拒绝，也使用启动时打印的目录继续诊断。

```sh
python3 -B ports/qemu/stability.py "$G/native-v5" --build "$Q" --compare-serial --p3-build build-p4-qemu-p3
```

将 `S` 设为命令打印的批次目录，即使退出码非零也要审计完整计划。

```sh
python3 -B ports/qemu/audit.py --series "$S" --build "$Q" > "$S/audit.jsonl"
```

| 分组 | 严格通过 / 启动 | 未观测到阻塞 | 串口混行 | 其他拒绝 |
| --- | ---: | --- | ---: | ---: |
| P3 对照 | 5/5 | 0 | 0 | 0 |
| P4 功能 | 5/5 | 0 | 0 | 0 |
| P4 时序，1000 MHz，预算 128 | 2/5 | 3（第 1、3、4 轮） | 0 | 0 |
| P4 功能，延后输出 | 5/5 | 0 | 0 | 0 |
| P4 时序，延后输出 | 4/5 | 1（第 1 轮） | 0 | 0 |

延后输出组采用 [boot.py](boot.py) 的 `--defer-pair` 路径。客体在临时快照里运行 `p35pair > p35pair.out`，等程序退出后再执行 `cat p35pair.out`，使客户端标准输出与驱动实时日志分开。KUDA 和中断处理保持原样。此前两份样本的第 0 轮派发行与下一次 SSBO 记录交错，虽保留了结果字，两份均拒绝，不拼接损坏行。每组五次不足以推断发生率或证明问题消失。

[audit.py](audit.py) 独立诊断完整计划，保留 `results.jsonl` 的严格判定。对旧 native-v5 的 pair 或联合样本，可直接传各次运行目录，省略 `--series`。工具检查原始完整读回行、设备和 GIC 事件顺序、ISR 票号、等待者 ID 及内核记录，在各次启动间比对输出哈希，在时序组间比对周期。针对时序任务，将含页表在内的实际**读入**字装入冷启动的 QTest，以 1000 MHz 和预算 1 重放原始 CFG，在 C−1 和 C 检查 DONE 与中断线。DMA 地址、顺序及数据必须相符。按客体频率换算每次重放写回的周期，检查客体对应推进的相对虚拟时钟采样已达到该期限。采样给出回调时刻的下界，跟踪中没有逐笔写入、ISR 及 CFG0 起点的绝对时间戳。

25 次启动中各任务的输出一致，125 次 ISR 序号均匹配，观测到 121 次阻塞后释放。50 个时序任务都复现了上文五个周期数，50,870 次时序写入逐笔核对通过。四次拒绝均为票号 1。相对 CFG0，首次与末次写回分别应在 1203、15643 周期，DONE 应在 15656 周期。四次拒绝样本触发中断的推进采样位于 32,000 至 34,000 虚拟纳秒。另一次 333 MHz、预算 1 的拒绝样本采样为 48,000 纳秒，期限为 47,016 纳秒。每次均在 1,003 笔写回后触发 IRQ，未发现提前完成、漏票或唤醒目标错误。

[v5 驱动](guest/guest.patch) 先登记等待者，再写 CFG0，随后调用 `proc_block_timeout`。提交和 ISR 报告都在等待返回后打印。`parks=1` 仅表示一次返回。内核在调用 `proc_wakeup_by` 前、其加锁范围外采样是否已阻塞于相同令牌。固定版本 EwokOS 的 `kernel/kernel/src/proc.c` 允许先到的唤醒锁存令牌，随后 `proc_block_by_timeout` 可直接消费并返回。这与 `blocked=0 released=0` 相容。镜像没有记录锁内先后次序、待决令牌消费及实际阻塞转换时刻，单凭 PID 和序号相符无法确定具体路径。阻塞采样为零、日志损坏或证据不足均无法通过严格验收。

## 可选 wake-v5 锁内诊断

使用 [guest/build.sh](guest/build.sh) 生成的完整 native-v5 目录，必须包含 `src`。将 `G` 设为其父目录。[wake.sh](guest/wake.sh) 需要新的目标目录，复制导出的源码后仅对副本应用 [wake.patch](guest/wake.patch)，并与原版核对两个客户端和 GPU 载荷。常规构建及 native-v5 磁盘保持不变。

```sh
Q=build-p4-qemu
G="$Q/ewokos"
./ports/qemu/guest/wake.sh "$G/native-v5" "$Q/wake"
python3 -B ports/qemu/wake_test.py -v
python3 -B ports/qemu/stability.py "$Q/wake/wake-v5" --build "$Q" --wake-probe
```

将 `S` 设为命令打印的批次目录，即使退出码非零也要审计完整计划。

```sh
python3 -B ports/qemu/audit.py --series "$S" --build "$Q" > "$S/audit.jsonl"
```

即使有启动失败，也要运行审计。原 v5 验收有任一拒绝时，批次命令返回非零。证据缺失或不一致时，审计返回非零，每个计划样本均保留一条 JSON 记录。保留两份判定。诊断组严格通过要求原 v5 验收通过，并确认五次真实阻塞后释放。

- 测试专用系统调用在解除屏蔽及写 CFG0 前记录登记，在重新屏蔽后记录等待者已返回。CFG0 与等待之间没有新增调用。容量 96 的定长缓冲区在原有进程锁内记录票号、PID、事件、状态、阻塞令牌、待决标志和唤醒令牌，也保留原锁外采样。锁内不增加打印。回到 shell 后，QMP 按内核符号将 3,860 字节导出至 `wake.bin`。[解码器](wake.py) 按测试驱动的 `_csd_irq_seq` 符号核对令牌。记录覆盖固定客体使用的 32 位令牌范围。
- `AEBWRT` 依次表示登记、进入锁内等待逻辑、按对应令牌进入 BLOCK、ISR 唤醒方在锁内看到 BLOCK、释放至 READY、返回用户态。如锁外采样为零则单独标记，严格验收仍拒绝。
- `AWLECT` 依次表示登记、阻塞前发生 ISR 唤醒、锁存具体令牌、等待方入锁看到相同令牌、匹配并消费一次、返回用户态。此时任务已完成且没有阻塞后释放，严格验收拒绝。超时、其他唤醒介入、旧令牌、缺事件、重复消费、缓冲区溢出或截断均不能证明上述路径。[解码测试](wake_test.py) 只使用离线记录。

| 每组五次联合冷启动 | 严格通过 | 阻塞后释放次数 | 先完成再消费次数 | 不完整启动 |
| --- | ---: | ---: | ---: | ---: |
| 功能模式 | 5/5 | 25 | 0 | 0 |
| 默认时序 | 3/5 | 19 | 1 | 1 |

时序第 3 轮在 `whoami` 后等待 shell 超时，尚无 CFG0。时序第 4 轮首项记录到 `AWLECT`。PID 47 当时为 READY，带有通用待决唤醒。ISR 唤醒将它升级为 `0xa49e50`，等待方看到同一令牌后消费并清空一次，全程没有进入 BLOCK。1,003 次写回都先于 IRQ，触发 IRQ 的推进采样为 33,000 虚拟纳秒，期限为 15,656 纳秒。九次完整启动的结果一致，20 个时序任务与冷启动 QTest 重放一致，含 20,348 笔有序写入。未观察到锁内外阻塞采样偏差。新增代码、内存写和标记调用均可能影响调度，结论仅适用于诊断批次。原有四次未插桩的拒绝仍不能逐次归因。
