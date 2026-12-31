# V3D 7.1 与 kudacc 镜像调研

[文档索引](README.zh-CN.md) · [当前支持矩阵](v3d-p1.zh-CN.md) · [主机验证](validation.zh-CN.md) · [English](v3d.md)

这份格式说明可用于检查 kudacc 文件和定位加载错误。下文记录的是所查阅版本的编译器和驱动。GEMU 实际支持的字段和指令见[执行范围](v3d-p1.zh-CN.md#执行范围)。例如，驱动能描述寄存器溢出暂存区和打包工作组，解释器会拒绝这两种情况。文末保留[最初的比较计划](#p0-提出的接入与真机差分验收路线)。

## 检查随附镜像

按[快速开始](../README.zh-CN.md)完成构建后，在仓库根目录读取容器标识，再反汇编指定入口。

```sh
od -An -tx1 -N 8 examples/v3d/kernels.v3d
./build-release/gemu v3d disasm examples/v3d/kernels.v3d --entry pair_add
```

预期前八字节为 `4b 56 44 37 01 00 00 00`（KVD7 v1），共有 33 条指令，PC 从 0 到 32。遇到 KFAT 文件先定位架构 71 的载荷。如果文件头正确而记录表校验失败，先检查下文两种记录大小，再查 QPU 指令。

## 证据范围

[Mesa V3D 文档](https://docs.mesa3d.org/drivers/v3d.html) 将 Raspberry Pi 5 对应到 V3D 7.1，[Linux V3D 文档](https://docs.kernel.org/gpu/v3d.html) 说明 CSD 的计算派发职责。下面的位域依据公开实现和本机源码，不能视为完整硬件规格。EwokOS 的 [kudacc 说明](https://github.com/MisaZhu/ewokos/blob/master/docs/wiki/31-kudacc.zh.md) 给出了编译流程，但 SSBO 上限存在版本差异。

早期调研中，`ewokos` 的 `b547b131e` 未展开硬件子模块，`ewokos.projects` 的 `128b3330` 仅有 nv/qc 两种 kudacc 后端。下表列出本页采用的配套源码快照。

| 项目 | 本机核对版本 | 关键入口 |
| --- | --- | --- |
| EwokOS | `9bd32e040` | [g2dclient.h 的程序头与派发结构](https://github.com/MisaZhu/ewokos/blob/9bd32e040022ccb0486e72a5c1f2197b23119d6f/system/gui/libs/g2dclient/include/g2dclient/g2dclient.h#L651-L872) |
| ewokos.projects | `450d81ee` | [driver.c](https://github.com/MisaZhu/ewokos.projects/blob/450d81eef9f4a0b3a2fde507f991bc8c2347a534/kudacc/src/driver.c)、[kudacc-v3d 写入端](https://github.com/MisaZhu/ewokos.projects/blob/450d81eef9f4a0b3a2fde507f991bc8c2347a534/kudacc/backends/v3d/main.c)、[verify_v3d.c](https://github.com/MisaZhu/ewokos.projects/blob/450d81eef9f4a0b3a2fde507f991bc8c2347a534/kudacc/tests/verify_v3d.c) |
| ewokos.hardwares | `515ee781` | [v3d_kuda_image.h](https://github.com/MisaZhu/ewokos.hardwares/blob/515ee781686b59284efb1446d0d04ea14485215a/raspi5/system/libs/kuda/include/v3d_kuda_image.h)、[v3d_module_parse](https://github.com/MisaZhu/ewokos.hardwares/blob/515ee781686b59284efb1446d0d04ea14485215a/raspi5/system/libs/kuda/src/image.c)、[v3d_launch](https://github.com/MisaZhu/ewokos.hardwares/blob/515ee781686b59284efb1446d0d04ea14485215a/raspi5/system/libs/kuda/src/backend.c#L708-L849) |

## 从文件到代码

`--target raspi5` 选择 kudacc-v3d。后端消费带 GLSL 的 kmeta，经 pglcompiler 和 v3dcompiler 生成 compute 程序，打包 KVD7。驱动还可能把它放入 KFAT。读取时从文件魔数分流，不能依据 `.v3d` 后缀推断容器。以下均为小端，偏移和长度以字节为单位，除非注明 dword（4 字节）。

1. **可选 KFAT v1**。12 字节头为 magic、u16 version、u16 entry_count、u32 total_bytes。每条记录含 6 个 u32，依次为 arch、kind、offset、size、flags、reserved。V3D 的 arch=71、kind=4，payload 相对外层起点按 8 字节对齐。[kfatbin.h](https://github.com/MisaZhu/ewokos.projects/blob/450d81eef9f4a0b3a2fde507f991bc8c2347a534/kuda/libs/kuda/src/kfatbin.h) 定义格式，[module.c](https://github.com/MisaZhu/ewokos.projects/blob/450d81eef9f4a0b3a2fde507f991bc8c2347a534/kuda/libs/kuda/src/module.c#L129-L174) 按架构选取后传给后端。
2. **KVD7 v1**。头长 32，8 个 u32 依次为 `0x3744564b`、1、header_bytes、total_bytes、kernel_count 和 3 个保留字。后接连续记录表，当前加载器允许 1…128 个内核。每个 blob 的偏移相对 KVD7 起点，按 8 对齐，最后一个 blob 的结尾就是写入端的 total_bytes。
3. **GPD3 v6**。每个 blob 含固定程序头和计算载荷。[v3d_blob.c](https://github.com/MisaZhu/ewokos.hardwares/blob/515ee781686b59284efb1446d0d04ea14485215a/raspi5/system/libs/v3dcompiler/v3d_blob.c#L191-L200) 依次写入 QPU 字、uniform 类型数组、uniform 数据数组。VS、FS、coord、CS2 的指令数与 cs_is_geom 必须为 0，工作组形状、shared 和 spill 须与外层记录一致。

### 当前 KVD7 记录（584 字节）

本机通过 Clang 的 `-fdump-record-layouts-complete` 核对结构体偏移，再用小端逐字段读取样本。C 写入端直接输出结构体，必须考虑 ABI 填充。

| 记录内偏移 | 类型 | 含义 |
| --- | --- | --- |
| 0 | char[128] | 内核名，末字节为零 |
| 128、132 | u32 × 2 | blob_offset、blob_bytes |
| 136、148、152、156 | u32[3]、u32 × 3 | local_size、shared_size、spill_size、uniform_dwords |
| 160…176 | u16 × 9 | nparams、param_base、param_total、pointer_count、scalar_count、null_mask_dword、null_mask_present、rows_per_group、grid_stride |
| 178、184 | u16[3] 各一组 | gdim_dwords、bdim_dwords，未使用项为 0xffff |
| 190 | 32 × 8 字节 | 每项为 u16 ordinal、offset、size、flags，offset 相对参数窗口，flags 位 0 标记行数 |
| 446 | u8[8] | 各 SSBO 绑定对应的指针参数序号 |
| 454 | 32 × 4 字节 | 每项为 u16 ordinal 与 uniform_dword，末尾另有 2 字节记录填充 |

参数数目 1…32。编译器的 param_base 为 0x160，4 字节标量和 8 字节指针按自身大小对齐。参数必须落在 param_total 内。反射出的标量、可选空指针掩码和网格维度均要满足 uniform_dwords 的边界，该派发窗口上限为 64 dword。当前编译子集最多 8 个 SSBO，三维 local_size 各自非零且乘积最多 256，拒绝共享内存和 shuffle。spill_size 表示每线程溢出暂存区的字节数。

**同版本有两种布局。** [硬件仓库提交 5065e8e7](https://github.com/MisaZhu/ewokos.hardwares/commit/5065e8e7a8149fc9dd95bae369a67377e6fa01dc) 把 SSBO 上限从 4 改到 8，版本号仍是 1。旧版 scalars 从 450 开始，记录长 580。部分说明文字仍写 4。[独立加载器](../src/v3d/image.cpp)对两种布局都做验证，仅接受恰有一种成立的输入。[宿主 KUDA 移植](v3d-p24.zh-CN.md)则固定使用支持四个绑定的 BSP。单核文件首个 blob 的对齐可能掩盖记录长度差异。

### GPD3 程序头与样本

GPD3 头长 684。偏移 0、4、24 分别是 u32 magic=`0x33445047`、version=6、payload_bytes。608、612 为 u32 `cs_qpu_words=W`、`cs_num_uniforms=U`。616 起是三个 local_size，628、632 为 shared 和 spill，636…638 为三个字节的 threads、single_seg、is_geom，644 为 cs2_qpu_words。

计算载荷应满足 `blob_bytes = 684 + payload_bytes`，`payload_bytes = 4 × (W + 2U)`，U ≤ 16384。W 是 32 位字数，需额外验证非零且为偶数，再解出 W/2 条指令。首条指令从 blob+684 开始，未按 8 字节对齐，必须逐字节读取或复制，不能直接转换成 uint64 指针。两段 uniform 数组各 U 个 u32，与每次派发的标量窗口长度互相独立。

本机用独立脚本只读拆出两份现有 `ops.v3d` 的 KFAT 条目，逐条核对 GPD3 魔数、版本、范围、上述长度等式、指令字数、local_size、shared 和 spill。样本未复制进仓库，也未重新编译。

| KFAT 文件 SHA-256 前 12 位 | 外层字节数 | KVD7 偏移 / 长度 | 核数 × 记录长度 | 首个 vec_add 的 blob 偏移 / 长度 | W / U |
| --- | ---: | --- | --- | --- | --- |
| `cc20e0edacb9` | 218844 | 40 / 218804 | 55 × 584 | 32152 / 1668 | 204 / 21 |
| `00586f9d0213` | 165436 | 40 / 165396 | 39 × 580 | 22656 / 1684 | 208 / 21 |

55 核版内层与同目录的裸 `ops_all.v3d` 逐字节相同（SHA-256 前缀 `5d8a22ca9424`）。其 vec_add 的 local_size 为 128×1×1，前三个参数是指针，第四个为标量，长度 28 字节。标量占 uniform[0]，网格 x 与块 x 分别占 [1]、[2]。实际代码 102 条，另有 21 对 uniform 描述。

## 7.1 指令与派发

按本机 Mesa 的 [qpu_pack.c](https://github.com/MisaZhu/ewokos.hardwares/blob/515ee781686b59284efb1446d0d04ea14485215a/raspi5/system/libs/v3dcompiler/mesa/src/broadcom/qpu/qpu_pack.c) 和 [qpu_instr.h](https://github.com/MisaZhu/ewokos.hardwares/blob/515ee781686b59284efb1446d0d04ea14485215a/raspi5/system/libs/v3dcompiler/mesa/src/broadcom/qpu/qpu_instr.h)，从低位 0 编号。MUL 字段非零走 ALU 解码。为零且 `(sig & 24) == 16` 走分支解码，其余顶层类别拒绝。

| ALU 位段 | 用途 |
| --- | --- |
| 63…58、57…53 | MUL 操作码、信号表索引 |
| 52…46 | 条件和标志，部分信号改作目标地址与 magic 位 |
| 45、44、43…38、37…32 | MM、MA、MUL 与 ADD 写地址 |
| 31…24 | ADD 操作码 |
| 23…18、17…12、11…6、5…0 | 读地址 C、D、A、B，分别供 MUL 和 ADD 使用 |

7.1 要联合操作码、B 或 D 和信号解码。信号表含 THRSW、LDUNIF、LDTMU 和各输入的小立即数选择。[Mesa 对 7.1 舍入指令的修正](https://chromium.googlesource.com/external/gitlab.freedesktop.org/mesa/mesa/%2B/78425bb3d03e90842154a5dfd4d3ed234fe55840) 与本机 `v3d71_qpu_add_unpack` 一致，FROUND 组的输入解包取 B[3:2]。样本 vec_add 首字 `0x38403186bb03f000` 对应 MUL=14、D=63 与 ADD=187、B=0，两槽均 NOP，但 sig=2 仍加载 uniform，不能跳过该字。

分支重新解释这些位。位 34…32 是条件，22…21 是 MSFIGN，17…15 是 BDU，14 是 UB，13…12 是 BDI，11…6 是读地址 A。偏移由 `(bits[31:24] << 24) | (bits[55:35] << 3)` 组成。[qpu_schedule.c](https://github.com/MisaZhu/ewokos.hardwares/blob/515ee781686b59284efb1446d0d04ea14485215a/raspi5/system/libs/v3dcompiler/mesa/src/broadcom/compiler/qpu_schedule.c#L2926-L2978) 的相对分支按三条延迟槽后的 PC+4 计算字节位移，还要处理 uniform 流跳转。编译器在程序结尾调度 THRSW，不能把每个 THRSW 都当作 V1 的 END。

运行时 `v3d_module_parse` 校验并保留镜像，`v3d_launch` 按需上传，按编译的 local_size 重算组数。rows_per_group 和 grid_stride 可再调整网格，本快照的后者限制 x 方向至 24 组。随后绑定指针和标量，经 g2d CL 调用 [vc_cl_program / vc_cl_dispatch](https://github.com/MisaZhu/ewokos.hardwares/blob/515ee781686b59284efb1446d0d04ea14485215a/raspi5/system/libs/videocore/src/vc_cl.c)。[expand_uniforms](https://github.com/MisaZhu/ewokos.hardwares/blob/515ee781686b59284efb1446d0d04ea14485215a/raspi5/system/libs/videocore/src/v3d_3d.c#L1748-L1910) 将类型 0、1、19、31、32 分别解释为常量、派发窗口索引、SSBO 地址、spill 地址和每线程 spill 大小。[CSD 提交](https://github.com/MisaZhu/ewokos.hardwares/blob/515ee781686b59284efb1446d0d04ea14485215a/raspi5/system/libs/videocore/src/v3d_g2d.c#L1864-L2018) 以 16 个调用为一批，可组合工作组。CFG0…2 表达三维组数，CFG3 编码分组，CFG4 是批次相关计数，CFG5/6 含代码和 uniform 地址。cs_threads 影响硬件线程配置，不能作为 SIMD 宽度。

## P0 提出的接入与真机差分验收路线

1. 独立实现只读、定长小端容器解析。校验实际文件长度、表项乘法、偏移、重叠、参数序号和标量范围。用匹配版本的 verify_v3d 与真实加载路径核对裸镜像和 KFAT，覆盖截断、错架构、旧记录和歧义记录。
2. 固定 Mesa 版本，先对真实指令与其反汇编逐字比对，再构造带双发射、标志、分支延迟槽和 uniform 消费的最小程序。待验证项包括双槽读写次序、THRSW 结束条件、TMU 请求和返回顺序、条件掩码及浮点特殊值。未支持的字段须报告内核名、PC 和原始字。
3. 对齐启动参数和地址转换，核实 64 位 KUDA 指针到设备 IOVA 的映射、supergroup 与线程索引、grid_stride、空指针及 spill 的语义。先做整数读写与向量运算，再做多组归约，避免用 CPU 算子代替缺失实现。
4. 获得真机验证授权后，用相同镜像摘要、内核名、输入字节、参数和网格，在 Pi 5、模拟器和独立参考上比较。覆盖 1、15、16、17、127、128、129 和多组尾块，记录固件、硬件修订、编译器提交和实际派发形状。整数输出及缓冲区哨兵要求逐位一致。浮点先约定误差、NaN 和非正规数规则。重复执行后保留首个差异的索引、期望值、实测值和模拟器 PC。[P2.2](v3d-p2.zh-CN.md) 已完成 1003 个元素的同镜像真机对拍，其他形状仍待真机验证。
