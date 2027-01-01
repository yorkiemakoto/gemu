# GEMU 官网与 GitHub Pages

[English](README.md) · [内核实验台](https://yorkiemakoto.github.io/gemu/?lang=zh#playground) · [计算后端](../docs/compute.zh-CN.md) · [仓库首页](../README.zh-CN.md)

## 读懂一次派发

选择 `pair_add`，将元素数量设为 1,003。最后一组中，线程 1,002 写入 `-3`，下一个线程跳过写入。切换架构，可以看到同一线程在不同波中的位置。每个括号对应一个线程束或波，编号从 0 开始。

| 程序 | 每波线程数 | 组 | 线程束或波 | 通道 |
| --- | ---: | ---: | ---: | ---: |
| [NVIDIA PTX](../examples/compute/shared.ptx) | 32 | 7 | 3 | 10 |
| [AMD GCN](../examples/compute/shared-gfx900.elf) | 64 | 7 | 1 | 42 |
| [AMD RDNA 2](../examples/compute/shared-gfx1030.elf) | 32 | 7 | 3 | 10 |
| [Broadcom V3D](../examples/v3d/kernels.v3d) | 16 | 7 | 6 | 10 |

用触屏、鼠标或方向键选择方格。**查看轨迹**会显示当前波，并高亮所选通道的访存记录。下载文件包含**所有工作组**。在**快速开始**中可以复制当前配置的本机构建和运行命令。在运行命令后追加 `--trace --json`，即可从标准错误读取相同的执行轨迹，从标准输出读取摘要。

## 对比架构与回放记录

在[架构对比](https://yorkiemakoto.github.io/gemu/?lang=zh#explore)中从线程 1,002 拖到 1,003，四种架构都会从写入变为跳过。这里独立运行 1,003 个元素的四份程序，不受实验台配置影响。切换为 `pair_mul` 可以对比乘积。

[逐位回放](https://yorkiemakoto.github.io/gemu/?lang=zh#hardware)在浏览器运行 `gemu diff`，核对[树莓派 5 记录](../examples/p2/pi.gemutrace)。选择**翻转一位**，临时副本中第 997 号预期字的最低位将改变。最后一次写入来自第 6 波、通道 5。选择**还原原件**会重跑原始记录，1,024 个字应全部匹配。

旁边的图表来自另一组 [Q6_K 间隔实验](../docs/v3d-p42.zh-CN.md)。切换额外等待档位，比较同步耗时和返回周期的中位数。同步调用包含 IPC 和等待，无法据此推算纯 GPU 时间。

## 在官网读文档

[中文](https://yorkiemakoto.github.io/gemu/docs/zh/)与[英文](https://yorkiemakoto.github.io/gemu/docs/)文档均为静态 HTML。按 `/`、`Ctrl K` 或 `⌘ K` 可搜索当前语言的文档，用方向键选择章节，按回车打开，按 Esc 关闭。浏览器按需加载索引，搜索词留在当前标签页内。

[文档生成器](render-docs.mjs)直接读取 GitHub 上的双语 Markdown。添加新文档时，在 `sections` 中登记一次，填入固定网址后缀、两种语言的菜单名和源文件路径。两版标题顺序保持一致，切换语言时才能对应到同一章节。构建会核对站内链接、章节锚点、本地资源和双语计时表。

## 运行原理

[build.py](build.py) 将仓库中的 CLI 与库编译为 WebAssembly，嵌入四份已编译程序与一份捕获记录。[工作线程](public/worker.mjs) 在本机 CPU 上执行[向量加法或乘法](../examples/v3d/kernels.cu)。页面支持 1 到 1,024 个元素，每组 128 个线程。输入数据留在浏览器中。

[programs.mjs](public/programs.mjs) 读取 CLI 轨迹并核对派发摘要。显示 **CPU 校验通过**需要每个元素读取两次、写入一次，结果与独立 CPU 计算一致，且 21 个保护字保持不变。线程图统计当前组的写入，底部数字统计整次派发。颜色变化仅用于展示分组，不表示执行时间。模拟范围见[指令覆盖范围](../docs/compute.zh-CN.md#指令覆盖范围)。

## 构建与验证

在仓库根目录操作。需要 Python 3、Node.js 22+、CMake 3.20+、Ninja、支持 C11/C++20 的 Clang 编译器和已激活的 Emscripten 7.0.5 SDK。[发布流程](../.github/workflows/pages.yml) 固定了 SDK 安装器版本。请选择未使用的官网构建目录。

```sh
CC=clang CXX=clang++ cmake -S . -B build-native -G Ninja -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=OFF
cmake --build build-native --parallel 4
npm ci --prefix site --ignore-scripts --no-audit --no-fund
python3 -B site/build.py build-pages
node site/check.mjs build-pages/public build-native/gemu
python3 -m http.server 8000 --bind 127.0.0.1 --directory build-pages/public
```

实验台提供的本机命令也指定了 Clang。在 Ubuntu 24.04 x86-64 上用 GCC 13.3 和 `-O3` 构建的原生 CLI 在验证时拒绝了随附的 V3D 镜像。Clang 构建和浏览器版本均能加载同一镜像。

用支持模块化 Worker 和 WebAssembly 的浏览器打开 `http://127.0.0.1:8000/`。默认跟随浏览器语言，也可通过 `?lang=zh` 或 `?lang=en` 指定语言。[check.mjs](check.mjs) 独立计算每个元素的预期值，并比对 120 次派发的原生 JSON 和轨迹字节，覆盖 16、32、64 和 128 线程的边界。

## 发布

GitHub Pages 的来源为 **GitHub Actions**。`main` 上的 Markdown、文档插图、官网、工作流、模拟器源码、内置程序或捕获记录变更后，自动构建并比对，仅发布 `build-pages/public/`。也可以在 `main` 手动运行 **GEMU Pages** 重新部署。生成的可执行文件、SDK 和构建目录均不纳入 Git。

[芯片主图](public/assets/gemu-chip.webp) 使用 OpenAI 内置 ImageGen 和[这份提示词](hero-prompt.txt)生成，随后编码为 WebP。[标记](public/assets/mark.svg)和架构图标采用 SVG，字标沿用[仓库横幅](../docs/compute.svg)。Geist 与 Geist Mono 字体随站点分发，附 [SIL 开放字体许可证](public/assets/Geist-OFL.txt)。
