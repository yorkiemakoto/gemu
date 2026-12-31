# V3D 7.1 MMIO 计算设备

[文档索引](README.zh-CN.md) · [English](v3d-p3.md) · [C ABI](api.zh-CN.md) · [验证](validation.zh-CN.md)

通过 [C11 总线接口](../include/gemu/mmio.h)提供 RAM、DMA 和中断回调，每次运行一个[计算作业](../src/v3d/mmio.cpp)。[MMU](../src/v3d/mmu.cpp) 遍历调用方提供的页表，[QPU 调度器](../src/v3d/execute.cpp)在多次调用间继续执行。无需安装 QEMU。

## 在仓库根目录运行

使用[默认 Release 构建](../README.zh-CN.md#快速开始)。最后一条命令故意撤销页面访问权限，两次故障均应被正确处理并通过测试。

```sh
ctest --test-dir build-release -R mmio --output-on-failure
./build-release/tests/mmio_c11 examples/v3d/lanes.bin
./build-release/tests/mmio_unit pair_add examples/p2/pi.gemutrace
./build-release/tests/mmio_unit pages examples/p2/pi.gemutrace
```

```text
PASS MMIO lanes=16 stores=16 CORE0_IRQ=1,0
PASS MMIO pair_add Pi=CPU=GEMU bitwise=1003 guards=21 waves=64 steps=2099 repeat=changed CORE0_IRQ=1,0,1,0
PASS contained group=4 wave=0 pc=25 word=0x3808318c3803f00c: TMU lane=0 invalid PTE VA=0x50307000 PTE_PA=0x2a0140c1c value=0x0
PASS contained group=4 wave=0 pc=25 word=0x3808318c3803f00c: TMU lane=0 read-only PTE VA=0x50307000 value=0x102a0407
```

[C11 示例](../examples/p3/lanes.c)使用 4 GiB 以上的 RAM。两次步进分别停在 TMU 等待指令之前和线程结束处。[集成测试](../tests/mmio.cpp)仅用 [parse_trace](../src/v3d/trace.cpp) 解析镜像、绑定和重定位信息。RAM 构造器只能取得输入派发。设备只接收寄存器写入和 DMA 回调。测试不调用 replay、BO 提交或回退内核。

- [Pi 记录](../examples/p2/pi.gemutrace)来自历史 **G2D 客户端**捕获，不含 MMIO 轨迹、PTE、IRQ 日志或硬件地址。这里的寄存器写入、地址和中断均在主机重建或观测。独立 MMIO 测试未使用真机或客体系统。
- 代码、uniform 和输出分别跨越两个物理不连续的页。RAM 起点 PA 为 `0x2a0000000`。输出 VA 为 `0x50306800`，前 512 个字在页表后的第 14 号页框，后 512 个字在第 7 号页框。逐字比对 Pi 输出以及独立的双精度加法再舍入至 FP32 的结果。除 1003 个写入位置外，比对整段 RAM 与初值。仅篡改预期第 997 项后，设备全部输出不变。
- 每次 IRQ 回调都记录顺序、线路、电平和已提交的 DMA 写次数。执行 2075 步时没有事件，再执行 24 步后 CORE0 拉高，此前已写入 1003 次。确认中断，仅修改输入 B，重写完全相同的 CFG0–7。要求产生新令牌，又读取 B 共 1003 次，结果不同且正确，并独立触发、确认第二次 IRQ。另测屏蔽期间完成、解除屏蔽补发、待决合并、中途复位、过期事件、DMA 失败、非法访问和地址溢出。
- 先让地址转换进入缓存，再撤销输出第二页或清除其可写位。仅前 512 次写入保留。故障通道触发 HUB，无 CORE0 完成事件。检查其余全部 RAM，分别清除两处锁存状态，将第二页重映射到第 26 号页框，失效后重新运行。

## 依据与边界

**公开资料。** [BCM2712 设备树](https://github.com/raspberrypi/linux/blob/bba53a117a4a5c29da892962332ff1605990e17a/arch/arm64/boot/dts/broadcom/bcm2712.dtsi#L1222-L1236)给出 HUB、CORE0、SMS 相对 `0x1002000000` 的偏移 `0`、`0x8000`、`0x30800`，大小分别为 `0x4000`、`0x6000`、`0x700`。HUB 和 CORE0 分别使用独立的高电平 SPI 250 和 249，在这款 Pi 上 CORE0 对应 INTID 281。[Linux v6.16 寄存器定义](https://github.com/torvalds/linux/blob/v6.16/drivers/gpu/drm/v3d/v3d_regs.h)、[中断处理](https://github.com/torvalds/linux/blob/v6.16/drivers/gpu/drm/v3d/v3d_irq.c#L85-L249)、[提交顺序](https://github.com/torvalds/linux/blob/v6.16/drivers/gpu/drm/v3d/v3d_sched.c#L410-L424)和[页表实现](https://github.com/torvalds/linux/blob/v6.16/drivers/gpu/drm/v3d/v3d_mmu.c#L24-L131)交叉印证布局与操作。公开的 [Pi 5 debugfs 记录](https://github.com/davidscarth/edge-ai-study/blob/3d1fe899714f2768bb63b1bbdc9e43ff40b09399/artifacts/pi5_v3d_ident.txt)及[解码实现](https://github.com/torvalds/linux/blob/v6.16/drivers/gpu/drm/v3d/v3d_debugfs.c)表明 7.1.10.16 配置有一个核心、三个切片、12 个 QPU 和三个 TMU。这是另一台设备的解码信息。

**EwokOS 驱动依据。** 本地主检出为 `b547b131e`，未初始化硬件子模块。只读核对了 `origin/master` **178b1911a** 和它锁定的 hardwares **122943194**。[g2dd](https://github.com/MisaZhu/ewokos/blob/178b1911af6651810a220025f62b33b7297523a8/system/gui/drivers/g2dd/g2dd.c#L2396-L2533) 传递请求，[vc_cl](https://github.com/MisaZhu/ewokos.hardwares/blob/1229431940b49153f078760d7c0d7958a06dd439/raspi5/system/libs/videocore/src/vc_cl.c#L154-L201) 解析 SSBO 地址。即使[客户端槽位轮转](https://github.com/MisaZhu/ewokos.hardwares/blob/1229431940b49153f078760d7c0d7958a06dd439/raspi5/system/libs/kuda/src/backend.c#L76-L83)，[v3d_3d_cl_dispatch](https://github.com/MisaZhu/ewokos.hardwares/blob/1229431940b49153f078760d7c0d7958a06dd439/raspi5/system/libs/videocore/src/v3d_3d.c#L3111-L3185) 仍会将 uniform 展开到可重复使用的 DMA 缓冲区。[v3d_g2d.c](https://github.com/MisaZhu/ewokos.hardwares/blob/1229431940b49153f078760d7c0d7958a06dd439/raspi5/system/libs/videocore/src/v3d_g2d.c#L49-L149) 与本地 hardwares `515ee7816` 对应文件逐字节相同，SHA-256 为 `debc81c9830d3d3b4d275c194dd7bebb43e7dd75c5d2d2daf2378955132df2d7`。[P2 SDK 及捕获来源](v3d-p2.zh-CN.md)单独记录。

**模型选择与待核实项。** 下表列出 GEMU 的复位和读回值。芯片完整上电默认值、未公开 IDENT 位及精确缓存和中断时序仍待核实。未证实的 IDENT 字段读零。复位禁用转换、清除配置、计数及待决状态、屏蔽两组中断并撤线。驱动明确写入 [MMU 配置](https://github.com/MisaZhu/ewokos.hardwares/blob/1229431940b49153f078760d7c0d7958a06dd439/raspi5/system/libs/videocore/src/v3d_g2d.c#L747-L792)和[中断屏蔽位](https://github.com/MisaZhu/ewokos.hardwares/blob/1229431940b49153f078760d7c0d7958a06dd439/raspi5/system/libs/videocore/src/v3d_g2d.c#L1014-L1047)。初始屏蔽及缓存状态是主机模型选择。本阶段不覆盖 PM、固件时钟、渲染、打包超级组、硬件发射顺序、迁移或完整设备仿真。

## 寄存器约定

[驱动映射的 0x40000 字节窗口](https://github.com/MisaZhu/ewokos.hardwares/blob/1229431940b49153f078760d7c0d7958a06dd439/raspi5/system/libs/videocore/src/v3d_g2d.c#L1144-L1169)仅接受对齐的小端 32 位访问。下表十六进制偏移均**相对于所列区域**。不支持的偏移、方向、宽度或控制编码返回错误。RO 为只读，WO 为只写，RW 为读写，W1C 为写 1 清除相应位。未另列的复位值为零。

| 区域和偏移 | 访问与语义 |
| --- | --- |
| HUB 00，08/0c/10/14 | AXICFG RW 最大长度 [3:0]。IDENT0–3 RO 依次为 `42554856`（[VHUB 探测](https://github.com/MisaZhu/ewokos.hardwares/blob/1229431940b49153f078760d7c0d7958a06dd439/raspi5/system/libs/videocore/src/v3d_g2d.c#L953-L958)）、`80117`（MSO、单核心、修订 1、版本 7）、`100`（MMU）、`a10`（IP 修订 10、索引 16）。 |
| CORE0 00/04 | IDENT0/1 RO `07000000`、`1431`。版本 [31:24]，然后为每切片 TMU 数 [15:12]、每切片 QPU 数 [11:8]、切片数 [7:4]、修订号 [3:0]。见[探测代码](https://github.com/MisaZhu/ewokos.hardwares/blob/1229431940b49153f078760d7c0d7958a06dd439/raspi5/system/libs/videocore/src/v3d_g2d.c#L1225-L1254)。 |
| SMS 400、00 | 按[上电顺序](https://github.com/MisaZhu/ewokos.hardwares/blob/1229431940b49153f078760d7c0d7958a06dd439/raspi5/system/libs/videocore/src/v3d_g2d.c#L653-L675)向 400 写位 29，再向 00 写 4 复位设备。两处立即读回空闲。AXICFG 写 15。独立的 [PM_GRAFX 复位](https://github.com/MisaZhu/ewokos.hardwares/blob/1229431940b49153f078760d7c0d7958a06dd439/raspi5/system/libs/videocore/src/v3d_g2d.c#L960-L980)由平台负责。运行故障不会自动触发 PM 恢复。 |
| HUB 1000 | MMUC_CONTROL RW 使能位 0、刷新位 1、刷新中位 2。命令立即完成。 |
| HUB 1200 | MMU_CTL RW 使能位 0、TLB 清除位 2、清除中位 7。写权限故障的 INT/ABORT/W1C 分别为位 10/11/12。无效页使能位 16，INT/ABORT/W1C 为位 18/19/20。接受驱动初始化的 CAP 位 25/26/27，不执行地址上限检查机制。 |
| HUB 1204、1230 | RW 页表 PFN 和非法页 PFN，后者使能位 31。故障中止任务。不重定向、不旁路、不合成尾部请求。 |
| HUB 1208/120c/1210、122c、1234、1238 | RO HIT/MISSES/STALLS 在统计关闭时为零。VIO_ID 选取 L2T 类别中的 0。VIO_ADDR 保存位 35:4，主机诊断含完整 VA。DEBUG_INFO `660` 表示 36 位 PA 和违规地址宽度（30 加对应字段），按[驱动诊断](https://github.com/MisaZhu/ewokos.hardwares/blob/1229431940b49153f078760d7c0d7958a06dd439/raspi5/system/libs/videocore/src/v3d_g2d.c#L813-L855)与 [Linux 宽度计算](https://github.com/torvalds/linux/blob/v6.16/drivers/gpu/drm/v3d/v3d_drv.c#L351-L371)推导。普通 QPU VA 为 32 位。 |
| CORE0 20/24，30/34/38 | RW L2CACTL 使能、禁用、清除位 0/1/2，SLCACTL 的四组清除字段从位 0/8/16/24 开始。L2TCACTL 用 TMUWCF 位 8，或启动位 0 加模式 [2:1] 取 0 刷新、2 清理。范围起止 RW。[缓存操作](https://github.com/MisaZhu/ewokos.hardwares/blob/1229431940b49153f078760d7c0d7958a06dd439/raspi5/system/libs/videocore/src/v3d_g2d.c#L514-L601)基于一致 DMA 同步完成，命令位自动清零。 |
| 两区均有 50/58/5c/60/64 | RO 原始状态、WO W1C、RO 屏蔽状态（复位 `ffffffff`）、WO 置屏蔽和解除屏蔽。CORE0 DONE 位 6。HUB 无效页位 4、写违规位 5。任一未屏蔽状态位有效时对应线路拉高。屏蔽保留待决位。需分别清除 [MMU_CTL 与 HUB](https://github.com/MisaZhu/ewokos.hardwares/blob/1229431940b49153f078760d7c0d7958a06dd439/raspi5/system/libs/videocore/src/v3d_g2d.c#L926-L928)。 |
| CORE0 900，930–94c，958–974 | RO STATUS 排队位 0、当前任务位 1、活动数 [3:2]、成功完成数 [11:4]（模 256）。RW QUEUED_CFG0–7，RO CURRENT_CFG0–7。接收后立即可见快照。成功时 CURRENT_CFG4 置零，这是根据[存在分歧的退役观测](https://github.com/MisaZhu/ewokos.hardwares/blob/1229431940b49153f078760d7c0d7958a06dd439/raspi5/system/libs/videocore/src/v3d_g2d.c#L1103-L1121)作出的模型选择。未实现 CURRENT_ID 和 INT_SET。 |

## 地址转换、提交与完成

1. [Pi 5 CPU 配置](https://github.com/MisaZhu/ewokos.hardwares/blob/1229431940b49153f078760d7c0d7958a06dd439/raspi5/kernel/config.mk#L18-L20)选择 [16 KiB 页](https://github.com/MisaZhu/ewokos/blob/178b1911af6651810a220025f62b33b7297523a8/kernel/platform/aarch64/arch/common/include/mm/mmudef.h#L10-L22)。[GPU 页表](https://github.com/MisaZhu/ewokos.hardwares/blob/1229431940b49153f078760d7c0d7958a06dd439/raspi5/system/libs/videocore/src/v3d_g2d.c#L677-L792)独立使用 4 KiB 页。从外部客体 RAM 的 `(PT_PA_BASE << 12) + 4 * (VA >> 12)` 读取 32 位 PTE。有效位 28 允许读取及取指，可写位 29 额外允许写入，无独立执行权限位。客体 PA 用 64 位运算计算 `((PTE & 0xffffff) << 12) | (VA & 4095)`。拒绝地址溢出、未对齐字、保留 PFN 位和大页。客体地址不会转换成宿主指针。
2. 依次写入页表和非法页 PFN、CTL `060d0c01`、MMUC 1 和 3，最后读改写置 CTL 位 2。启用 MMUC 时模型缓存有效转换。刷新与 TLB 清除都会使缓存失效。空闲时重映射后应失效。要求启用转换、无效页检查及无效页和写故障中止。页表或数据总线失败会停止任务并报告主机错误。只有使能 INT 的已建模 MMU 故障会锁存 HUB 状态。
3. [刷新](https://github.com/MisaZhu/ewokos.hardwares/blob/1229431940b49153f078760d7c0d7958a06dd439/raspi5/system/libs/videocore/src/v3d_g2d.c#L1930-L1979)展开的 uniform、标量暂存和 SSBO 范围，清除残留 DONE 并解除 CORE0 对应屏蔽。[依次写 CFG1–7，最后单写 CFG0](https://github.com/MisaZhu/ewokos.hardwares/blob/1229431940b49153f078760d7c0d7958a06dd439/raspi5/system/libs/videocore/src/v3d_g2d.c#L1983-L2036)。CFG0–2 的 [31:16] 为 XYZ 组数，偏移为零。CFG3 存放组大小 [7:0]（0 表示 256）、每超级组一组 [11:8]、批次数减一 [19:12]、零或准确的末超级组编号 [25:20]。该版本驱动[默认选择后者](https://github.com/MisaZhu/ewokos.hardwares/blob/1229431940b49153f078760d7c0d7958a06dd439/raspi5/system/libs/videocore/src/v3d_g2d.c#L1556-L1566)，8 组各 128 项得到 `00707180`。修订 10 的 CFG4 直接写 **64 批**。CFG5 为 8 字节对齐代码 VA 加 NaN 传播、单段、线程位 2/1/0。CFG6 为字对齐的 uniform VA，CFG7 为零。
4. 每次接受 CFG0 都产生独立提交。后续暂存 CFG1–7 不改变快照。忙时拒绝 CFG0 和 MMU 重配。代码与 uniform 没有长度寄存器，按需获取，限制为 65536 个指令位置、16384 个 uniform 字和一千万步。步进之间保留波状态。成功 DMA 写入先于 DONE。故障丢弃待提交写包并保留已写数据。[确认 DONE、屏蔽并清理输出](https://github.com/MisaZhu/ewokos.hardwares/blob/1229431940b49153f078760d7c0d7958a06dd439/raspi5/system/libs/videocore/src/v3d_g2d.c#L2159-L2199)。真实硬件在通知后仍可能需要排空写入，GEMU 保证先写回再发 IRQ。

### 作业没有进展时

先检查提交令牌和设备状态。读取寄存器不会推进任务。已完成却未收到中断时，分别检查原始 DONE 和屏蔽位。若出现 HUB 故障，核对出错的 VA、页表项和写权限，重试前分别清除两处故障锁存。

## SysBus 接入点

每个设备实例创建一个 `gemu_mmio`。通过 4 字节小端 MemoryRegion 传入相对偏移，将失败事务转换为总线错误。DMA 使用可检查结果的客体地址空间事务并向上传递失败。将两个 IRQ 回调接到独立的电平输出，映射地址和中断号由机器选择。成功写 CFG0 后查询提交令牌，调度 bottom half 或定时器。每次用保存的令牌和有限预算调用 `gemu_mmio_step`。仅在同一令牌仍活动时继续调度。读取寄存器不会推进执行。复位或卸载时取消已调度回调，取消后才销毁。实际的 virt 布线、QTest 和客体 ISR 证据见 [QEMU 11.1.4 适配](../ports/qemu/README.zh-CN.md)。

启用虚拟时间时，按 [P4 推进与截止时刻约定](v3d-p4.zh-CN.md)调度，替代功能步进。令牌、复位、DMA 和 IRQ 的约定保持不变。
