# QEMU virt 计算设备与 EwokOS 验收

[English](README.md) · [文档索引](../../docs/README.zh-CN.md) · [寄存器与 MMU](../../docs/v3d-p3.zh-CN.md) · [P4 时序](timing.zh-CN.md)

可选的 [SysBus 设备](gemu-v3d.c)在 `qemu-system-aarch64` 进程内运行 GEMU 库。[机器补丁](qemu-11.1.4.patch)为 Arm virt 增加 `gemu-v3d=on`。默认配置和显式 `off` 均不映射窗口，不添加设备树节点，也不创建设备。常规 GEMU 构建无需 QEMU。

设备存在时，默认仍使用功能步进。增加 `-global gemu-v3d.timing=on` 可启用 [P4 模型、虚拟时钟检查与 EwokOS 对照](timing.zh-CN.md)。脚本现默认使用 `build-p4-qemu`，使新跟踪补丁和日志与 P3 构建隔离。可直接复用原 v5 镜像。

## 选择测试层次

| 目标 | 所需输入 | 验证内容 |
| --- | --- | --- |
| [脱离 QEMU 验证 MMIO](../../docs/v3d-p3.zh-CN.md) | 默认 GEMU 构建 | DMA、页面故障和中断回调 |
| [测试虚拟平台](#在仓库根目录构建和运行-qtest) | 打过补丁的 QEMU 11.1.4 | 无需客体系统，检查设备树、GIC 线路和虚拟时间期限 |
| [检查客体完成情况](#重建和运行客体) | QEMU 和 v5 镜像 | 客体读回、中断应答和等待者唤醒 |

评估客体运行结果前，请先查看[已知冷启动问题](timing.zh-CN.md#固定次数冷启动与唤醒证据)。写回正确仍需确认客体是否被唤醒。

## 在仓库根目录构建和运行 QTest

已在 Darwin arm64 上验证，使用 Apple Clang 21、CMake 4.5.1、Ninja 1.13.2、Python 3.9.6、QEMU 源码包内的 Meson 1.11.1、GLib 2.90.2、pixman 0.46.4 和 dtc 1.8.1。还需 pkg-config、zlib、libfdt 头文件和库、`fdtget`、Python venv、pip、setuptools、wheel、Bash、curl、shasum、支持 xz 的 tar 及 patch。libfdt 位于非标准目录时设置 `DTC_PREFIX`。使用不含空格的构建路径。尚未复验 Linux。

```sh
./ports/qemu/build.sh
Q=build-p4-qemu
"$Q/obj/qemu-system-aarch64" --version
ctest --test-dir "$Q/gemu" --output-on-failure
python3 -B ports/qemu/qtest.py "$Q/obj/qemu-system-aarch64" --logs "$Q/logs"
python3 -B ports/qemu/qtest_timing.py --build "$Q"
```

两个脚本均应退出 0。核对 `bitwise=1003 guards=21` 和 `lanes=114 cycles, stores=16 before IRQ, no early DONE`。若 Unix 套接字路径过长，缩短构建路径，调整相应的 `--logs` 和 `--build`。运行 Python 时不要加 `-O`，以保留断言。

[build.sh](build.sh) 按对应 Homebrew 配方中的 SHA-256 `2ec793f6eb71425797906837e05f7539df2ba580810d5bcfcbb06f2dc9b07458` 校验 `qemu-11.1.4.tar.xz`。先尝试 download.qemu.org，再尝试 MacPorts distfiles 镜像。已有源码包时可预先放入构建目录。旧版 Python 缺少 tomli 时，pip 仅在构建目录内安装 tomli 2.2.1。脚本构建启用 PIC 的 Release 库，生成私有 pkg-config 配置，在全新源码导出目录中应用补丁、复制设备源码并构建启用 TCG 的 AArch64 系统模拟器。全程不安装到宿主系统。补丁变化后可传入新的构建目录名。`JOBS` 默认为 8。

[QTest](qtest.py) 通过 QTest 和 QMP 协议连接实际二进制。它在 RAM 的 `0x41000000` 建立外部 GPU 页表，代码、uniform 和输出分别跨越不连续的物理页框。用[独立解码器](pair_add.py)从[固定的 G2D 记录](../../examples/p2/pi.gemutrace)取得输入。只有派发前的数据写入客体 RAM。显式推进虚拟时钟后，测试读取已接线的 GIC 分发器 ISPENDR8，并核对 IRQ 拉高时的 DMA 写入次数。另测非法宽度、未对齐、只读及未知地址访问、忙时拒绝提交、同 CFG0–7 换输入、屏蔽期间待决与解除屏蔽、W1C、写入 512 字后遇到无效或只读页、DMA 指向本设备或未映射区域、在途 SMS 和系统复位、重新提交以及 CORE0 和 HUB 两线同时独立置位。QTest 不含客体 ISR。

## 平台约定

```sh
"$Q/obj/qemu-system-aarch64" -cpu max -nodefaults -display none -nic none \
  -machine "virt-11.1,accel=tcg,gic-version=3,gemu-v3d=on,dumpdtb=$Q/logs/virt.dtb"
fdtget -tx "$Q/logs/virt.dtb" /v3d@b000000 reg
fdtget -tx "$Q/logs/virt.dtb" /v3d@b000000 interrupts
```

```text
0 b000000 0 40000
0 f9 4 0 fa 4
```

- 使用 `virt-11.1`、GICv3、TCG 和 `-cpu max`，或使用 QTest 加速器。QOM 路径为 `/machine/v3d`。设备树给出 `gemu,v3d-7.1`、`dma-coherent`、中断名 `core0`、`hub` 以及高电平 SPI 249 和 250，对应 INTID 281 和 282。两者均在 256 条 SPI 的范围内。平台总线使用 SPI 112–175。`info mtree` 中 virtio 结束于 `0x0a003fff`，GEMU 占用 `0x0b000000–0x0b03ffff`，平台总线起于 `0x0c000000`。
- 寄存器使用相对偏移，只接受对齐的小端 32 位事务。QEMU 在拆分前检查完整的 8 字节请求。不支持的访问返回总线错误。[MMU](../../src/v3d/mmu.cpp) 对齐到字逐个转换，支持跨越 GPU 页边界。DMA 在 RCU 保护下核对整个范围是否落在机器 RAM，使用仅允许内存的 AddressSpace 事务，向上传递失败。客体 PTE 无法递归触发设备 MMIO。
- QEMU 大锁串行化 MMIO 与虚拟定时器操作。功能模式接受 CFG0 后，回调间隔为 10,000 虚拟纳秒，每次最多执行 128 条 SIMD 指令，间隔用于让出主循环。时序模式按核心的下一个事件调度。步进前后均查询令牌和活动状态。读寄存器不推进执行。复位会取消定时器并撤销两条中断。卸载时先释放定时器，再销毁设备核心。未校准硬件时序，未模拟迁移、渲染及 Pi 电源管理。

## 重建和运行客体

[客体构建脚本](guest/build.sh)从三个固定的 Git 提交导出全新源码，校验主仓库的子模块指针，分别构建原版 GUI、追加原始 KUDA 客户端的 CPU 对照和三个 v5 测试镜像。输出目录必须未占用。默认在目录内逐个获取相应的 GitHub 对象。也可将 `EWOKOS_DIR`、`HARDWARES_DIR`、`PROJECTS_DIR` 设为本地仓库的绝对路径，支持裸仓库。实测使用本地 Git 对象。脚本不会修改源仓库或安装工具。

| 仓库 | 固定提交 |
| --- | --- |
| [EwokOS](https://github.com/MisaZhu/ewokos) | `178b1911af6651810a220025f62b33b7297523a8` |
| [hardwares](https://github.com/MisaZhu/ewokos.hardwares) | `1229431940b49153f078760d7c0d7958a06dd439` |
| [projects](https://github.com/MisaZhu/ewokos.projects) | `b3adf51aa4e58af81725299dcc07ff1f01dd1637` |

实测主机为 Darwin arm64，另需 Git、GNU Make 3.81、Homebrew `aarch64-elf-gcc` 16.2.0、GNU ld 2.47.20260726、Apple Clang、e2fsprogs 1.47.4（含 `debugfs`）。安装其他版本可能改变二进制摘要。脚本在构建目录创建交叉工具链别名和头文件链接。用 `JOBS` 调整默认的 6 路并行。客体 CPU 使用 16 KiB 页，GPU 页表使用 4 KiB 页。

[P3.5 客体补丁](guest/guest.patch)仅应用于固定版本私有导出目录，其中两份使用制表符的源文件采用零上下文差异。脚本使用 `patch -p1`。它复用 Pi 的原生计算驱动，跳过 Pi 的电源、时钟和邮箱操作。引导时保留 x0 中的设备树，读到正确节点、区域、两条中断及一致性声明后才映射 MMIO。g2dd 校验共享内存和 DMA 所有者及范围，仅为当前任务的代码、uniform 和缓冲安装页表，超时后隔离设备。客体仅注册 CORE0，HUB 的交付验证在 QTest 层。此配置仅用于可信测试程序和同步的单个在途任务。它含专用内核调用，不承担通用图形、任意着色器或驱动恢复验证。

[构建规则](guest/guest.mk)编译 [G2D 应用](guest/p35pair.c)和 [KUDA 应用](guest/p35kuda.c)。只将历史记录中的 1,012 字节 GPD3 程序放入根盘。KUDA 模块由固定版本源代码生成。全屏蔽对照通过编译宏启用，另一份[小补丁](guest/mask-second.patch)仅屏蔽第二次提交。[载荷校验](guest/check.py)逐镜像核对内核及 ELF、g2dd、两个测试程序、两个计算文件、权限和启动文件，共 27 项。重建测试全部一致。也可将变量改为含 `kernel/kernel8.img` 和 `system/root_aarch64.img` 的已有镜像副本。

```sh
G="$Q/ewokos"
./ports/qemu/guest/build.sh "$G"
python3 -B ports/qemu/guest/check.py "$G"
GUI="$G/gui"
CONTROL="$G/control"
NATIVE="$G/native-v5"
MASKED="$G/masked-v5"
SECOND="$G/second-v5"
```

### 运行验收测试

请分别执行下列命令。`all` 联合运行两个应用，其他配置包含独立的负对照。通过时末行显示 `PASS unchanged kernel and disk`。请保留每次未通过的运行目录以便排查。

```sh
python3 -B ports/qemu/accept.py "$NATIVE" --build "$Q" --test all
python3 -B ports/qemu/accept.py "$NATIVE" --build "$Q" --test pair
python3 -B ports/qemu/accept.py "$NATIVE" --build "$Q" --test kuda
python3 -B ports/qemu/accept.py "$NATIVE" --build "$Q" --test bounds
python3 -B ports/qemu/accept.py "$MASKED" --build "$Q" --test masked
python3 -B ports/qemu/accept.py "$MASKED" --build "$Q" --test kuda-masked
python3 -B ports/qemu/accept.py "$SECOND" --build "$Q" --test kuda-second
python3 -B ports/qemu/accept.py "$GUI" --build "$Q" --test smoke
python3 -B ports/qemu/accept.py "$CONTROL" --build "$Q" --test cpu
```

三种镜像共用内核 `0089a822c452cba4db1ee54e61be1f625917bbeb9c73603d9cf7ee7472f224b8`。下表列出首次交付的实测根盘 SHA-256。重建后 ext3 的 UUID 与时间会改变整盘摘要。

| 目录 | 根盘 SHA-256 | 中断策略 |
| --- | --- | --- |
| `native-v5` | `d727d4fc6417ba904356d1ca75be785163ebd89a70a0025a0648b2f5982b6269` | 每次提交前解除 DONE 屏蔽 |
| `masked-v5` | `fecbfc8f6557d65cdf8a476f626d450b7239e82b40794d2c797800f2e75e7139` | 首次提交即屏蔽 DONE |
| `second-v5` | `f12d0c3486502668b85a678c4ec1c219018498a2b8eee20341e4b32bf0af042d` | 仅第二次提交屏蔽 DONE |

[accept.py](accept.py) 在运行前后校验镜像摘要，在 `$Q/logs` 保存每次[启动](boot.py)的独立目录。`all` 在同一次启动中依次运行 `p35pair` 和 `p35kuda`，并在显式关闭和省略开关两种配置下重复。单独运行 `kuda` 时额外测试设备存在但强制使用 CPU 的情形。每次使用私有快照、禁用网络、两个虚拟 CPU、2 GiB 内存和有时限的串口会话。核查 `command.txt`、`SHA256SUMS`、`serial.log`、`qemu.log` 与 `trace.log`。最后一项包含客体数据，应妥善保管。手工启动时以 `guest` 登录，然后运行 `p35pair`、`cat /dev/log` 和 `devcmd /dev/g2d stat`。结束时仅终止对应的 QEMU 进程。

### 手动启动客体

```sh
TMPDIR="$PWD/$Q/tmp" "$Q/obj/qemu-system-aarch64" -L "$Q/qemu-11.1.4/pc-bios" \
  -machine virt-11.1,highmem=on,gic-version=3,accel=tcg,gemu-v3d=on \
  -cpu max -smp 2 -m 2048 -nodefaults -display none -nic none -monitor none \
  -serial stdio -snapshot -kernel "$NATIVE/kernel/kernel8.img" \
  -drive "file=$NATIVE/system/root_aarch64.img,format=raw,id=blk0,if=none" \
  -device virtio-blk-device,drive=blk0 -device ramfb -device virtio-tablet-device \
  -device virtio-keyboard-device -audiodev none,id=none0 \
  -device virtio-sound-device,audiodev=none0
```

单次启动可单独留证。[verify.py](verify.py) 核对证据，[reject.py](reject.py) 通过篡改副本测试旧 ISR 令牌和序号、缺失唤醒或 IAR、漏写 DMA、CPU 回退及插入 latch、busy、CURRENT_CFG 读取的情形。

```sh
RUN=$(python3 -B ports/qemu/boot.py "$NATIVE" --build "$Q" --mode on)
python3 -B ports/qemu/verify.py "$RUN"
python3 -B ports/qemu/reject.py "$RUN"
RUN=$(python3 -B ports/qemu/boot.py "$NATIVE" --build "$Q" --test kuda)
python3 -B ports/qemu/reject.py "$RUN" --test kuda
```

### 证据与边界

- `p35pair` 经 libg2dclient、g2dd 和原生 V3D 驱动使用共享缓冲区。BSP 映射设备前核对启动设备树。两个任务的 CFG0–7 完全相同。每次读取原始代码的 66 个字，执行 64 个波、2,099 步，写入 1,003 个结果。验收器遍历跟踪记录中的 PTE，按实际地址核对有效输入及每次写入，与应用打印的 1,024 个字逐位对比，包括 21 个保护字，最后独立运行 `gemu diff`。PL011 读回行必须完整，混行或缺行均拒绝。
- 只有第 0 组与历史 Pi 5 G2D 输入及程序完全匹配。4,096 字节输出 SHA-256 为 `b7d0b00a9325f3bb7ff54e4af3889478bb2a6fdbb92a4b7e2bc88580378a9622`。第 1 组同时修改两路输入，摘要为 `79a16affb7fdbcbd9c9b66ed6033bc6702b653671c1997e9e9420b4a61edfa7e`。这组使用 CPU 参考和合成的主机样本比对。Pi 捕获不含 MMIO、物理页地址或中断轨迹。本轮新中断观测均来自模拟的 GICv3 与实际运行的客体。未接触真机。
- 每次提交必须有新令牌、CORE0 拉高前完成的 DMA 写入、GIC 分发器电平变化、值为 281 的 IAR1 与 EOIR1、DONE、W1C 及清零读回。驱动必须报告匹配的 ISR 令牌、恰好递增一次的序号、对应的等待者与唤醒目标。检查拒绝 CFG0 至应答期间用轮询判定完成。提交前的队列检查与 ISR 后的维护操作单独处理。设备 IRQ 跟踪发生在核心回调内，所以拉高早于宿主退役日志，拉低早于 W1C 写入日志。
- [KUDA 验收](kuda.py)使用客体运行时的 `VideoCore VII (V3D 7.1)`，验证偏移 0 和 4 字节的 `vec_add` 及原地 `scale_f32`。每个任务按页表核对全部有效输入和 1,027 次写入。应用释放缓冲前保存 1,035 个实读字，全部派发后再打印。验收器逐字核对 CPU 参考、8 个保护字、返回码、锁定的物理区间、SSBO 读写属性、解绑及内核释放阻塞等待者的记录。v4 曾出现串口混行。v5 要求每组连续 115 行，每行 9 个字，缺行或混行均拒绝。客体模块 SHA-256 为 `917fe6ee6a0fe3b98da3ff3505e70b7c635820d36768af2ec2abc129bff1d6cc`。向量内核实际路径读取 204 个代码字中的 108 个，缩放内核读取全部 76 个。独立比对使用客体完整模块与 CPU 推导的样本。上述任务没有输入匹配的历史 Pi 结果。
- 显式关闭及省略开关的运行必须正常启动、报告设备树缺少节点、返回 `V3D unavailable` 并拒绝原生任务。旧版 `pair-v1` 在无设备时触发 g2dd 数据异常，无法通过该项检查。即使有设备，强制 CPU 后端也必须被 KUDA 严格测试拒绝。无设备的原版对照打印 `EwokOS KUDA sim (CPU)`，两组向量加法各 1,027 项通过。完整套件仍在 `q8_0_row K=256 tok=0 i=64` 得到 NaN，期望 82。CPU 对照仅验证回退，不能据此认定原生执行。

### 联合运行和中断超时

- `native-v5` 联合运行严格通过须有 5 次 CFG0 提交、5,087 次设备写入、5,153 个客体实读字、5 次 GIC 确认及 5 次内核唤醒。ISR 序号从 0 递增至 5。单独启动 KUDA 时序号从 0 至 3。两种运行分配的地址可以不同，按提交记录和页表匹配。`bounds` 要求客体拒绝 9 种错误的 DMA 或共享内存请求，并接受有效的程序请求，全程没有 CSD 提交。 见[固定次数冷启动与唤醒证据](timing.zh-CN.md#固定次数冷启动与唤醒证据)。
- `masked-v5` 的 G2D 任务写对 1,003 个结果，客体仍报告 `dispatch=-3 finish=-1`。独立启动 KUDA 时，首个 `vec_add` 写对 1,027 个结果，返回 `719`，无成功行和读回。
- `second-v5` 的第一组 `vec_add` 必须有 1,035 字完整读回和唯一一条成功的 `op`。第二组使用相同 CFG、不同输入，写对 1,027 个结果，返回 `719`，无读回。第三组不得提交。
- 对被屏蔽的提交，要求无 CORE0、GIC 确认、ISR 递增和内核唤醒，驱动超时后隔离设备。超时诊断读得 DONE 为 `0x40`，STATUS 低四位为零，掩码为 `0xffffffff`。设备已写回的事实不能代替客体完成确认。
- 对早期 G2D 镜像可用 `--test pair-v2` 复验启用、关闭和默认配置。该版本记录 ISR 的唤醒目标，未单独输出内核阻塞与释放记录。正式 v5 检查必须有这条记录。
