# GPUEMU

GPUEMU 是在 CPU 上运行的确定性 GPU 功能模拟器。静态库和 CLI 提供两个独立后端，在小端主机上执行一维 SIMD16 任务。

| 后端 | 输入 | 接口 |
| --- | --- | --- |
| V3D 7.1（P1） | 原生 64 位 QPU 机器码或 kudacc 的 KFAT / KVD7 计算镜像，支持部分整数和 FP32 指令 | `gpuemu v3d run`、`v3d disasm` 和 [C++20 API](include/gpuemu/v3d.hpp) |
| GPUEMU-V1（P0） | 实验 ISA 的十六进制文本，32 位无符号整数 | `gpuemu run` 和 [C11 ABI](include/gpuemu/gpuemu.h) |

## 构建和运行

在仓库根目录执行。需要 CMake 3.20+、Ninja、C11 和 C++20 编译器，无第三方运行库依赖。开发环境是 Apple Silicon macOS，代码也面向小端 Linux 的 GCC 或 Clang。

```sh
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
ctest --test-dir build --output-on-failure
```

## 运行 V3D 7.1 机器码

仓库包含[自写内核](examples/v3d/kernels.cu)及其 kudacc 编译产物。构建时无需安装 kudacc、Mesa 或外部镜像。

```sh
./build/gpuemu v3d run examples/v3d/kernels.v3d --entry pair_add --check add
./build/gpuemu v3d run examples/v3d/kernels.v3d --entry pair_mul --check mul
./build/gpuemu v3d run examples/v3d/kernels.v3d --entry chunk_sum --check sum
./build/gpuemu v3d run examples/v3d/kernels.v3d --entry matrix_bias --check gemm --size 17
./build/gpuemu v3d disasm examples/v3d/kernels.v3d --entry chunk_sum
./build/gpuemu v3d run examples/v3d/lanes.bin --uniform 0x1000 --buffer 0x1000:16 --trace
```

前两条默认对拍 1003 个 FP32 结果。第三条由 QPU 连续求和 3 轮，得到 `1.9375`。第四条生成 17×5 个输出。最后一条执行 11 个原生指令字，将通道号 0…15 写到指定缓冲区。入口名只用于查找记录，`--check` 指定输入布局和独立 CPU 校验。

详见 [P1 支持范围、原始输入及验证证据](docs/v3d-p1.md) 和 [V3D 镜像与 ISA 调研](docs/v3d.md)。当前未做真机差分，未知指令会报出 PC、原始字及原因。

## 运行 GPUEMU-V1

```sh
./build/gpuemu run examples/vector_add
./build/gpuemu run examples/vector_mul
./build/gpuemu run examples/reduce_sum
```

默认运行结果如下。每次先执行文件中的指令，再与独立 CPU 参考逐元素比较。输出的 checksum 是所有结果值的 64 位和，仅方便核对。

```text
PASS examples/vector_add n=1003 SIMD=16 passes=1 groups=63 steps=378 outputs=1003 checksum=1511521 cpu_match=yes
PASS examples/vector_mul n=1003 SIMD=16 passes=1 groups=63 steps=378 outputs=1003 checksum=674194534 cpu_match=yes
PASS examples/reduce_sum n=1003 SIMD=16 passes=3 groups=68 steps=680 outputs=1 checksum=503506 cpu_match=yes
```

`run FILE [--size N] [--max-steps N]` 接受 1 到 4194304 个元素，默认总预算为 10000000 条 SIMD 指令。输入固定为 `A[i]=i+1`、`B[i]=2*i+3`。运算结果取低 32 位。每个归约工作组写一个部分和，CLI 继续派发同一指令流，直到输出只剩一个元素。默认长度依次是 1003 → 63 → 4 → 1，主机不会替代任何一轮求和。

```sh
./build/gpuemu run examples/reduce_sum --size 17
./build/gpuemu run examples/vector_mul --size 100003
# 以下命令有意触发步数超限，退出码为 1
./build/gpuemu run examples/vector_add --size 17 --max-steps 6
```

## 库与验证

CMake 目标 `gpuemu_lib` 生成 `build/libgpuemu.a`。从 [gpuemu.h](include/gpuemu/gpuemu.h) 获取设备、创建上下文、分配或映射缓冲区、同步派发并读回结果。通过 [v1.h](include/gpuemu/v1.h) 的 `gpuemu_v1_word` 构造指令。完整的 [C11 调用示例](tests/c_smoke.c) 也可以手动编译，最终用 C++ 驱动链接标准库。

```sh
cc -std=c11 -Iinclude -c tests/c_smoke.c -o build/smoke.o
c++ build/smoke.o build/libgpuemu.a -o build/smoke
./build/smoke
```

默认 92 项 CTest 包括 48 项 P0 回归和 44 项原生 V3D 测试，覆盖 C ABI、越界、非法指令、步数、掩码、双发射、延迟槽、TMU、镜像损坏和结果对拍。提供两版 EwokOS 镜像可再运行 36 项测试。测试会改名或篡改指令，确认文件名不参与执行，错误结果会导致对拍失败。

```sh
cmake -S . -B build-san -G Ninja -DCMAKE_BUILD_TYPE=Debug -DGPUEMU_SANITIZE=ON
cmake --build build-san
ctest --test-dir build-san --output-on-failure
```

[架构与 API 约定](docs/architecture.md) · [V1 指令格式](docs/isa.md) · [V3D 后端](docs/v3d-p1.md)

项目不含 MMIO、原生驱动、QEMU 集成、图形渲染、时序模型、JIT 或 Metal。步数用于复现和限制执行，主机耗时不能预测 GPU 性能。
