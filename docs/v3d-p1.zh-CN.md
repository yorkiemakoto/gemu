# V3D 7.1 功能后端

[文档索引](README.zh-CN.md) · [English](v3d-p1.md) · [C++ API](api.zh-CN.md) · [验证记录](validation.zh-CN.md)

可以执行原始 VideoCore VII 计算指令流，也可选择 kudacc 镜像中的入口。先运行随附内核，再[手工绑定](#手工绑定镜像)自己的参数。移植新内核前请查阅[执行范围](#执行范围)。[GPUEMU-V1](isa.zh-CN.md) 保留独立的加载器、解码器和解释器。两个后端共用带边界检查的内存实现。

`pair_add` 的真机证据见[树莓派 5 同码比较](v3d-p2.zh-CN.md)。下面的命令在主机上使用 CPU 参考值校验。

## 输入与命令

先按 [README](../README.zh-CN.md) 构建，在仓库根目录执行。以下四个入口来自同一份[内核源码](../examples/v3d/kernels.cu)，可直接用随附镜像运行。

```sh
./build-release/gemu v3d run examples/v3d/kernels.v3d --entry pair_add --check add
./build-release/gemu v3d run examples/v3d/kernels.v3d --entry pair_mul --check mul
./build-release/gemu v3d run examples/v3d/kernels.v3d --entry chunk_sum --check sum
./build-release/gemu v3d run examples/v3d/kernels.v3d --entry matrix_bias --check gemm --size 17
./build-release/gemu v3d disasm examples/v3d/kernels.v3d --entry chunk_sum
```

| 随附入口 | 校验模式 | 实测输入和输出 |
| --- | --- | --- |
| pair_add、pair_mul | add、mul | 各 1003 个 FP32 值，8 组、64 个 SIMD 向量、2099 步，逐位相同 |
| chunk_sum | sum | 每个调用顺序加最多 16 个值，重新派发同一程序，1003 → 63 → 4 → 1，3322 步，结果 1.9375 |
| matrix_bias | gemm | 17×7 乘 7×5，再加列偏置，85 个输出逐位相同，共 2250 步。另测 3 和 4097 行 |

带校验的运行应打印 `PASS` 和 `cpu_match=yes`。反汇编每条指令输出一行。若找不到入口，请对照[源码](../examples/v3d/kernels.cu)核对名称和大小写，确认使用了正确镜像。

`--entry` 选择镜像模式，省略时按原始 QPU 代码读取。`disasm` 只反汇编，可用 `--entry NAME` 选择镜像入口，或用 `--hex` 指定原始文本。CLI 接受的文件大小为 1 字节至 64 MiB。V3D 派发参数可用十进制或带 `0x` 前缀的 uint32。[统计和时序选项](cli.zh-CN.md#观察执行)使用十进制设置。`run` 的 `--max-steps` 必须为正，跨轮累计，`--trace` 输出到标准错误流，详见[跟踪与排错](debugging.zh-CN.md)。

### 原始指令流

[lanes.bin](../examples/v3d/lanes.bin) 是手工编码的 11 个小端 uint64 字，[lanes.hex](../examples/v3d/lanes.hex) 每行按高位在左写同一条指令，允许 `#` 注释。

```sh
./build-release/gemu v3d disasm examples/v3d/lanes.bin
./build-release/gemu v3d run examples/v3d/lanes.hex --hex --uniform 0x1000 --buffer 0x1000:16 --trace
```

原始程序默认执行一个 SIMD16 向量。`--uniform` 可重复，按顺序提供流中的 32 位字。`--buffer 地址:字数[:初值]` 在指定 32 位 IOVA 映射缓冲区，默认清零，执行后打印所有字。手工映射合计最多 2²⁴ 个 32 位字。单段程序用 `--single`。跟踪在执行前向 stderr 打印组、向量、uniform 游标、A 标志掩码、PC、原始字和解码。第一个字 `39816184bb03f002` 让 EIDX 写 rf4，并把第一个 uniform 广播到 rf5。下一个字同时算出字节偏移和写入 TMUD，随后提交地址。最终内存按顺序包含 0 至 15。

### 手工绑定镜像

`--entry` 启用 KFAT / 裸 KVD7 解析，入口按名称精确匹配。可重复给出 `--arg`，按源码参数顺序传指针 IOVA 或标量位模式。`--size` 控制目标调用数（1…1048576，默认 1003），单独提供的 n 参数仍由程序自己读取。下例把两个 1.0 和两个 2.0 相加，输出区得到两个 `0x40400000`。

```sh
./build-release/gemu v3d run examples/v3d/kernels.v3d --entry pair_add \
  --size 2 --arg 0x1000 --arg 0x2000 --arg 0x3000 --arg 2 \
  --buffer 0x1000:2:0x3f800000 --buffer 0x2000:2:0x40000000 --buffer 0x3000:2
```

`--check` 自动配置测试输入与预期布局，不能与 `--arg` 或 `--buffer` 合用。`--size` 在校验模式下表示输入长度或矩阵行数，实际调用数由校验模式决定。它只影响测试数据、派发形状和 CPU 校验。程序由文件决定，运行错误和校验不匹配都会退出 1。[测试](../tests/v3d.cpp) 保持 pair_add 的名称及全部元数据不变，仅把 PC 23 的 FADD 换成 FMUL，输入 3 和 5 的输出相应从 8 变成 15。

## 执行范围

| 部分 | 支持 | 边界 |
| --- | --- | --- |
| [镜像与派发](../src/v3d/image.cpp) | KFAT v1 arch 71 / kind 4、KVD7 v1 两种记录、GPD3 v6 计算段，按参数序号和反射表绑定，QUNIFORM 0 / 1 / 19，grid_stride 的 X 轴最多 24 组 | 同时验证 580、584 字节两种布局，拒绝歧义。1–3 维，每轴 1–65535 组，每组 1–256 个调用。无 spill、rows_per_group 或 KVD7 共享内存分配 |
| [指令解码](../src/v3d/decode.cpp) | 完整预解码所选入口，最多 65536 字。ADD 与 MUL 两槽、信号、4 个读地址及 48 个小立即数 | 未支持的操作、打包、魔术地址、冲突写回均显式失败。错误列出 PC 和原字，容器与绑定错误在取指前报告 |
| [SIMD 执行](../src/v3d/execute.cpp) | 每向量 64 个 16×32 位寄存器，EIDX，rf3 给出组 X/Y，rf2 给出组 Z 和线性局部索引。两槽先读旧值和谓词，再提交寄存器、标志与信号 | 各组依次执行，组内各波交错执行。尾部仍启动完整工作组，由真实代码中的比较及谓词屏蔽。不模拟物理 TIDX 调度或图形样本掩码。[时序模型](v3d-p4.zh-CN.md)按需启用 |
| 整数与浮点 | MOV、加减、MIN/MAX、移位、ROR、位运算、CLZ、SMUL24、MULTOP + UMUL24、FP32 加减乘、MIN/MAX、FCMP 标志、绝对值、整浮转换、倒数、倒平方根、EXP2、LOG2 | 以主机 float 和数学库近似。未验证非正规数、NaN 选择、带符号零或 SFU 逐位舍入。FP32 操作数可用 `.l` 和 `.h` 解包半精度输入，见[量化核实测](v3d-p24.zh-CN.md)。不支持打包输出，浮点转整数超范围时报错 |
| 控制 | A/B 条件与反条件，PUSHZ/N/C 和部分更新组合，A0/NA0、ANY/ALL、相对分支、3 条延迟槽 | 比较进位覆盖 MIN、SUB、ADD、FCMP。只支持计算用 MSFIGN none/p，仅有效通道参与。无绝对地址、链接寄存器或分支延迟槽内的 uniform 操作 |
| 访存 | LDUNIF、LDUNIFRF、UNIFA 与递增读取，TMUD、TMUA、TMUAU、LDTMU、TMUWT。按发射顺序返回 32 位标量及 vec2/3/4 数据 | 4 字节对齐，32 位 IOVA，限 256 MiB 映射。TMUWT 完成本波未决写入。不支持纹理。可选模型跟踪缓存标签 |
| [工作组](v3d-p23.zh-CN.md) | 配合 THRSW 的 BARRIERID → SYNCB，按轮释放，组内私有 TMU 窗口，32 位原子 INC/DEC、ADD、AND 和 OR，返回旧值 | 每个超级组只含一组。无任意 TSY 程序、比较交换、浮点原子或设备级会合 |
| 结束 | 多段程序在双 THRSW 标记后的下一次合法 THRSW 进入结束序列，单段程序在首次 THRSW 进入。两种情况都执行两条结束延迟槽 | 禁止连续三次 THRSW，缺少结束或有未消费 TMU 数据即报错。`--max-steps` 是所有派发累计的指令上限，默认 10000000 |

分支目标指令序号为 `PC + 4 + byte_offset / 8`。BU 还消耗一个 uniform，跳转时以消耗后的游标为基准，加上有符号字节偏移除以 4。按 [Mesa 的分支调度](https://github.com/MisaZhu/ewokos.hardwares/blob/515ee781686b59284efb1446d0d04ea14485215a/raspi5/system/libs/v3dcompiler/mesa/src/broadcom/compiler/qpu_schedule.c#L2960-L2985) 和 [结束校验](https://github.com/MisaZhu/ewokos.hardwares/blob/515ee781686b59284efb1446d0d04ea14485215a/raspi5/system/libs/v3dcompiler/mesa/src/broadcom/compiler/qpu_validate.c#L349-L371) 处理。普通 THRSW 不结束执行。[C++20 接口](../include/gemu/v3d.hpp) 支持自定义缓冲区、流和派发形状，返回最后一个向量的寄存器快照。错误抛出 std::runtime_error，已经写入的内存保留。

## 样本与复现

[自写的四个内核](../examples/v3d/kernels.cu) 用本机 kudacc 0.1.0 编译。[kernels.v3d](../examples/v3d/kernels.v3d) 是裸 KVD7，7508 字节，SHA-256 为 `fe39a8d83c9af81efedf8ea607664246ef9e35a8d382c7c6570529cf5eb1f014`。配套 verify_v3d 对照 kmeta 报告 4 个入口均通过，未略去内核。驱动、V3D 写入端、格式头和 Mesa 解码源与 [镜像调研记录的配套版本](v3d.zh-CN.md) 对应文件一致。可在已构建这些工具的环境中复现，工作文件均写入构建目录。

如需重新构建，将 `KUDACC_BIN` 设为包含 `kudacc`、`kudacc-v3d` 和 `verify_v3d` 的目录的绝对路径。

```sh
mkdir -p build-release/kudacc
(cd build-release/kudacc && \
  "$KUDACC_BIN/kudacc" -keep --target raspi5 -o bundle.kfatbin ../../examples/v3d/kernels.cu && \
  "$KUDACC_BIN/verify_v3d" kernels.v3d kernels.v3d.kmeta)
cmp build-release/kudacc/kernels.v3d examples/v3d/kernels.v3d
./build-release/gemu v3d run build-release/kudacc/bundle.kfatbin --entry chunk_sum --check sum
```

CLI 输入是周期性、有正负值的二进制可精确表示小数。CPU 参考独立产生和比较全部输出。求和参考按输入顺序用 double 累加，PASS 只要求这组输入的结果一致，未假设任意浮点归约都满足结合律。

### 已有 EwokOS 镜像

外部样本不随仓库分发。两版镜像的标识、环境变量 `OPS55` 和 `OPS39` 以及可选测试的构建命令见[验证记录](validation.zh-CN.md)。设置变量后可以单独调试以下入口。

```sh
./build-release/gemu v3d run "$OPS55" --entry vec_add --check add --size 4097
./build-release/gemu v3d run "$OPS55" --entry vec_mul --check mul --size 16384
./build-release/gemu v3d run "$OPS55" --entry argmax_f32_parts --check argmax --size 4097
```

- 含 P2.3 两个探针，55 核版实测 13 个入口。4097 规模下，vec_add、vec_mul、scale_f32、gemv、gemm、argmax_f32_parts 逐位相同，检查模式依次是 add、mul、scale、gemv、gemm、argmax。GEMV 固定 7 列并加偏置。argmax 比较 1024 个分片各自的值和索引，未代替后续全局归约。
- silu、silu_mul、sigmoid_mul、gelu、gelu_mul 使用与入口同名的校验模式。以 double 公式为参考并转 FP32，4097 元素最大绝对误差 1.90735e−6，阈值 1e−5。未验证其他 42 个入口的数值行为。
- 39 核版同样测试 vec_add、vec_mul。两版覆盖长度 1、4、17、128、4097、16384，包括标量、vec4 和 grid-stride 循环。另对 55 核版的裸 KVD7 运行了 16384 元素的向量加乘。
- **历史解码比对**使用当时本机配套 Mesa 的 `v3d_qpu_disasm`（ver=71、rev=10），逐字比较上述 11 + 2 个外部入口、4 个随附入口和 lanes.bin。消除空白、立即数进制和相对 uniform 文本差异后，1264/1264 相同。Mesa 只在独立校验工具中使用，构建和运行 GEMU 不依赖它。
- **历史板端证据**来自 [EwokOS Pi 5 验证记录](https://github.com/MisaZhu/ewokos/blob/9bd32e040022ccb0486e72a5c1f2197b23119d6f/docs/benchmark/raspi5-kuda-step-by-step.zh.md) 的通过摘要。[偏移测试](../tests/v3d.cpp)按[板端测试输入](https://github.com/MisaZhu/ewokos.hardwares/blob/515ee781686b59284efb1446d0d04ea14485215a/raspi5/system/libs/kuda/test/vec_add.c#L36-L82) 重现 1027 元素、0 和 4 字节偏移、5×256 个目标调用（实际组大小由镜像决定），结果与 CPU 逐位相同且哨兵不变。没有匹配镜像与输入的板端逐元素转储，无法做同一二进制的硬件差分。

### 已解决的原生探针

以下 55 核版命令均应成功。原 `fence_probe` 在 PC 24 执行 `0x38203192bb03f00e` 的组内屏障，`atomic_hist` 在 PC 25 执行 `0x3828318d3803f011`，配置 `0xffffffc7` 且无 TMUD，表示原子自增。见 [Pi 5 同码对拍](v3d-p23.zh-CN.md)。

```sh
./build-release/gemu v3d run "$OPS55" --entry fence_probe --size 1 \
  --arg 0x1000 --arg 0x2000 --arg 0x3000 --arg 1 \
  --buffer 0x1000:16 --buffer 0x2000:16 --buffer 0x3000:16
./build-release/gemu v3d run "$OPS55" --entry atomic_hist --size 1 \
  --arg 0x1000 --arg 0x2000 --arg 1 --buffer 0x1000:16 --buffer 0x2000:256
```

## 参考与证据边界

- [videocore7-exps](https://github.com/tonytsangzen/videocore7-exps/tree/7e09b34b2e348d53727f9db55b7a6b8c1d84d64d) 固定到 `7e09b34b`。检查了归档中的许可文件名及汇编器、模拟器、内核等文本，未找到覆盖该项目自有代码的明确授权。只参考公开描述与可观察行为，未复制或分发该项目代码、生成数组或测试素材。
- 其 [qpuasm](https://github.com/tonytsangzen/videocore7-exps/blob/7e09b34b2e348d53727f9db55b7a6b8c1d84d64d/compiler/qpuasm.c) 展示双槽、信号、立即数与分支的写法。[模拟器](https://github.com/tonytsangzen/videocore7-exps/blob/7e09b34b2e348d53727f9db55b7a6b8c1d84d64d/simulator/qpu_sim.c) 可核查 FIFO 和谓词的实验处理。[填充测试](https://github.com/tonytsangzen/videocore7-exps/blob/7e09b34b2e348d53727f9db55b7a6b8c1d84d64d/simulator/test_qpu_fill.c) 包含 640×480 全屏、17×13 尾部和 1×1 边界，[切片测试](https://github.com/tonytsangzen/videocore7-exps/blob/7e09b34b2e348d53727f9db55b7a6b8c1d84d64d/simulator/hw_slice_test.c) 在主机比较 12 片拼接和单片输出。这些是参考项目的用例，GEMU 的数值验收使用独立计算内核。
- [内核实验记录](https://github.com/tonytsangzen/videocore7-exps/blob/7e09b34b2e348d53727f9db55b7a6b8c1d84d64d/skills/kernel-writing/SKILL.md) 和 [fill 的结束序列](https://github.com/tonytsangzen/videocore7-exps/blob/7e09b34b2e348d53727f9db55b7a6b8c1d84d64d/g2d/kernels/argb_fill.qpu) 区分普通切换、最后切换标记和结束。实验涉及真实 CSDDONE 与跨派发问题，独立解释器只模拟功能控制流，不推断硬件完成中断。
- 编码与代际差异按 [Mesa 7.1 编解码实现](https://github.com/MisaZhu/ewokos.hardwares/blob/515ee781686b59284efb1446d0d04ea14485215a/raspi5/system/libs/v3dcompiler/mesa/src/broadcom/qpu/qpu_pack.c)、[计算入口与 TMU 降低](https://github.com/MisaZhu/ewokos.hardwares/blob/515ee781686b59284efb1446d0d04ea14485215a/raspi5/system/libs/v3dcompiler/mesa/src/broadcom/compiler/nir_to_vir.c)、[Mesa 上游 7.1 解包修正](https://chromium.googlesource.com/external/gitlab.freedesktop.org/mesa/mesa/%2B/78425bb3d03e90842154a5dfd4d3ed234fe55840) 和 [EwokOS 加载路径](v3d.zh-CN.md) 核对。Pi 3 的 VC4 和 Pi 4 的 V3D 4.2 编码未纳入。
