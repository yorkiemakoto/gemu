# GEMU

[English](README.md) · 简体中文 · [文档索引](docs/README.zh-CN.md) · [贡献指南](CONTRIBUTING.zh-CN.md) · [GitHub](https://github.com/yorkiemakoto/gemu)

GEMU 在 CPU 上执行 SIMD16 计算程序。无需 GPU，就能用独立的 CPU 参考结果校验小型内核、检查 QPU 指令并复现访存错误。

| 后端 | 输入 | 接口 |
| --- | --- | --- |
| [GPUEMU-V1（P0）](docs/isa.zh-CN.md) | 实验指令集，每条 64 位，以十六进制文本表示，支持 32 位无符号整数运算 | `gemu run` · [C11 ABI](include/gemu/gemu.h) |
| [V3D 7.1（P1）](docs/v3d-p1.zh-CN.md) | 原生 QPU 整数和 FP32 指令子集，支持原始指令流及 kudacc 的 KFAT/KVD7 镜像 | `gemu v3d run` / `disasm` · [C++20 API](include/gemu/v3d.hpp) |
| [V3D 7.1（P2.1 / P2.2）](docs/v3d-p2.zh-CN.md) | 有序 CSD 队列、BO 与 Fence、EwokOS 板端捕获 | `gemu replay` / `diff` · [C11 ABI](include/gemu/device.h) |
| [V3D 7.1（P2.3）](docs/v3d-p23.zh-CN.md) | 多波工作组、屏障、整数原子操作与三维派发 | `gemu diff examples/p23/exchange.gemutrace` |
| [KUDA Runtime（P2.4）](docs/v3d-p24.zh-CN.md) | 原版 EwokOS KUDA 应用、树莓派 BSP 与 V3D 计算队列 | `KUDA_DEVICE=gemu` · 可选 CMake 目标 `gemu::kuda` |
| [自动差分与性能分析（P2.5）](docs/v3d-p25.zh-CN.md) | Pi 5 KUDA、GEMU 原生执行、回放与 CPU 参考 | `examples/p25/batch.py` · `--profile` · `--events` |
| [V3D 7.1 MMIO（P3.1–P3.3）](docs/v3d-p3.zh-CN.md) | 外部客体 RAM、4 KiB GPU 页表、CSD 分步执行、HUB 和 CORE0 电平中断 | [C11 ABI](include/gemu/mmio.h) · [示例](examples/p3/lanes.c) |
| [QEMU virt 与 EwokOS（P3.4–P3.6）](ports/qemu/README.zh-CN.md) | 可选的进程内 SysBus 设备、QTest 和客体 IRQ 验证 | [构建](ports/qemu/build.sh) · [QTest](ports/qemu/qtest.py) · [客体验收](ports/qemu/accept.py) |
| [V3D 时序（P4）](docs/v3d-p4.zh-CN.md) | 可选缓存、DRAM、流水线模型和虚拟时间完成事件 | `--timing` · [C11](include/gemu/timing.h) · [C++20](include/gemu/timing.hpp) |

## 构建与测试

在仓库根目录执行以下命令，使用全新的 `build-release` 目录。需要小端主机、CMake 3.20+、Ninja 及支持 C11 和 C++20 的编译器。仓库已包含默认示例的输入，构建无需 kudacc、Mesa 或外部镜像。

```sh
cmake -S . -B build-release -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build-release
ctest --test-dir build-release --output-on-failure
```

构建产物为 `build-release/gemu` 和 `build-release/libgemu.a`。实测主机环境和可选的 EwokOS 测试见[验证记录](docs/validation.zh-CN.md)。

原有 `gpuemu` 命令和库调用仍可使用。程序文件的 `GPUEMU-V1` 标识保持不变。新旧名称对照见[兼容性](docs/api.zh-CN.md#兼容性)。

## 分别运行两个后端

```sh
./build-release/gemu run examples/reduce_sum
./build-release/gemu v3d run examples/v3d/kernels.v3d --entry chunk_sum --check sum
```

```text
PASS examples/reduce_sum n=1003 SIMD=16 passes=3 groups=68 steps=680 outputs=1 checksum=503506 cpu_match=yes
PASS V3D 7.1 entry=chunk_sum check=sum n=1003 outputs=1 max_abs_error=0 sum=1.9375 cpu_match=yes passes=3 groups=3 waves=24 steps=3322
```

两个程序都把 1003 个值依次归约到 63、4、1 个。[V1](examples/reduce_sum) 对 1 至 1003 的整数求和。[QPU 内核](examples/v3d/kernels.cu) 对 `--check sum` 提供的正负 FP32 数据求和。每一轮都会重新执行程序，最后由 CLI 独立计算参考值并核对结果。

## 检查原生指令

```sh
./build-release/gemu --help
./build-release/gemu v3d --help
./build-release/gemu v3d disasm examples/v3d/lanes.bin
./build-release/gemu v3d run examples/v3d/lanes.bin --uniform 0x1000 --buffer 0x1000:16
```

这段原始程序用 11 步写入通道号 `0x0` 到 `0xf`。`OK` 只表示执行成功。加上 `--trace` 可在标准错误流查看逐条指令。

## 运行 KUDA 应用

[接入与板测指南](docs/v3d-p24.zh-CN.md)说明如何在独立构建目录中使用外部 SDK。上游图应用和[同源 KUDA 客户端](examples/p24/check.c)分别经 Mac 上的 GEMU 与 Pi 5 上的 V3D 执行。两轮板测中，每轮 15 次派发读回的 126,720 个字均与 CPU 参考逐位一致。

## 派发对拍与统计

[P2.5 指南](docs/v3d-p25.zh-CN.md)可复核两轮真机记录，每轮派发 16 次，校验 135,168 个字。无需 SDK 就能统计仓库中的捕获样本，请使用新的输出路径。

```sh
./build-release/gemu diff examples/p2/pi.gemutrace --profile build-release/pair.jsonl --events build-release/pair.csv
```

JSON 记录包含 GEMU 执行的 2,099 条指令、2,006 次读和 1,003 次写。CSV 每行对应一次逻辑访存。两项功能默认关闭。

## 对比冷暖缓存

[P4 模型](docs/v3d-p4.zh-CN.md)根据解码后的指令和实际活动通道的访存地址估算周期，默认关闭，未经真机校准。随附加法样本在冷缓存下为 15,656 模拟周期，暖缓存下为 3,371 模拟周期，两次结果一致。

```sh
./build-release/gemu diff examples/p2/pi.gemutrace --timing build-release/pair-p4.jsonl --timing-set keep_cache=1 --timing-repeat 2
```

## 适用范围

P0 与 P1 同步执行。P2 设备队列由等待 Fence 的调用驱动。见 [Pi 5 加法记录](docs/v3d-p2.zh-CN.md)与[跨波、原子和三维派发对拍](docs/v3d-p23.zh-CN.md)。组内共享窗口仅在主机验证。[MMIO 设备](docs/v3d-p3.zh-CN.md)仅覆盖一条计算路径，不模拟渲染、完整 SoC 或周期精确的硬件时序。步数无法预测 GPU 性能。

[执行模型](docs/architecture.zh-CN.md) · [库调用示例](docs/api.zh-CN.md) · [跟踪与排错](docs/debugging.zh-CN.md)
