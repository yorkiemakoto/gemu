# Validation · 验证记录

[Documentation · 文档索引](README.md) · [V3D support](en/v3d-p1.md) · [V3D 支持矩阵](v3d-p1.md)

## Host results · 主机结果

macOS arm64 · Apple Clang 21.0.0 · CMake 4.5.1 · Ninja 1.13.2

| Build · 构建 | Included inputs · 仓库样本 | With both EwokOS images · 含两版镜像 |
| --- | ---: | ---: |
| Release | 94/94 | 130/130 |
| Debug + ASan/UBSan | 94/94 | 130/130 |

The initial baseline had 92 default tests. [CTest](../tests/CMakeLists.txt) now also runs `cli.help` and `v3d.cpp_example`. The optional images add 23 and 13 tests respectively. These are host checks. Linux and same-binary GPU differential testing remain unverified. No performance conclusions follow from these counts.

基线默认有 92 项测试，本次增加 `cli.help` 与 `v3d.cpp_example`。两版可选镜像分别增加 23 和 13 项。结果仅来自主机，尚未复验 Linux，也未做同一二进制的真机差分。测试数量和步数不能用于推断 GPU 性能。

## Reproduce · 复现

For Release, follow the [quickstart](../README.md). For sanitizers, use Clang or GCC with the corresponding runtimes in a separate build directory.

Release 见[快速开始](../README.zh-CN.md)。使用带有相应运行库的 Clang 或 GCC，在独立目录中启用地址和未定义行为检查。

```sh
cmake -S . -B build-sanitize -G Ninja -DCMAKE_BUILD_TYPE=Debug -DGPUEMU_SANITIZE=ON
cmake --build build-sanitize
ctest --test-dir build-sanitize --output-on-failure
```

Optional images are local inputs. Set `OPS55` and `OPS39` to absolute paths for the matching `ops.v3d` files before running the following commands. Either CMake file option may be used alone. A fresh build directory avoids cached paths.

外部镜像不随仓库分发。先把 `OPS55` 和 `OPS39` 设为对应 `ops.v3d` 文件的绝对路径，再执行下列命令。也可只传其中一个 CMake 文件选项。新建构建目录可避免沿用旧路径。

| Variable · 变量 | Kernels · 内核数 | KVD7 record · 记录长度 | KFAT SHA-256 |
| --- | ---: | ---: | --- |
| `OPS55` | 55 | 584 B | `cc20e0edacb93aa97ac535dc00dda697e688cf65751f67ea18a5d7b3cf699df9` |
| `OPS39` | 39 | 580 B | `00586f9d0213b47cfc0e86036f38fc6fb0f651b6ea1ac40bc3657e967a570498` |

```sh
cmake -S . -B build-extra -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DGPUEMU_EWOKOS_IMAGE="$OPS55" -DGPUEMU_EWOKOS_LEGACY_IMAGE="$OPS39"
cmake --build build-extra
ctest --test-dir build-extra --output-on-failure

cmake -S . -B build-extra-san -G Ninja -DCMAKE_BUILD_TYPE=Debug -DGPUEMU_SANITIZE=ON \
  -DGPUEMU_EWOKOS_IMAGE="$OPS55" -DGPUEMU_EWOKOS_LEGACY_IMAGE="$OPS39"
cmake --build build-extra-san
ctest --test-dir build-extra-san --output-on-failure
```

## Evidence · 验证依据

| Tests · 测试 | What they establish | 验证内容 |
| --- | --- | --- |
| [`abi.c11`](../tests/c_smoke.c) · [`unit.*`](../tests/unit.cpp) | C linkage, borrowed memory, region bounds, overflow, masks, control flow, partial progress and repeatability | C 链接、借用存储、区间边界、溢出、掩码、控制流、出错进度和重复执行 |
| [`cli.*`](../tests/CMakeLists.txt) | V1 sizes around 16 and 256, default checksums, renamed code, changed opcode, malformed inputs, budgets and both help screens | 16 和 256 附近的长度、默认校验和、改名及篡改指令、错误输入、预算和两级帮助 |
| [`v3d.*`](../tests/v3d.cpp) | Raw and image execution, dual issue, predicates, delay slots, TMU, corrupt images, offset guards and a changed FADD at PC 23 | 原始代码和镜像执行、双发射、谓词、延迟槽、TMU、损坏镜像、偏移哨兵和 PC 23 改写实验 |
| `ewokos.*` · `legacy.*` | Both images run `vec_add` and `vec_mul` at 1, 4, 17, 128, 4,097 and 16,384 elements. Offset tests use 1,027 values and 0/4-byte offsets. | 两个版本分别覆盖六种长度的向量加乘。偏移测试另用 1027 个值和 0、4 字节偏移。 |

[The CLI checks](../cli/v3d.cpp) compare all output words bit for bit except for the five activation modes below. The 55-entry image covers 11 entries in total. The 39-entry image covers two. Parsing an image does not establish correctness for its remaining kernels.

[CLI 校验](../cli/v3d.cpp)除下列五种激活函数外，对所有输出逐字逐位比较。55 核版共校验 11 个入口，39 核版校验 2 个入口。镜像解析成功不能证明其他入口计算正确。

- `scale_f32`, `gemv`, `gemm` and `argmax_f32_parts` use checks `scale`, `gemv`, `gemm` and `argmax`. Argmax verifies 1,024 partial value/index pairs. GEMV and GEMM use depth 7 and bias.
- `scale_f32`、`gemv`、`gemm` 和 `argmax_f32_parts` 分别对应 `scale`、`gemv`、`gemm` 和 `argmax`。argmax 仅比较 1024 个分片的值与索引。GEMV 和 GEMM 的内积长度为 7，均带偏置。
- `silu`, `silu_mul`, `sigmoid_mul`, `gelu` and `gelu_mul` use an absolute tolerance of `1e-5`. Across the 4,097-element runs the largest observed absolute error was `1.90735e-6`.
- 上述五种激活函数以 double 计算再转 FP32，绝对误差上限为 `1e-5`。在各 4097 个元素的测试中，实测最大绝对误差为 `1.90735e-6`。

## Fixture identity · 样本标识

| Input · 输入 | SHA-256 |
| --- | --- |
| [kernels.v3d](../examples/v3d/kernels.v3d) | `fe39a8d83c9af81efedf8ea607664246ef9e35a8d382c7c6570529cf5eb1f014` |
| [lanes.bin](../examples/v3d/lanes.bin) | `60a64271b7fd3877ca4335bbb66e69d73aa5ae48728c64abe377e3e9d6ef819f` |

See the [fixture rebuild](en/v3d-p1.md) for kudacc commands. The earlier [Mesa disassembly comparison and board references](v3d-p1.md) are separate historical evidence.

样本重建命令见 [P1 指南](v3d-p1.md)。其中的 Mesa 反汇编比对及板端资料属于历史记录。
