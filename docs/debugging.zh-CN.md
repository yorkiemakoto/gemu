# 跟踪指令与定位故障

[文档索引](README.zh-CN.md) · [English](debugging.md) · [PTX 与 AMDGPU](compute.zh-CN.md#指令覆盖范围) · [V3D](v3d-p1.zh-CN.md)

[Release 构建](../README.zh-CN.md)完成后在仓库根目录执行。CLI 向标准错误流报告错误，退出码为 1，`diff` 发现差异时返回 2。显式指定 `--backend`，或使用 `v3d run`、`replay`、`diff` 时，可以加 `--trace`。原版 V1 命令可根据错误中的轮次、组号、PC 和通道定位。

| 现象 | 首先检查 |
| --- | --- |
| 内核只在某个后端通过 | [检查输入文件、校验方式和最后写入的通道](#跟踪最后一次写入) |
| 退出 1，带通道号和地址 | [对照最后一个活跃地址与映射范围](#复现一次越界写入) |
| 退出 1，提示超限或 CPU 结果不一致 | [检查预算与校验模式](#区分预算耗尽与校验失败) |
| `diff` 退出 2 | [定位 GEMU 中最后的写入者](#捕获记录)，再检查内核对执行顺序的要求 |
| 客体已写回却未唤醒 | [检查中断屏蔽、应答和等待状态](../ports/qemu/README.zh-CN.md#联合运行和中断超时) |

## 跟踪最后一次写入

用三个目标运行[同一个内核](compute.zh-CN.md#选择目标)。摘要写到标准输出。分别保存各次运行的标准错误流，再取出各自的最后一条写入记录。

```sh
g=./build-release/gemu
d=examples/compute
"$g" run "$d/shared.ptx" --backend ptx \
  --entry pair_add --local 128 --check fadd --trace 2>build-release/ptx.trace
"$g" run "$d/shared-gfx900.elf" --backend gfx900 \
  --entry pair_add --local 128 --check fadd --trace 2>build-release/gcn.trace
"$g" run "$d/shared-gfx1030.elf" --backend gfx1030 \
  --entry pair_add --local 128 --check fadd --trace 2>build-release/rdna.trace
for target in ptx gcn rdna; do
  grep ' store address=' "build-release/$target.trace" | tail -1
done
```

```text
group=7 wave=3 pc=20 lane=10 store address=0x118000fa8 value=0xc0400000
group=7 wave=1 pc=31 lane=42 store address=0x118000fa8 value=0xc0400000
group=7 wave=3 pc=34 lane=10 store address=0x118000fa8 value=0xc0400000
```

最后三行都对应下标 1,002，地址为 `0x118000000 + 4 × 1002`，写入的字均为 `0xc0400000`（FP32 的 −3）。通道号各异是因为[波宽不同](architecture.zh-CN.md#最后-64-个线程)。排错时先对照下标与写入位值。PC 只在各自的编译产物内有意义。

| 诊断 | 检查方法 |
| --- | --- |
| `AMDGPU: ELF target mismatch` | `shared-gfx900.elf` 对应 `gfx900`，`shared-gfx1030.elf` 对应 `gfx1030`。改名不会改变文件中的目标架构。 |
| `reference mismatch index=0` | 用 `run --backend` 校验 FP32 的 `pair_add` 时选 `--check fadd`。`--check add` 在这里表示整数加法，在 `v3d run` 中表示 FP32 加法。 |
| `step limit reached` | 根据错误中的组号、波号和 PC 查找位置。一次派发的所有波共用同一份步数预算。 |
| `unsupported opcode` 或 `unsupported instruction` | 查看[指令覆盖范围](compute.zh-CN.md#指令覆盖范围)。即使输入会跳过某条指令，加载时也可能因它而拒绝程序。 |

## 跟踪一次写入

[lanes.bin](../examples/v3d/lanes.bin) 和 [lanes.hex](../examples/v3d/lanes.hex) 表示同样的 11 条指令。反汇编展示静态代码，跟踪则按实际执行顺序，在每条指令生效前输出状态。

```sh
./build-release/gemu v3d disasm examples/v3d/lanes.bin
./build-release/gemu v3d run examples/v3d/lanes.hex --hex \
  --uniform 0x1000 --buffer 0x1000:16 --trace 2>build-release/lanes.trace
head -n 3 build-release/lanes.trace
```

```text
group=0 wave=0 u=0 A=0x0 pc=0 word=0x39816184bb03f002 eidx rf4 ; nop ; ldunifrf.rf5
group=0 wave=0 u=1 A=0x0 pc=1 word=0x39e022c67c103102 shl rf6, rf4, 0x2 ; mov tmud, rf4
group=0 wave=0 u=1 A=0x0 pc=2 word=0x3800318c3803f146 add tmua, rf5, rf6 ; nop
```

`group` 和 `wave` 从 0 开始，`u` 是下一个 uniform 的索引，`A` 是 16 条通道的 A 标志掩码。用 `pc` 和 `word` 对照反汇编。首条指令将通道号写到 rf4，并将 uniform 广播到 rf5。PC 1 将通道号乘 4 得到字节偏移，同时暂存要写入的通道号。PC 2 提交目标地址。标准输出显示 `0x0` 至 `0xf` 共 16 个字，以及 `steps=11`。

## 复现一次越界写入

以下命令会按预期失败。

```sh
./build-release/gemu v3d run examples/v3d/lanes.bin --uniform 0x1000 --buffer 0x1000:15
```

```text
gemu: group=0 wave=0 pc=2 word=0x3800318c3803f146: TMU lane=15 out of bounds address=0x103c bytes=4 base=0x103c
```

最后一条通道写入 `0x1000 + 15 × 4`，恰好是 15 个字的映射结束后的首地址。改回 `--buffer 0x1000:16` 即可。运行时故障前的写入会保留，通过库重试时先重置借用的存储。

## 区分预算耗尽与校验失败

以下命令请分别执行，退出码均应为 1。

```sh
./build-release/gemu run examples/vector_add --size 17 --max-steps 6
./build-release/gemu v3d run examples/v3d/kernels.v3d --entry chunk_sum --check sum --max-steps 3
./build-release/gemu v3d run examples/v3d/kernels.v3d --entry pair_add --check mul
```

| 现象 | 判断与检查 |
| --- | --- |
| `pass=1 group=1 pc=0` | 第一组 V1 用完六步，第二组还需六步。改用 `--max-steps 12` 重试。 |
| `wave=0 pc=3`、`step limit reached` | 剩余预算不够执行下一条 QPU 指令。先用短跟踪排查循环，再提高预算。默认归约需 3322 步。 |
| `CPU mismatch index=0` | 加法内核使用了乘法参考。改用 `--check add`，再确认参数顺序。 |
| `kernel not found` 或 `invalid KVD7 records` | 核对区分大小写的入口名和镜像版本。未指定 `--entry` 时 CLI 按原始代码读取。 |
| `uniform stream exhausted` | 核对重复传入的 `--uniform` 及分支消耗。镜像模式下检查参数与元数据。 |
| `unsupported` 或 `missing thread end` | 核对 ISA 代际、PC、原始字和 THRSW 序列。`--single` 只用于单段原始程序。 |

报告问题时，请提供完整命令、输入标识、首个故障 PC 和简短跟踪，详见[贡献指南](../CONTRIBUTING.zh-CN.md)。

## 捕获记录

先从已知正确的捕获开始。[独立校验脚本](../examples/p2/verify.py)还会在临时副本中只翻转期望值的一位。这一步需要 Python 3.8+。转储文件须使用新路径。

```sh
./build-release/gemu diff examples/p2/pi.gemutrace --dump build-release/out.bin \
  --trace 2>build-release/writers.log
grep 'store address=0x40004f94' build-release/writers.log
python3 examples/p2/verify.py ./build-release/gemu
```

原记录应通过。故意制造的差异中，`bo=2 index=997` 表示第三个缓冲区中下标为 997 的字。换址后地址为 `0x40004000 + 4 × 997 = 0x40004f94`，在跟踪中对应 `group=7 wave=6 lane=5 pc=25` 的写入。[V3D 写入掩码](gemu.svg)展示了这一波的通道 0 至 10 写入下标 992 至 1,002 的情况。脚本末行应为 `negative_exit=2 replay_unchanged=yes original_unchanged=yes`。完整诊断见[捕获指南](v3d-p2.zh-CN.md#离线回放)。

排查自己的样本时，从报告的 BO 和下标出发，核对日志开头的换址基址、重建的 CFG 和展开的 uniform。若 GEMU 从未写过该字，先检查派发范围、保护区和谓词，再分析算术指令。跟踪只能定位模拟器中的写入者。

## 工作组跟踪

`gemu replay examples/p23/exchange.gemutrace --trace` 的 `barrier-wait` 和 `barrier-release` 带轮次与发出 SYNCB 的 PC。`tmuwt` 只等待本波写入。`atomic-old` 和随后的 `store` 分别报告原子操作前后的值。`group` 按 X 最快展平，`wave` 为组内序号。原子返回顺序可能不同，见 [工作组验证方法](v3d-p23.zh-CN.md)。

### 两次有效执行的输出顺序不同

请分别执行下列命令。第一条在 `bo=1 index=1` 处退出 2。第二条确认两路旧值都是合法排列，同时核对最终计数和保护字。只有顺序未定义的取号字段才能使用这一标准。

```sh
./build-release/gemu diff examples/p23/tickets.gemutrace
python3 -B examples/p23/verify.py --gemu ./build-release/gemu examples/p23/tickets.gemutrace
```
