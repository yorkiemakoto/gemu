# 集成 GEMU

[文档索引](README.zh-CN.md) · [English](api.md) · [执行模型](architecture.zh-CN.md)

## 选择接口

| 需求 | 接口 | 最小示例 |
| --- | --- | --- |
| 在运行时选择计算架构 | [C++20 派发接口](#派发已编译的内核) · [backend.hpp](../include/gemu/backend.hpp) | [crosscheck.cpp](../examples/compute/crosscheck.cpp) |
| 执行 V1 程序 | [C11 上下文](#gpuemu-v1-c-abi) | [c_smoke.c](../tests/c_smoke.c) |
| 直接运行 QPU 内核 | [C++20 程序与缓冲区](#v3d-71-c20-api) | [pair_add.cpp](../examples/v3d/pair_add.cpp) |
| 提交 CSD 作业或回放捕获 | [C11 队列和 C++20 捕获读取器](#v3d-设备与捕获) | [device.c](../tests/device.c) · [trace.cpp](../tests/trace.cpp) |
| 提供客体 RAM 和 IRQ 回调 | [C11 MMIO](#v3d-mmio-的-c11-abi) · [时序](#可选-v3d-时序) | [lanes.c](../examples/p3/lanes.c) |

## 派发已编译的内核

使用 [`gemu::compute`](../include/gemu/backend.hpp) 切换目标时，可以保留同一套参数布局。完成[快速开始](../README.zh-CN.md#快速开始)后，将下面的完整程序保存为 `build-release/add.cpp`。它给 [`pair_add`](../examples/v3d/kernels.cu) 传入两个 FP32 输入、一个可写输出和长度 1。

```cpp
#include <gemu/backend.hpp>
#include <bit>
#include <exception>
#include <fstream>
#include <iostream>
#include <iterator>
#include <vector>

int main(int argc, char **argv) try {
    using namespace gemu::compute;
    if (argc != 3) return 2;
    std::ifstream file(argv[2], std::ios::binary);
    if (!file) return 2;
    std::vector<uint8_t> image(std::istreambuf_iterator<char>{file}, {});
    uint32_t a[]{std::bit_cast<uint32_t>(1.0f)};
    uint32_t b[]{std::bit_cast<uint32_t>(2.0f)};
    uint32_t c[]{0};
    Buffer buffers[]{{0x1000, a, Access::read},
                     {0x2000, b, Access::read},
                     {0x3000, c, Access::write}};
    uint64_t args[]{0x1000, 0x2000, 0x3000, 1};
    Dispatch job{backend(argv[1]).id, image, "pair_add", 1, args, 128};
    const auto result = run(job, buffers);
    const float sum = std::bit_cast<float>(c[0]);
    std::cout << argv[1] << " sum=" << sum << " stores=" << result.stores << '\n';
    return sum == 3.0f && result.stores == 1 ? 0 : 1;
} catch (const std::exception &error) {
    std::cerr << error.what() << '\n';
    return 1;
}
```

```sh
b=build-release
c++ -std=c++20 -Iinclude "$b/add.cpp" "$b/libgemu.a" -o "$b/add"
"$b/add" ptx examples/compute/shared.ptx
"$b/add" gfx900 examples/compute/shared-gfx900.elf
"$b/add" gfx1030 examples/compute/shared-gfx1030.elf
"$b/add" v3d examples/v3d/kernels.v3d
```

四次运行都会打印后端名和 `sum=3 stores=1`。`Dispatch` 中的 `1` 指定派发规模，`args` 末尾的 `1` 告诉内核有效元素有几个。内核检查长度后，组中其余 127 个线程会跳过访存。

数值地址指向 GEMU 地址空间中的缓冲区。程序、参数和数组必须保持有效，直到 `run` 返回。限制与错误处理见[库接口约定](compute.zh-CN.md#库接口约定)。多次派发与保护字校验见 [crosscheck.cpp](../examples/compute/crosscheck.cpp)。

## 编译示例

链接 CMake 目标 `gemu_lib` 或其别名 `gemu::gemu` 即可获得公开头文件路径和静态库。两个接口都用 C++ 驱动完成最终链接。[Release 构建](../README.zh-CN.md)完成后，可在仓库根目录单独编译两个完整示例。

```sh
cc -std=c11 -Iinclude -c tests/c_smoke.c -o build-release/smoke.o
c++ build-release/smoke.o build-release/libgemu.a -o build-release/smoke
./build-release/smoke

c++ -std=c++20 -Iinclude examples/v3d/pair_add.cpp \
  build-release/libgemu.a -o build-release/pair_add
./build-release/pair_add examples/v3d/kernels.v3d
```

[C11 示例](../tests/c_smoke.c) 校验 17 个平方数的两倍、两组和十步，成功时无输出，退出码为 0。[C++20 示例](../examples/v3d/pair_add.cpp) 打印 `3 7 waves=8`。对应的 CTest 用例是 `abi.c11` 与 `v3d.cpp_example`。

若 C 客户端链接时报 C++ 符号未定义，按上例用 `cc` 编译 C 源文件，再用 `c++` 完成链接。在 CMake 项目中，先用 `add_subdirectory` 引入 GEMU 源码目录，再通过 `target_link_libraries(my_app PRIVATE gemu::gemu)` 链接。

## 兼容性

| 接口 | 推荐名称 | 继续支持 |
| --- | --- | --- |
| 命令与构建目标 | `gemu` | `gpuemu` |
| 库目标和静态库 | `gemu_lib`、`libgemu.a` | `gpuemu_lib`、`libgpuemu.a` |
| C11 | `<gemu/gemu.h>`、`<gemu/v1.h>`、`gemu_*` | `<gpuemu/gpuemu.h>`、`<gpuemu/v1.h>`、`gpuemu_*` |
| C++20 统一计算 | `<gemu/backend.hpp>`、`gemu::compute` | 仅提供 GEMU 名称 |
| C++20 V3D | `<gemu/v3d.hpp>`、`gemu::v3d` | `<gpuemu/v3d.hpp>`、`gpuemu::v3d` |
| CMake 选项 | `GEMU_SANITIZE`、`GEMU_EWOKOS_IMAGE`、`GEMU_EWOKOS_LEGACY_IMAGE` | 同后缀的 `GPUEMU_` 前缀选项 |

只需链接一份静态库。两份库都导出新旧 C 函数，沿用相同的类型、上下文和线程局部错误状态。`gemu::v3d` 是原 V3D 命名空间的别名。`gemu::compute` 是独立的 C++20 接口，不改变原有 C ABI。两个命令的帮助和错误信息均使用 `gemu`。V1 程序文件头和设备名仍为 `GPUEMU-V1`。两种选项同时存在时，CMake 优先使用 `GEMU_*`，包括缓存中的值。

## GPUEMU-V1 C ABI

包含 [gemu.h](../include/gemu/gemu.h) 和 [v1.h](../include/gemu/v1.h)。

1. 将 `gemu_get_device()` 返回的只读单例传给 `gemu_create_context`。每个上下文独享地址空间和 256 MiB 配额。同一上下文的操作由调用者串行化。
2. `gemu_alloc` 从 4 GiB 起按 256 字节对齐首次适配，返回清零的存储。用 64 位的 `gemu_addr` 保存地址。`gemu_map` 把调用者的可写主机内存借给非零 GPU 地址，计入相同配额。区间不得重叠或回绕。
3. `gemu_upload` 和 `gemu_download` 按字节复制，允许区间内偏移和主机存储重叠，拒绝零长度和跨区间访问。映射存储须一直有效至解除映射或销毁上下文，执行期间避免并发改写。
4. 按 [V1 编码](isa.zh-CN.md)用 `gemu_v1_word` 构造 1 至 65536 个指令字。`gemu_launch.code_words` 为字数，`threads` 为正的 `uint32_t`，`buffers` 的三个元素分别填入 GPU 字节地址。槽可以指向区间内部，只有活跃通道真正访存时才检查 4 字节对齐和字索引范围。
5. `gemu_dispatch` 同步执行。`max_steps` 为 0 时选用设备默认上限 10000000。调用期间代码与派发参数须可读。可选的 `gemu_stats` 即使失败也会返回已完成组数和成功执行的指令数。故障写指令中较早通道的写入可能已经生效。
6. `gemu_free` 按精确基址释放或解除映射。`gemu_destroy_context` 清理剩余区间，映射的主机存储始终归调用者所有。

逐次确认 `gemu_status` 是否为 `GEMU_OK`。失败后立即读取或复制 `gemu_last_error()`，同一线程下一次返回状态码的调用会清空或覆盖消息。C 接口把异常转换为状态码。

## V3D 7.1 C++20 API

[`gemu::v3d`](../include/gemu/v3d.hpp) 的程序对象持有代码，缓冲区借用主机存储，无需 V1 上下文。

| 调用 | 约定 |
| --- | --- |
| `extract(image, entry)` | 校验 KFAT/KVD7 字节并提取所选入口的指令字，不绑定参数，也不解码指令。 |
| `disassemble(word, pc)` | 反汇编一个字。传入从 0 开始的指令序号用于诊断。 |
| `bind(image, entry, args, invocations)` | 返回持有代码、uniform 和派发形状的 `Program`。按源码顺序每个参数传一个 `uint32_t`。指针使用 32 位 GPU 字节地址（IOVA），标量传位模式。`invocations` 控制派发规模，内核的 `n` 仍须单独传入。 |
| `bind_nd(image, entry, args, {x,y,z})` | 传各轴调用数，按编译时局部形状分别向上取整。`bind` 对应 `{invocations,1,1}`。 |
| `run(program, buffers, max_steps, trace)` | 为本次调用映射存储，同步执行并返回 `Result`。默认预算 10000000，传 0 非法。传入 `std::ostream*` 可在每条指令执行前输出跟踪信息。 |

原始程序直接填写 `Program::code` 和 `uniforms`。默认一组、16 个本地调用、多段结束序列。仅当程序需要在首个 THRSW 后执行两条结束延迟槽就退出时，设置 `single_segment = true`。

每个 `Buffer` 由非零且 4 字节对齐的 IOVA 和可写的 `std::span<uint32_t>` 组成。存储在 `run` 期间必须有效，范围在 32 位内且不能重叠，合计最多 256 MiB。从借用的数组读取全部输出。`Result::last_rf[寄存器][通道]` 仅保存最后一个向量的寄存器，`steps` 和 `waves` 则统计整个派发。

镜像、解码和执行错误抛出 `std::runtime_error`，已完成的写入保留。详见[执行限制](v3d-p1.zh-CN.md)与[故障示例](debugging.zh-CN.md)。

## V3D 设备与捕获

[device.h](../include/gemu/device.h) 提供 C11 队列、BO 和 Fence 接口。[trace.hpp](../include/gemu/trace.hpp) 将记录解析为提交和独立的期望输出。生命周期、错误语义与示例见 [队列指南](v3d-p2.zh-CN.md)。

`Program::groups`、`groups_y`、`groups_z` 分别是三轴组数，`local_size` 为组内调用总数。`gemu_submit_csd_ex` 在原 CSD 之外复制可选的 `gemu_csd_options`。和 `Program` 一样，可设 `shared_base`、`shared_bytes` 和 `reverse`，全零保持默认。`Dispatch::options` 只供主机选择回放参数。C 接口保留原有结构布局，C++ 调用方应随静态库重新编译。见 [工作组语义](v3d-p23.zh-CN.md)。

离线比对时，仅把 `capture.dispatch` 传给 `replay`，再按可写 BO 的顺序比较 `Replay::outputs` 与 `capture.expected`。C++ 客户端可在派发前后调用 [`Profiler::begin` 和 `finish`](v3d-p25.zh-CN.md#计数规则)统计指令与访存。

## V3D MMIO 的 C11 ABI

[mmio.h](../include/gemu/mmio.h) 可供 C11 和 C++20 使用。[示例](../examples/p3/lanes.c)与[寄存器和接入指南](v3d-p3.zh-CN.md)给出完整流程。

| 调用 | 约定 |
| --- | --- |
| `gemu_mmio_create` | 复制 `gemu_bus`。客体物理内存读写和 IRQ 回调必填，错误回调可选。DMA 成功返回 0。保持用户数据有效到销毁结束，同一实例串行调用，回调禁止重入和抛异常。 |
| `gemu_mmio_read / write` | 窗口内字节偏移，4 字节对齐，宽度 4，传入小端寄存器的整数值。写 CFG0 提交，无 DMA。非法访问返回 `GEMU_INVALID_ARGUMENT`。 |
| `gemu_mmio_query` | 无副作用。复制最近的提交令牌、状态、错误、步数和已完成波数。令牌仅供主机调度。 |
| `gemu_mmio_step` | 指定令牌和正指令预算。令牌过期或已完成则无操作。出错时返回对应状态，并保留 `info.error` 和已写入数据。 |
| `gemu_mmio_reset / destroy` | 取消任务并撤线，外部 RAM 归调用者。销毁前先移除宿主调度事件。 |

## 可选 V3D 时序

[Timing](../include/gemu/timing.hpp) 提供同步 C++20 接口 `run`、`replay`、`stats` 与 `reset`。[C11 扩展](../include/gemu/timing.h)提供配置、校验、`gemu_mmio_advance` 和 `gemu_mmio_timing`。虚拟时钟换算、事件截止时刻和适用范围见 [时序指南](v3d-p4.zh-CN.md)。

可选的 [EntryClock::estimate](v3d-p42.zh-CN.md#使用入口时钟)使用入口时钟配对和第二次回放的完整统计估算树莓派 5 同步调用耗时，不推进虚拟时钟。
