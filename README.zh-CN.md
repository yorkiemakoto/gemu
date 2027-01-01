<p align="center">
  <img src="docs/compute.svg" alt="GEMU · V3D、PTX、GCN 和 RDNA 2 划分最后 64 个线程的方式不同，写入结果的都是其中的前 43 个线程。" width="100%">
</p>

<a name="gemu"></a>
<h1 align="center">用 CPU 运行 GPU 内核</h1>

<p align="center">
  NVIDIA PTX · AMD GCN 与 RDNA 2 · V3D 7.1<br>
  无需显卡，即可逐条跟踪指令、逐字核对输出。
</p>

<p align="center">
  <a href="README.md">English</a> ·
  <a href="https://yorkiemakoto.github.io/gemu/?lang=zh">官网</a> ·
  <a href="#快速开始">快速开始</a> ·
  <a href="#对照不同架构">架构</a> ·
  <a href="https://yorkiemakoto.github.io/gemu/docs/zh/">文档</a> ·
  <a href="docs/api.zh-CN.md">API</a> ·
  <a href="CONTRIBUTING.zh-CN.md">贡献</a>
</p>

<a name="构建与测试"></a>

## 快速开始

[在浏览器中运行示例内核](https://yorkiemakoto.github.io/gemu/?lang=zh#playground)，或按下列步骤在本机运行。

在小端主机上准备 **CMake 3.20+**、**Ninja** 和 **C11/C++20** 编译器，从仓库根目录构建。示例内核已编译好，无需安装显卡驱动或厂商 SDK。

```sh
cmake -S . -B build-release \
  -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build-release
```

用随附的 PTX 程序运行[向量加法](examples/v3d/kernels.cu)。

```sh
./build-release/gemu run \
  examples/compute/shared.ptx \
  --backend ptx --entry pair_add \
  --local 128 --check fadd
```

看到 **`PASS backend=ptx`** 和 **`cpu_match=yes`** 即表示校验通过。GEMU 用独立计算的参考值逐一核对 1,003 个 FP32 结果，并确认输出区前后的 21 个保护字均未改变。

<a name="分别运行两个后端"></a>

## 对照不同架构

选择下表中的程序和对应的 `--backend`，或直接复制[四个目标的完整命令](docs/compute.zh-CN.md#选择目标)。每次派发 8 个工作组，每组 128 个线程。

| 示例程序 | `--backend` | 通道数 |
| --- | --- | ---: |
| [NVIDIA PTX](examples/compute/shared.ptx) | `ptx` | 32 |
| [AMD GCN](examples/compute/shared-gfx900.elf) | `gfx900` | 64 |
| [AMD RDNA 2](examples/compute/shared-gfx1030.elf) | `gfx1030` | 32 |
| [Broadcom V3D 7.1](examples/v3d/kernels.v3d) | `v3d` | 16 |

页首图展示[最后 64 个线程](docs/architecture.zh-CN.md#最后-64-个线程)，间隔表示波或线程束的边界。四个目标上，编号 960 至 1,002 的线程都会写入结果，余下 21 个线程跳过写入。

先列出所有后端，包括[实验性 V1 指令集](docs/isa.zh-CN.md)。然后在四个目标上对照[同一份源码](examples/v3d/kernels.cu)中的四个内核。

```sh
b=./build-release
"$b/gemu" backends
"$b/tests/compute_crosscheck" \
  examples
```

应看到四行以 **`bitwise=yes`** 结尾的结果。每个目标派发 97 次，逐位核对 18,622 个输出。可以[查看完整结果与命令](docs/compute.zh-CN.md)，或[跟踪最后一次写入](docs/debugging.zh-CN.md#跟踪最后一次写入)。

<a name="检查原生指令"></a>

## 回放树莓派 5 的执行记录

V3D 还可以用[树莓派 5 上 EwokOS 的实测记录](docs/v3d-p2.zh-CN.md)检查模拟结果。回放过程完全离线。

```sh
./build-release/gemu diff \
  examples/p2/pi.gemutrace
```

`output_words=1024 bitwise=yes` 表示 1,003 个和与 21 个保护字均逐位一致。试着[改动预期结果中的一位](docs/debugging.zh-CN.md#捕获记录)，看 GEMU 如何定位写入下标 997 的指令。它来自组 7、波 6、通道 5。

<a name="运行-kuda-应用"></a>
<a name="派发对拍与统计"></a>
<a name="对比冷暖缓存"></a>

## 下一步

- **运行自己的程序** — [输入格式与指令范围](docs/compute.zh-CN.md#指令覆盖范围) · [命令行](docs/cli.zh-CN.md) · [C++20 派发](docs/api.zh-CN.md#派发已编译的内核)
- **验证 EwokOS 内核** — [将 KUDA 源码编译为 PTX 和 AMDGPU 程序](docs/compute.zh-CN.md#验证-ewokos-kuda-源码) · [运行 V3D KUDA 应用](docs/v3d-p24.zh-CN.md)
- **深入 V3D** — [缓存时序](docs/v3d-p4.zh-CN.md) · [树莓派 5 实测](docs/v3d-p42.zh-CN.md) · [C11 设备接口](docs/v3d-p3.zh-CN.md) · [QEMU 与 EwokOS](ports/qemu/README.zh-CN.md)

## 适用范围

GEMU 实现了各架构的计算指令子集。PTX 和 AMDGPU 支持一维派发，分别读取 PTX 文本和可重定位的 AMDHSA ELF 目标文件。暂不支持 SASS、已链接的 HSACO 或图形渲染。[串行成本模型](docs/compute.zh-CN.md#串行成本估算)尚未用 NVIDIA 或 AMD 真机校准。设备模拟和板端实测仅覆盖 V3D。

## 测试与贡献

```sh
ctest --test-dir build-release \
  --output-on-failure
```

配置构建时若检测到 Python 3.8+，会自动启用更多测试。

[文档索引](docs/README.zh-CN.md) · [验证与已知限制](docs/validation.zh-CN.md) · [贡献指南](CONTRIBUTING.zh-CN.md) · [AI 贡献指南](AGENTS.zh-CN.md)
