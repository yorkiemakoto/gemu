# GPUEMU-V1 实验指令集

[文档索引](README.zh-CN.md) · [English](isa.md) · [C ABI](api.zh-CN.md)

在仓库根目录按[快速开始](../README.zh-CN.md#快速开始)完成构建。V1 是一套便于实验的无符号整数指令集，可用它观察通道、掩码和归约。运行原生 QPU 机器码请用 [`gemu v3d`](v3d-p1.zh-CN.md)。

## 运行文本程序

```sh
./build-release/gemu run examples/vector_add
./build-release/gemu run examples/vector_mul
./build-release/gemu run examples/reduce_sum --size 17
```

三次输出的 checksum 依次是 `1511521`、`674194534` 和 `153`。前两个程序使用默认的 1003 个输入。`--size` 接受 1 到 4194304 的十进制整数。CLI 生成 `A[i] = i + 1` 和 `B[i] = 2*i + 3`，依次把 A、B 和输出绑定到槽 0、1、2。

## CLI 文件格式

首行是 `GPUEMU-V1 <elements|groups> <add|mul|sum>`，随后每行一个恰好 16 位的十六进制数，高位在左，无 `0x`。首行之后支持空行和 `#` 行内注释。首行第二项控制输出形状，第三项只选择 CPU 校验公式。文件名、注释和校验公式均不参与解码。输出形状或结果不符合预期时，校验失败。

- `elements` 派发一次，结果长度与输入相同。[向量加](../examples/vector_add) 与 [向量乘](../examples/vector_mul) 使用槽 0、1 的输入和槽 2 的输出，区别在 PC 3 的运算指令。
- `groups` 每组产生一个结果。每轮分配新输出，将上一轮槽 2 作为下一轮槽 0，槽 1 保持原值。即使长度是 1 也执行一轮。[求和](../examples/reduce_sum) 在 REDUCE_ADD 后仅保留 lane 0，按组号写出部分和。长度 17 的首轮写出 136 和 17，末轮写出 153。

### 验证指令改动

在构建目录生成一个副本，把 PC 3 的 ADD 改为 MUL，保留文件头的 `add` 校验。下列运行应退出 1，报告 `reference mismatch index=0 expected=4 actual=3`。首对输入是 1 和 3。文件头仍指定加法，校验能发现操作码改变。

```sh
sed 's/02010310/02010311/' examples/vector_add > build-release/changed-v1
./build-release/gemu run build-release/changed-v1
```

## 编码

C ABI 接收 1 至 65536 个 `uint64_t` 数值，PC 是从 0 开始的指令序号。每条指令 64 位，最低位为 bit 0。寄存器字段取值 0 至 15，未使用的字段必须填 0。

| 位 | 63…32 | 31…24 | 23…16 | 15…8 | 7…0 |
| --- | --- | --- | --- | --- | --- |
| 字段 | imm | b | a | dst | op |

例如 `gemu_v1_word(GEMU_ADD, 3, 1, 2, 0)` 对应 `0000000002010310`，把 r1 和 r2 的和存入 r3。见 [编码器](../include/gemu/v1.h) 和 [解码检查](../src/v1.cpp)。

## 执行模型

`threads` 为 1 至 2³²−1。每组新建 16 条通道，每条有 16 个清零的 uint32 寄存器，r0 可写。共享 PC 初始为 0，掩码仅启用 `16 * group + lane < threads` 的通道。除控制流外，指令只读写活跃通道。算术按模 2³² 运算，比较为无符号。

| op（十六进制） | 指令 | 使用字段 | 语义 |
| --- | --- | --- | --- |
| 01 | END | 无 | 完成本组 |
| 02 | MOVI | dst, imm | r[dst] ← imm |
| 03 | TID | dst | 全局索引 16 × group + lane |
| 04 | LANE | dst | 组内通道号 0…15 |
| 05 | GROUP | dst | 从 0 开始的组号 |
| 10 | ADD | dst, a, b | r[dst] ← r[a] + r[b] |
| 11 | MUL | dst, a, b | r[dst] ← r[a] × r[b] |
| 12 | SUB | dst, a, b | r[dst] ← r[a] − r[b] |
| 13 | LT | dst, a, b | r[a] < r[b] 时写 1，否则写 0 |
| 20 | LD | dst, a, imm | 从 buffers[imm] + 4 × r[a] 读 32 位至 r[dst] |
| 21 | ST | a, b, imm | 将 r[a] 写至 buffers[imm] + 4 × r[b] |
| 30 | MASK | a | 仅保留 r[a] 非零的活跃通道，本组内不可重启 |
| 31 | JMP | imm | PC ← imm |
| 32 | BANY | a, imm | 至少一条活跃通道的 r[a] 非零时，全组跳至 imm |
| 40 | REDUCE_ADD | dst, a | 先求所有活跃通道 r[a] 的和，再广播至所有活跃通道 r[dst] |

LD/ST 的 imm 为 0、1 或 2。绑定地址与偏移按 uint64 计算，4 字节小端访存，禁止回绕。跳转目标是程序内的绝对 PC，无延迟槽。其余情况 PC 加 1。掩码为空时 BANY 不跳，JMP 和 END 仍然生效。没有隐式 END，走出程序即报错。

每成功执行一条指令计一步，包括 END 和空掩码下的指令。`max_steps` 限制整个派发，C API 中 0 选用设备默认值。CLI 的 `--max-steps` 接受十进制正整数，预算分摊到所有派发，耗尽后不再启动下一轮。详见[预算耗尽示例](debugging.zh-CN.md)。
