# 在多种 GPU 架构上运行同一份内核

[文档索引](README.zh-CN.md) · [English](compute.md) · [命令行](cli.zh-CN.md) · [C++20 头文件](../include/gemu/backend.hpp)

GEMU 在主机 CPU 上执行输入程序。通过同一套接口显式选择 V1 指令、V3D 镜像、NVIDIA PTX 文本或 AMDGPU 可重定位目标文件。PTX 和 AMDGPU 后端支持**一维计算指令子集**。运行随附程序无需驱动、厂商 SDK 或实体 GPU。

[选择目标](#选择目标) · [绑定输入](#自动校验与手工派发) · [指令覆盖范围](#指令覆盖范围) · [串行成本](#串行成本估算) · [重新构建](#复验)

## 同一份源码，四个目标

完成[默认构建](../README.zh-CN.md#快速开始)后，在仓库根目录运行。

```sh
./build-release/gemu backends
./build-release/tests/compute_crosscheck examples
```

```text
PASS v3d entries=4 dispatches=97 outputs=18622 guards_per_dispatch=21 bitwise=yes
PASS ptx entries=4 dispatches=97 outputs=18622 guards_per_dispatch=21 bitwise=yes
PASS gfx900 entries=4 dispatches=97 outputs=18622 guards_per_dispatch=21 bitwise=yes
PASS gfx1030 entries=4 dispatches=97 outputs=18622 guards_per_dispatch=21 bitwise=yes
```

[同一份源码](../examples/v3d/kernels.cu)包含向量加法、向量乘法、每 16 个元素一组的分块求和，以及带偏置的矩阵乘法。[C++ 示例](../examples/compute/crosscheck.cpp)给各目标传入相同数据和字节地址，每组派发 128 个线程。程序用独立的双精度计算逐字核对 FP32 输出，同时检查首尾保护区与读写计数。输入均为 1/8 的整数倍，中间结果可由 FP32 精确表示。归约的每一轮都使用上一轮**模拟设备实际写回的结果**。

以上数据来自主机对各目标编译产物的验证。[树莓派 5 捕获记录](v3d-p2.zh-CN.md)仅用于核对 V3D。本轮没有 NVIDIA 或 AMD 真机测量。

## 选择目标

| `--backend` | 命令行文件 | 通道数 | 地址位宽 | 执行方式 |
| --- | --- | ---: | ---: | --- |
| `v1` | [GPUEMU-V1 文本](isa.zh-CN.md) | 16 | 64 | 单次派发，三个槽位，无入口名 |
| `v3d` | [KFAT 或 KVD7](v3d-p1.zh-CN.md) | 16 | 32 | 复用已有 QPU 参数绑定和调度器 |
| `ptx` | [PTX 文本](../examples/compute/shared.ptx) | 32 | 64 | 每线程独立 PC，按谓词选择参与执行的通道 |
| `gfx900` | [Vega ELF](../examples/compute/shared-gfx900.elf) | 64 | 64 | GCN wave64，标量和向量状态分离 |
| `gfx1030` | [RDNA 2 ELF](../examples/compute/shared-gfx1030.elf) | 32 | 64 | RDNA wave32，按架构解码操作码 |

```sh
g=./build-release/gemu
d=examples/compute
"$g" run "$d/shared.ptx" --backend ptx \
  --entry pair_add --local 128 --check fadd
"$g" run "$d/shared-gfx900.elf" --backend gfx900 \
  --entry pair_add --local 128 --check fadd
"$g" run "$d/shared-gfx1030.elf" --backend gfx1030 \
  --entry pair_add --local 128 --check fadd
"$g" run examples/v3d/kernels.v3d --backend v3d \
  --entry pair_add --local 128 --check fadd
"$g" run examples/vector_add --backend v1 --check add
```

前四条派发各检查 1,003 个 FP32 结果，均得到 `checksum=2171265482752`。可以[跟踪下标 1,002 的写入](debugging.zh-CN.md#跟踪最后一次写入)，再[比较不同架构的波边界](architecture.zh-CN.md#最后-64-个线程)。V1 使用整数输入。

`gemu backends --json` 可查询格式、位宽、是否需要入口和是否支持串行成本模型，其中 V1 的格式描述库接口收到的字节。省略 `--backend` 时，`gemu run FILE` 沿用 V1 文件头指定的校验方式和多轮归约。原始 QPU 指令、多维派发与 V3D 专有功能仍使用 `gemu v3d`。

## 自动校验与手工派发

第二组输入 [kernels.ptx](../examples/compute/kernels.ptx)、[gfx900.elf](../examples/compute/gfx900.elf) 和 [gfx1030.elf](../examples/compute/gfx1030.elf) 各含以下十个入口，每组 64 个线程。`--check` 选择输入布局和 CPU 校验公式，入口名独立选择要执行的程序。保留文件名和入口名，把 ADD 指令改成 MUL，输出也会变成乘积。

| 入口 | `--check` | 下标 `i` 的结果 |
| --- | --- | --- |
| `pair_add`、`pair_mul` | `fadd`、`fmul` | FP32 和或积 |
| `saxpy` | `saxpy` | 融合乘加 `alpha * A[i] + B[i]`，第五个参数为 FP32 的 `1.5` |
| `dot4` | `dot4` | 从 `4*i` 开始，取两边各四个元素计算点积 |
| `pair_uadd`、`pair_umul`、`pair_sub`、`pair_xor` | `add`、`mul`、`sub`、`xor` | 整数运算，取低 32 位 |
| `choose` | `choose` | 偶数下标取 A，奇数下标取 B |
| `accumulate` | `accumulate` | 从零开始执行 `s = s * B[i] + A[i]` 共 `1 + (B[i] & 15)` 次，每步取低 32 位 |

对这十个入口，自动校验按顺序绑定只读 A、只读 B、只写 C 和长度 N。V1 适配器省略 N。`--size` 表示输出个数，`dot4` 的两个输入分别包含 4N 个字。每次核对全部 N 个输出，要求恰有 N 次写入，且前 8 个和后 13 个保护字不变。校验成功会输出 `PASS`。用 `--trace` 将发射掩码、PC 和访存写到标准错误。PTX 的 PC 从零开始按指令编号，AMD 的 PC 从入口开始按 32 位字计数。

```sh
./build-release/gemu run examples/compute/gfx1030.elf \
  --backend gfx1030 --entry accumulate --check accumulate --size 17 --trace
```

手工派发时，每个标量或 GPU 字节地址单独传一次 `--arg`。每个 `--buffer ADDR:WORDS[:FILL]` 映射一段可读写的 32 位字，默认填零。数值支持十进制和带 `0x` 前缀的十六进制。派发规模决定工作组数量，内核自行读取长度参数。下例请求 5 个线程，实际运行完整工作组，只有 3 个线程写入结果。

```sh
./build-release/gemu run examples/compute/kernels.ptx \
  --backend ptx --entry pair_uadd --size 5 \
  --arg 0x1000 --arg 0x2000 --arg 0x3000 --arg 3 \
  --buffer 0x1000:3:17 --buffer 0x2000:3:25 --buffer 0x3000:5:7 \
  --dump build-release/words.bin --json
od -An -tu4 -j24 build-release/words.bin
```

末尾五个字应为 `42 42 42 7 7`。`--dump` 需要新路径，手工模式按绑定顺序保存所有缓冲区，自动校验只保存去掉保护区的 C。手工模式的 `OK` 仅表示运行完成，JSON 中 `cpu_match` 为 `null`。命令行允许 1 至 4,194,304 个调用，最多 256 段手工映射，合计上限为 16,777,216 个字。整次派发默认最多发射 10,000,000 条指令。

## 库接口约定

包含 [`<gemu/backend.hpp>`](../include/gemu/backend.hpp) 并链接 [`gemu::gemu`](api.zh-CN.md)。`backend(name)` 查询能力。`run(dispatch, buffers)` 在同步调用期间借用镜像、参数、32 位字缓冲区及可选控制项。可试用[最小 C++20 客户端](api.zh-CN.md#派发已编译的内核)，或查看[完整的对照程序](../examples/compute/crosscheck.cpp)。

- 镜像不能为空，最大 64 MiB，PTX 最大 4 MiB。调用数和步数上限必须大于零。库接口接收 V1 小端指令字节，其余目标均须指定完整入口名。
- GPU 映射地址必须非零、按字对齐且互不重叠。`Access` 控制读写权限。映射总上限为 256 MiB。指针传 GPU 数值地址，FP32 标量传低 32 位的位模式。每次最多 256 个参数。
- `local_size=0` 时由入口决定组大小。PTX 优先使用 `.reqntid`，否则默认 32 并受 `.maxntid` 限制。AMD 使用指定的组大小，未指定则使用元数据中的最大值。程序若假定固定的组大小，调用方应显式传入。新增后端均派发完整工作组，只有**组大小**无法整除通道数时，组内最后一个 warp 或 wave 才不满。
- 非法输入、未实现操作或运行时故障抛出 `std::runtime_error`。故障前已完成的写入会保留。执行器不会用 CPU 校验公式代算。跟踪和成本模型均按需开启。原有 C11 接口支持的目标保持不变。

## 指令覆盖范围

**NVIDIA PTX**。[解析器与执行器](../src/compute/ptx.cpp)支持 PTX 7.0–7.8 和 8.0–8.8 中的部分语法，地址宽度为 64 位。接受 `sm_70`、`sm_72`、`sm_75`、`sm_80`、`sm_86`、`sm_87`、`sm_89` 和 `sm_90`，并检查版本组合。随附样例使用面向 `sm_80` 的 PTX 7.0 和面向 `sm_87` 的 PTX 7.4。执行前检查所有入口。调度器选择尚未结束的线程中最小的 PC，逐通道应用谓词，遇到 `ret` 或 `exit` 时仅退出参与的线程。

- 支持标量参数、寄存器组、x 轴线程和块索引、通道号、带谓词的分支、选择与整数比较。支持部分 32/64 位移动、转换、低位乘法和扩宽乘法、移位、位运算、加减、最小值和最大值、除法及取余。除零和有符号除法溢出会报错。
- 支持 FP32 加减、乘法、融合乘加和带可选立即数偏移的全局访存。每次读写一个、两个或四个 32 位字，向量传输要求地址按传输宽度对齐。PTX 是虚拟指令集。加载器不接受 SASS、CUDA fatbin 或 Jetson 的 `.cubin`。参见 [NVIDIA PTX ISA](https://docs.nvidia.com/cuda/parallel-thread-execution/index.html)。

**AMD GCN 与 RDNA 2**。[加载器](../src/compute/amd_image.cpp)接受小端 AMDHSA v6 **可重定位** ELF64，使用 MessagePack 1.2 版元数据。逐项核对目标、符号、描述符重定位、波宽、寄存器数量和参数偏移。[解码器](../src/compute/amd_decode.cpp)处理选中函数的全部指令，包括运行时没有走到的分支。暂不支持代码重定位、已链接 HSACO、LDS、私有暂存区和寄存器溢出到内存。格式和指令可查阅 [LLVM AMDGPU 指南](https://llvm.org/docs/AMDGPUUsage.html)和 [AMD ISA 参考](https://gpuopen.com/amd-gpu-architecture-programming-documentation/)。

- [波执行器](../src/compute/amd.cpp)维护 SGPR、VGPR、EXEC、VCC 和 SCC。支持部分标量分支与掩码操作、立即数偏移的内核参数读取、整数运算与比较、进位链、FP32 运算与转换、全局单字和四字读写。派发包仅提供 `grid_size_x` 字段。标量全局读每波读取一个字。不支持的隐藏参数保持未定义。加载同步完成，等待和子句指令计入步数。
- FP32 使用主机默认浮点环境，倒数使用主机除法。特殊值、GPU 舍入模式、非规格化数及硬件近似误差未做一致性验证。PTX 和 AMDGPU 路径均未实现跨通道洗牌、线程间屏障、共享内存、原子操作、图形渲染、驱动或 MMIO 接入。

## 串行成本估算

```sh
./build-release/gemu run examples/compute/gfx900.elf \
  --backend gfx900 --entry pair_add --check fadd --model --json
```

PTX 和 AMDGPU 可选 `serial-v1`。`model_cycles` 将发射步数、分支数、非空全局读指令数、非空全局写指令数、访存扇区数分别乘以对应代价，再相加。带谓词的分支每发射一次计一次。同一 warp 或 wave 的同一条访存指令命中同一个对齐块时，扇区只计一次。读写字数不含内核参数和网格大小。AMD 标量全局读每波计一次，跟踪中标记为 `scope=scalar`。

下表运行 `kernels.ptx`、`gfx900.elf` 和 `gfx1030.elf` 中的 `pair_add`，**每组 64 个线程**。[快速开始](../README.zh-CN.md#快速开始)运行的是另一份程序 `shared.ptx`，**每组 128 个线程**。前者的 PTX 用 608 步，后者用 704 步，计算出的 1,003 个和相同。比较成本配置时，请固定编译产物、入口和派发形状。

| 默认设置，N = 1,003 | 步数 | 分支 | 读 / 写指令 | 32 字节扇区 | 模型周期 |
| --- | ---: | ---: | ---: | ---: | ---: |
| PTX | 608 | 32 | 64 / 32 | 378 | 1,658 |
| gfx900 | 416 | 16 | 32 / 16 | 378 | 1,130 |
| gfx1030 | 768 | 32 | 64 / 32 | 378 | 1,818 |

可用 `--cost KEY=N` 单独覆盖假设值。默认值为 `issue=1`、`branch=1`、`load=8`、`store=4`、`sector=1` 和 `sector_bytes=32`。发射代价必须为正。扇区大小必须是 4 至 4,096 之间的 2 的幂。

**不能用上表给 GPU 性能排名。** 表中各列反映不同指令层级下所选的串行规则，未计入执行重叠、缓存、驻留率与带宽，也未经真机校准。[V3D 模型](v3d-p4.zh-CN.md)和[树莓派实测](v3d-p42.zh-CN.md)独立保留。

## 复验

```sh
ctest --test-dir build-release -R '^(compute\.|cli\.compute$)' --output-on-failure
```

[库测试](../tests/compute.cpp)为十个使用 64 线程工作组的内核各覆盖 19 种规模，检查 64 位地址进位、保护区、权限故障、预算耗尽、整波不写入和开关模型复跑。[命令行测试](../tests/compute.py)独立重算输出字节和成本计数，修改指令核对语义，并验证错误输入会被拒绝。命令行测试需要 Python 3.8+。

[rotate4](../examples/compute/packed.cu) 专门检查四字访存。[PTX](../examples/compute/packed.ptx)、[GCN](../examples/compute/packed-gfx900.elf) 和 [RDNA 2](../examples/compute/packed-gfx1030.elf) 三份程序将每组四个浮点数循环移位，并按可选系数缩放。测试使用一到两个 128 线程工作组，跨步处理最多 1,003 条记录，检查尾部通道、跨越 4 GiB 边界的地址和低 32 位恰好为零的缩放系数指针。

重新生成样本需要支持 NVPTX 和 AMDGPU 的 LLVM。九个[样本摘要](../examples/compute/SHA256SUMS)对应 Homebrew LLVM 和 Clang 23.1.6。[生成器](../examples/compute/generate.py)输出共用的 LLVM IR，再执行 `llc -O2`。对于原有 [V3D 示例](v3d-p1.zh-CN.md#样本与复现)，Clang 使用[编译期声明](../examples/compute/clang_target.h)和 `-O2 -fno-unroll-loops -ffreestanding` 编译。生成器统一 PTX 空白字符。AMD 的同源样例固定每组 128 个线程。不同编译器版本可能生成不同代码。

```sh
python3 -B examples/compute/generate.py --verify
python3 -B examples/compute/generate.py --output build-release/regenerated
```

将匹配的工具放入 `PATH` 或传入 `--llc` 和 `--clang`。验证命令在临时目录逐字节比较。输出命令要求使用新目录，保留两份 IR 和九份编译产物。

## 验证 EwokOS KUDA 源码

本地已有 [ewokos.projects 源码](https://github.com/yorkiemakoto/ewokos.projects/tree/128b333046a28672a6a1e30501b762fe83446be0/kuda/libs/kuda/ops)且 `PATH` 中包含同版 Clang 时，可以从 GEMU 根目录运行这项可选检查。把最后一个参数换成本地源码目录。[脚本](../examples/compute/kuda.py)先核对源码摘要，再在临时目录编译 `vec_add`、`vec_mul`、`scale_f32` 和 `gemm`。编译使用原始 GPU 分支，不定义 `KUDA_SIM`。

```sh
python3 -B examples/compute/kuda.py build-release/gemu ../ewokos.projects
```

```text
PASS ptx sources=4 dispatches=27 outputs=12142 guards_per_dispatch=21 bitwise=yes
PASS gfx900 sources=4 dispatches=27 outputs=12142 guards_per_dispatch=21 bitwise=yes
PASS gfx1030 sources=4 dispatches=27 outputs=12142 guards_per_dispatch=21 bitwise=yes
```

固定 1,024 个元素和一个 128 线程工作组，仅把第一个输入地址偏移 4 字节，向量内核就从四字访存切换为标量访存。PTX 和 gfx1030 的写入指令数从 8 增至 32，gfx900 从 4 增至 16。独立校验还覆盖原地缩放、有无偏置、内积长度为零，以及 17 × 59 的输出矩阵。

Clang 将同一份源代码编成 `sm_87` PTX 和 AMDGPU 目标文件。本次检查不经过 Jetson SASS 模块加载器、KUDA 运行时或真实显卡。以上派发数与 CTest、四目标示例分开统计。

**为什么没有 `gemv`？** [`gemv.cu` 的 GPU 分支](https://github.com/yorkiemakoto/ewokos.projects/blob/128b333046a28672a6a1e30501b762fe83446be0/kuda/libs/kuda/ops/gemv.cu#L54) 用 `__shfl_down_sync` 跨通道归约。随附的 Clang 头文件以及 PTX 和 AMDGPU 解释器尚未支持该操作。[V3D 的 GEMV 校验](validation.zh-CN.md#验证依据)使用独立编译的镜像。
