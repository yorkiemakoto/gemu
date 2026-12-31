# 集成 GPUEMU

[文档索引](README.md) · [English](en/api.md) · [执行模型](architecture.md)

链接 CMake 目标 `gpuemu_lib` 即可获得公开头文件路径和静态库。两个接口都用 C++ 驱动完成最终链接。[Release 构建](../README.zh-CN.md)完成后，可在仓库根目录单独编译两个完整示例。

```sh
cc -std=c11 -Iinclude -c tests/c_smoke.c -o build-release/smoke.o
c++ build-release/smoke.o build-release/libgpuemu.a -o build-release/smoke
./build-release/smoke

c++ -std=c++20 -Iinclude examples/v3d/pair_add.cpp build-release/libgpuemu.a -o build-release/pair_add
./build-release/pair_add examples/v3d/kernels.v3d
```

[C11 示例](../tests/c_smoke.c) 校验 17 个平方数的两倍、两组和十步，成功时无输出，退出码为 0。[C++20 示例](../examples/v3d/pair_add.cpp) 打印 `3 7 waves=8`。对应的 CTest 用例是 `abi.c11` 与 `v3d.cpp_example`。

## GPUEMU-V1 C ABI

包含 [gpuemu.h](../include/gpuemu/gpuemu.h) 和 [v1.h](../include/gpuemu/v1.h)。

1. 将 `gpuemu_get_device()` 返回的只读单例传给 `gpuemu_create_context`。每个上下文独享地址空间和 256 MiB 配额。同一上下文的操作由调用者串行化。
2. `gpuemu_alloc` 从 4 GiB 起按 256 字节对齐首次适配，返回清零的存储。用 64 位的 `gpuemu_addr` 保存地址。`gpuemu_map` 把调用者的可写主机内存借给非零 GPU 地址，计入相同配额。区间不得重叠或回绕。
3. `gpuemu_upload` 和 `gpuemu_download` 按字节复制，允许区间内偏移和主机存储重叠，拒绝零长度和跨区间访问。映射存储须一直有效至解除映射或销毁上下文，执行期间避免并发改写。
4. 按 [V1 编码](isa.md)用 `gpuemu_v1_word` 构造 1 至 65536 个指令字。`gpuemu_launch.code_words` 为字数，`threads` 为正的 `uint32_t`，`buffers[3]` 填 GPU 字节地址。槽可以指向区间内部，只有活跃通道真正访存时才检查 4 字节对齐和字索引范围。
5. `gpuemu_dispatch` 同步执行。`max_steps` 为 0 时选用设备默认上限 10000000。调用期间代码与派发参数须可读。可选的 `gpuemu_stats` 即使失败也会返回已完成组数和成功执行的指令数。故障写指令中较早通道的写入可能已经生效。
6. `gpuemu_free` 按精确基址释放或解除映射。`gpuemu_destroy_context` 清理剩余区间，映射的主机存储始终归调用者所有。

逐次确认 `gpuemu_status` 是否为 `GPUEMU_OK`。失败后立即读取或复制 `gpuemu_last_error()`，同一线程下一次返回状态码的调用会清空或覆盖消息。C 接口把异常转换为状态码。

## V3D 7.1 C++20 API

[`gpuemu::v3d`](../include/gpuemu/v3d.hpp) 的程序对象持有代码，缓冲区借用主机存储，无需 V1 上下文。

| 调用 | 约定 |
| --- | --- |
| `extract(image, entry)` | 校验 KFAT/KVD7 字节并提取所选入口的指令字，不绑定参数，也不解码指令。 |
| `disassemble(word, pc)` | 反汇编一个字。传入从 0 开始的指令序号用于诊断。 |
| `bind(image, entry, args, invocations)` | 返回持有代码、uniform 和派发形状的 `Program`。按源码顺序每个参数传一个 `uint32_t`。指针使用 32 位 GPU 字节地址（IOVA），标量传位模式。`invocations` 控制派发规模，内核的 `n` 仍须单独传入。 |
| `run(program, buffers, max_steps, trace)` | 为本次调用映射存储，同步执行并返回 `Result`。默认预算 10000000，传 0 非法。传入 `std::ostream*` 可在每条指令执行前输出跟踪信息。 |

原始程序直接填写 `Program::code` 和 `uniforms`。默认一组、16 个本地调用、多段结束序列。仅当程序需要在首个 THRSW 后执行两条结束延迟槽就退出时，设置 `single_segment = true`。

每个 `Buffer` 由非零且 4 字节对齐的 IOVA 和可写的 `std::span<uint32_t>` 组成。存储在 `run` 期间必须有效，范围在 32 位内且不能重叠，合计最多 256 MiB。从借用的数组读取全部输出。`Result::last_rf[寄存器][通道]` 仅保存最后一个向量的寄存器，`steps` 和 `waves` 则统计整个派发。

镜像、解码和执行错误抛出 `std::runtime_error`，已完成的写入保留。详见[执行限制](v3d-p1.md)与[故障示例](debugging.md)。
