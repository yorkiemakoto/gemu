# 轮询何时看到 DONE？

[English](README.md) · [P4.2](../../../docs/v3d-p42.zh-CN.md) · [虚拟时间](../../../docs/v3d-p4.zh-CN.md)

**仅限主机受控模拟。** 调用方休眠时，GEMU 也能完成任务。从 CFG0 写入被接受时开始计时。D 是模型置 DONE 的时刻，O 是驱动首次读到完成证据的时刻，R 是 `v3d_g2d_run_csd` 返回的时刻。三个互不重叠的时段分别为 D、O − D 和 R − O。一次休眠可能跨越 D，再加一次休眠时长就会重复计数。

## 默认检查

在仓库根目录运行，使用新的构建目录。

```sh
b=build-p42-loop-host
cmake -S . -B "$b" -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build "$b" --target mmio_unit
ctest --test-dir "$b" -R '^v3d\.mmio\.timing$' -V
```

[MMIO 测试](../../../tests/mmio.cpp)使用仓库自带的 `pair_add` 任务。默认模型在最后一次 DMA 之后，于第 15656 周期置 DONE 并拉高已解除屏蔽的 IRQ。测试拒绝提前一周期判定完成。轮询周期分别为 1、1000、15657 时，首次读到 DONE 的时刻分别是 15656、16000、15657。最后一次未完成读数和首次完成读数给出 D 的范围，若没有前者，则从提交时刻起算。将最后一轮等待时长加到 D 上会超出这个区间。

## 可选的固定版本驱动回放

需要 Python 3.8+、主机 C++20 编译器（`CXX`，默认 `c++`）和上面构建的 Release 库。把 `EWOKOS` 和 `HARDWARES` 分别设为两个本地 Git 仓库的路径。若已有板端 SDK，将 `sdk` 设为其根目录后只运行最后一行。精简的 KUDA 主机导出包缺少驱动。

```sh
sdk="$b/sdk"
mkdir -p "$sdk/hardwares"
git -C "$EWOKOS" archive eaf3e9feac1b2521d320e4f9edb3dc04fc890a9b \
    system/gui/drivers/g2dd/g2dd.c | tar -xf - -C "$sdk"
dir=raspi5/system/libs/videocore/src
git -C "$HARDWARES" archive b8c3cae8c23c21749759ca6288a5639648493967 \
    "$dir/v3d_g2d.c" "$dir/v3d_g2d.h" | tar -xf - -C "$sdk/hardwares"
python3 -B examples/p42/loop/run.py "$sdk" "$b"
```

[run.py](run.py) 调用 [stage.py](../board/driver/stage.py) 校验源码摘要，在构建目录内提取两个版本的函数体。守护进程源码只做校验，不运行。适配层重命名函数，将寄存器指针换成按字索引的 MMIO 代理，并把 ARM 屏障映射到虚拟时钟。驱动分支、寄存器偏移、缓存维护、启动前检查和 MMU 检查均保留。[loop.cpp](loop.cpp) 通过 C11 MMIO API 执行两次 16 通道写入，逐字核对输出及保护区，休眠期间仍按设备自身的事件时刻推进。驱动轮询时屏蔽中断。

下表以 CFG0 为起点，单位为周期。寄存器读取占两周期，在中点采样。写寄存器、屏障、轮询提示和驱动读时钟各占一周期。模型标称频率为 1 GHz。三个场景分别采用自旋、驱动原有的 `usleep(500)` 并按虚拟时间准时唤醒，以及首次读前暂停 300 周期。这些 CPU 开销由实验设定。

| 场景 | 最后 DMA | D | O | R | 完成证据 | `last_before` | `done_after` |
| --- | ---: | ---: | ---: | ---: | --- | ---: | ---: |
| 自旋 | 213 | 220 | 221 | 238 | 忙转闲 | 212 | 222 |
| 让步 | 213 | 220 | 500008 | 500025 | DONE 锁存 | 2 | 500009 |
| 晚采样 | 213 | 220 | 303 | 320 | DONE 锁存，漏采忙态 | 缺失 | 304 |

原版（`plain`）、关闭记录（`off`）和零开销打点（`zero`）的每次驱动 MMIO 操作、数值和时刻必须一致。最后两列来自 `zero`，用上一次未成功轮询的开始时刻和成功后的时间戳限定完成区间。若缺少 `last_before`（输出为 0），则回到提交时间窗。只看成功读的区间可能完全错过 D。让步时成功读的区间为 [500007, 500009]，500000 周期的休眠已包含在 R 内。仅 D 加上休眠就会超过 R。

把每次额外打点的开销设为两周期（`cost2`）后，自旋路径改为第 223 周期读到锁存，第 246 周期返回。D 仍为 220。本实验没有测量客体、IPC、ISR、调度器或实板延迟。GEMU 用 CSD 状态低四位表示忙态，完成时将 CURRENT_CFG4 清零。板端采样所用的 `0x400` 和驱动以 CFG4 全 1 判定退出的后备路径有不同语义，本例不使用。
