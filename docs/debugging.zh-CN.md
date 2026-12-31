# 跟踪指令与定位故障

[文档索引](README.zh-CN.md) · [English](debugging.md) · [支持矩阵](v3d-p1.zh-CN.md)

[Release 构建](../README.zh-CN.md)完成后在仓库根目录执行。CLI 向标准错误流报告错误，退出码为 1，`diff` 发现差异时返回 2。`--trace` 支持 V3D 运行与捕获回放，V1 可根据错误中的轮次、组号、PC 和通道定位。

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

`gemu diff FILE.gemutrace --trace` 打印重定位、重建的 CFG、每条指令和访存。发生差异时报告首次不一致的输出字及其最后一次 GEMU 写入。参见 [Pi 5 示例](v3d-p2.zh-CN.md)。

## 工作组跟踪

`gemu replay examples/p23/exchange.gemutrace --trace` 的 `barrier-wait` 和 `barrier-release` 带轮次与发出 SYNCB 的 PC。`tmuwt` 只等待本波写入。`atomic-old` 和随后的 `store` 分别报告原子操作前后的值。`group` 按 X 最快展平，`wave` 为组内序号。原子返回顺序可能不同，见 [P2.3 验证方法](v3d-p23.zh-CN.md)。
