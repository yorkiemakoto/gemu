# GEMU 命令行

[文档索引](README.zh-CN.md) · [English](cli.md) · [库接口](api.zh-CN.md) · [排错](debugging.zh-CN.md)

按[快速开始](../README.zh-CN.md#快速开始)完成 Release 构建，在仓库根目录运行。命令行工具读取编译好的指令或捕获记录。请先编译 `.cu` 源码。示例使用 [kudacc 生成 V3D 镜像](v3d-p1.zh-CN.md#样本与复现)，[使用 Clang 生成 PTX 和 AMDGPU 程序](compute.zh-CN.md#复验)。

## 根据输入选择命令

| 输入 | `gemu` 后的命令 | 成功的含义 |
| --- | --- | --- |
| [多架构计算程序](compute.zh-CN.md) | `run FILE --backend NAME`，除 V1 外加 `--entry NAME` | 完成一次派发。加 `--check MODE` 逐位检查输出和保护区 |
| [V1 文本](isa.zh-CN.md) | `run FILE` | 输出符合文件头指定的 CPU 校验公式 |
| [原始 QPU 指令](v3d-p1.zh-CN.md#原始指令流) | `v3d run FILE`，文本加 `--hex` | 程序执行完毕，需自行核对映射区内容 |
| [KFAT 或 KVD7](v3d-p1.zh-CN.md#手工绑定镜像) | `v3d run FILE --entry NAME` | 程序执行完毕，使用 `--check MODE` 时还须通过 CPU 校验 |
| QPU 指令或镜像 | `v3d disasm FILE`，根据输入加 `--hex` 或 `--entry NAME` | 成功解码选定指令，不执行 |
| [`.gemutrace`](v3d-p2.zh-CN.md) | `replay FILE` 或 `diff FILE` | 两者都换址执行。只有 `diff` 逐位比较全部可写缓冲区 |

```sh
./build-release/gemu --help
./build-release/gemu backends --json
./build-release/gemu run --help
./build-release/gemu v3d --help
./build-release/gemu v3d disasm examples/v3d/lanes.bin
./build-release/gemu v3d run examples/v3d/lanes.bin --uniform 0x1000 --buffer 0x1000:16
```

最后一条命令在字节地址 `0x1000` 映射 16 个字，并将该地址作为第一个 uniform。程序把各通道号写到对应下标。把长度改为 15 即可[复现最后一条通道的越界写入](debugging.zh-CN.md#复现一次越界写入)。

```text
buffer=0x1000 0x0 0x1 0x2 0x3 0x4 0x5 0x6 0x7 0x8 0x9 0xa 0xb 0xc 0xd 0xe 0xf
OK V3D 7.1 passes=1 groups=1 waves=1 steps=11
```

## 显式指定后端

用 `gemu backends` 列出可选目标，按[文件与目标的对应关系](compute.zh-CN.md#选择目标)选择后端。入口名决定执行哪段代码，校验模式决定输入数据和参考算法。

```sh
./build-release/gemu run examples/compute/shared.ptx \
  --backend ptx --entry pair_add --local 128 \
  --size 33 --check fadd --json
```

核对 `"cpu_match":true` 和 `"stores":33`。一个工作组的 128 个线程组成 4 个 32 通道线程束，其中只有两个线程束执行写入，因此 `store_packets` 为 2。可用 `--trace` [检查掩码](debugging.zh-CN.md#跟踪最后一次写入)。

| 选项 | `run FILE --backend NAME` 的行为 |
| --- | --- |
| `--entry` | V3D、PTX 和 AMDGPU 需提供准确的入口名。V1 省略。 |
| `--size` · `--local` | 请求的线程总数和每组线程数。手工派发时需另传内核使用的长度。 |
| `--check` | 生成输入，核对结果和保护字。FP32 加法用 `fadd`，整数加法用 `add`。 |
| `--arg` · `--buffer` | [手工绑定输入](compute.zh-CN.md#自动校验与手工派发)时省略 `--check`。此时 JSON 中为 `"cpu_match":null`。 |
| `--json` · `--trace` | 前者将一个 JSON 对象写到标准输出，后者将指令跟踪写到标准错误。两者可以单独使用。 |
| `--dump FILE` | 自动校验时保存去掉保护字的输出，手工派发时按顺序保存全部映射。需使用新路径。 |
| `--model` · `--cost KEY=N` | 在 PTX 和 AMDGPU 上启用[串行成本模型](compute.zh-CN.md#串行成本估算)。指定权重时须启用 `--model`。 |

## 配置派发形状

下列选项适用于不带 `--backend` 的 `gemu run FILE` 和 `gemu v3d run FILE`。

- **V1** 的 `--size` 接受 1 至 4,194,304 的十进制数。**镜像执行**接受 1 至 1,048,576。两者默认均为 1,003。两种 `run` 命令的 `--max-steps` 都限制所有轮次的总步数，默认为 10,000,000。
- **带校验的镜像**使用 `--check`，按[已知参数布局](v3d-p1.zh-CN.md#输入与命令)生成输入、参数、缓冲区、派发形状和参考值。`--size` 指定输入个数或行数。此时不能传 `--arg`、`--buffer`、`--extent`、`--shared` 或 `--reverse`。
- **手工绑定镜像**时，按源码顺序为每个参数传一次 `--arg`。一维用 `--size N`，三维用 `--extent X:Y:Z`。这里指定的是调用数，内核自身的长度参数要另传。
- **原始指令**用 `--groups X:Y:Z` 指定组数（默认 `1:1:1`），用 `--local N` 指定每组调用数（默认 16，范围 1–256）。按读取顺序重复传入 `--uniform U32`。`--single` 从首次 THRSW 开始结束序列。
- **两种手工模式**都能多次传入 `--buffer ADDR:WORDS[:FILL]`，还可用 `--shared ADDR:WORDS` 配置一个[工作组私有窗口](v3d-p23.zh-CN.md#仅主机验证的边界)。地址是 GPU 字节地址，长度按 32 位字计。V3D 派发参数可用十进制或 `0x` 前缀的十六进制。

## 观察执行

除表中说明的限制外，以下选项适用于 `v3d run`、`replay` 和 `diff`。**每个输出文件都要用新路径**。文件已存在时命令报错。

| 选项 | 查看内容 |
| --- | --- |
| `--trace` | 标准错误流中的[指令跟踪](debugging.zh-CN.md)。回放与比对还显示重定位和访存事件 |
| `--reverse` | 手工执行、回放和比对时改变组与波的调度顺序。[原子返回值的排列](v3d-p23.zh-CN.md)需另行检查 |
| `--dump FILE` | 本表的 V3D 命令中仅回放和比对可用。按顺序拼接可写缓冲区字节，即使结果不匹配也会写出 |
| `--profile FILE` · `--events FILE` | JSONL [逻辑统计](v3d-p25.zh-CN.md)和 CSV 访存记录。`--line-size` 必须配合 `--profile` |
| `--timing FILE` | JSONL [模拟周期](v3d-p4.zh-CN.md)。每项参数用一次 `--timing-set KEY=N`，重复派发用 `--timing-repeat N` |
| `--timing-sync FILE` | 在 `--timing` 结果中追加[树莓派 5 同步调用耗时估算](v3d-p41.zh-CN.md)。仅支持正序调度，除 `keep_cache` 外须使用 P4 默认值 |
| `--timing-phase FILE` | [树莓派 5 入口时钟估算](v3d-p42.zh-CN.md#使用入口时钟)。单次派发，冻结的 `pi5.sync`，`keep_cache=1`，重复两次，仅第二行追加 `phase` |

退出码 **0** 表示请求成功。`OK` 只表示完成执行，`PASS` 还表示所选校验通过。退出码 **1** 包括输入无效、执行故障和 CPU 校验失败。**2** 表示 `diff` 发现[逐位差异](debugging.zh-CN.md#捕获记录)。
