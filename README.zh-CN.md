<p align="center">
  <img src="docs/gemu.svg" alt="GEMU · V3D 7.1 · 16 条通道中有 11 条写入结果" width="100%">
</p>

<a name="gemu"></a>
<h1 align="center">用 CPU 运行 V3D 内核</h1>

<p align="center">
  GEMU 模拟执行 V3D 7.1 计算内核，可回放树莓派 5 的执行记录，追踪 SIMD16 中每条通道的操作。
</p>

<p align="center">
  <a href="README.md">English</a> ·
  <a href="#快速开始">快速开始</a> ·
  <a href="#回放树莓派-5-的执行记录">回放</a> ·
  <a href="docs/README.zh-CN.md">指南</a> ·
  <a href="CONTRIBUTING.zh-CN.md">贡献</a>
</p>

<a name="构建与测试"></a>

## 快速开始

在小端主机上准备 **CMake 3.20+**、**Ninja** 和 **C11/C++20** 编译器。从仓库根目录运行[随附镜像](examples/v3d/kernels.v3d)，无需树莓派、EwokOS 源码、QEMU 或 kudacc。

```sh
cmake -S . -B build-release -G Ninja \
  -DCMAKE_BUILD_TYPE=Release
cmake --build build-release
./build-release/gemu v3d run \
  examples/v3d/kernels.v3d \
  --entry pair_add --check add
```

在 `PASS` 行中核对以下字段。

```text
max_abs_error=0 cpu_match=yes
```

[`pair_add`](examples/v3d/kernels.cu) 将两个 FP32 向量相加。命令行工具独立计算参考值，逐个核对 1,003 个和。64 个波从 0 开始编号，页首图展示最后一个有写入的波（编号 62）。通道 `0–A` 写入下标 992 至 1,002，内核的 `i < n` 判断让通道 `B–F` 跳过写入。

<a name="检查原生指令"></a>

## 回放树莓派 5 的执行记录

```sh
./build-release/gemu diff \
  examples/p2/pi.gemutrace
```

**`output_words=1024 bitwise=yes`** 表示 1,003 个和与 21 个保护字都和[树莓派 5 的记录](docs/v3d-p2.zh-CN.md)逐位一致。

如果只有一位不同呢？[复现下标 997 处的差异](docs/debugging.zh-CN.md#捕获记录)，GEMU 会重新执行内核，定位最后写入该字的指令和通道。跟踪记录显示，写入地址为 `0x40004f94`。

```text
group=7 wave=6 lane=5 pc=25
```

下标 997 对应页首图的通道 5。每组有 8 个波，所以全局编号 62 对应组 7 内的波 6。

<a name="分别运行两个后端"></a>
<a name="运行-kuda-应用"></a>
<a name="派发对拍与统计"></a>
<a name="对比冷暖缓存"></a>

## 下一步

- [运行自己的内核](docs/cli.zh-CN.md)，或[在 C11 和 C++20 项目中集成 GEMU](docs/api.zh-CN.md)。
- [分析访存](docs/v3d-p25.zh-CN.md)，[比较冷暖缓存的模拟周期](docs/v3d-p4.zh-CN.md)。
- [在宿主上运行 KUDA 应用](docs/v3d-p24.zh-CN.md)，或[在 QEMU 中启动 EwokOS](ports/qemu/README.zh-CN.md)。

## 适用范围

GEMU 支持 [V3D 7.1 计算指令子集](docs/v3d-p1.zh-CN.md#执行范围)和一套独立的[实验性整数指令集](docs/isa.zh-CN.md)，不模拟渲染或完整 GPU。性能统计记录逻辑操作。P4 周期仍未经校准。可选的[树莓派 5 调用耗时估算](docs/v3d-p41.zh-CN.md)包含进程间通信和等待。

## 测试与贡献

用同一构建运行主机测试。安装 Python 3.8+ 后可启用更多校验。

```sh
ctest --test-dir build-release \
  --output-on-failure
```

[验证与已知问题](docs/validation.zh-CN.md#客体中断验证结果) · [贡献指南](CONTRIBUTING.zh-CN.md) · [AI 贡献指南](AGENTS.zh-CN.md)
