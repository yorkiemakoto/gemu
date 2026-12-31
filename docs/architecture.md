# 架构与 API 约定

## V3D 7.1（P1）

`gpuemu v3d` 使用独立的 [C++20 接口](../include/gpuemu/v3d.hpp)。[image.cpp](../src/v3d/image.cpp) 从镜像提取代码并按元数据配置 uniform。原始字可直接填入 Program。[decode.cpp](../src/v3d/decode.cpp) 校验字并解析两个 ALU 槽、信号与分支。[execute.cpp](../src/v3d/execute.cpp) 先计算双槽，再提交结果，处理 TMU、uniform 和延迟槽。两个后端共用有界的 AddressSpace。V3D 绑定 32 位 IOVA，使用独立的寄存器与控制状态，详见 [V3D 支持矩阵](v3d-p1.md)。

## GPUEMU-V1（P0）同步执行路径

```text
CLI 文件 → 64 位指令数组 ─┐
C11 调用方 ──────────────┴→ gpuemu_dispatch → V1 解码检查 → 逐组解释
                                 │                         │ LD / ST
                            context ──────────────────→ AddressSpace
```

| 边界 | 责任 |
| --- | --- |
| [cli/main.cpp](../cli/main.cpp) | 读文件、创建确定性输入、按输出形状组织派发、下载并独立对拍。库不知道文件名和参考运算。 |
| [src/api.cpp](../src/api.cpp) | 只读设备描述、上下文和 C ABI。复制派发参数，检查指令长度，拦截 C++ 异常。 |
| [src/memory.cpp](../src/memory.cpp) | 管理有序的虚拟地址区间、主机传输和带绑定范围的字访问。 |
| [src/v1.cpp](../src/v1.cpp) | 把整段 64 位字解码成已检查的 V1 指令，包括不会执行的分支路径。 |
| [src/interpreter.cpp](../src/interpreter.cpp) | 顺序推进工作组和 PC，按掩码提交通道结果，累计步数。 |

以下生命周期与执行规则适用于 GPUEMU-V1 的 C ABI。

## 生命周期与内存

1. `gpuemu_get_device()` 返回进程内唯一、不可修改的设备。用该指针调用 `gpuemu_create_context`。每个上下文独享地址空间和 256 MiB 配额。对同一上下文的操作由调用者串行化。
2. `gpuemu_alloc` 创建清零存储，从 4 GiB 起按 256 字节对齐首次适配，释放后地址可重用。`gpuemu_map` 将调用者提供的可写主机内存借给指定的 64 位 GPU 地址，计入相同配额。禁止空指针、地址 0、零长度、区间溢出和 GPU 地址重叠。主机存储须足够大且一直有效，执行中不能并发改写。
3. `gpuemu_upload` 和 `gpuemu_download` 按字节拷贝，允许区间内偏移及主机内存别名，拒绝零长度和跨区间访问。指令访存以槽位绑定的基址查找所属区间，再检查 64 位偏移和剩余字节，即使下一段紧邻也不能跨越。基址可以指向区间内部。4 字节对齐只要求 GPU 字访问，主机映射用字节复制。
4. 填写 `gpuemu_launch` 后调用 `gpuemu_dispatch`。代码与参数在调用期间须可读，指令在执行前完成解码，缓冲区地址只在活跃通道真正访存时检查。可选的 `gpuemu_stats` 返回本次完成的工作组数及成功执行的 SIMD 指令数。CLI 对多轮派发累加两项统计。
5. `gpuemu_free` 按精确基址释放分配或解除映射。`gpuemu_destroy_context` 清理其余区间，借用内存的所有权始终归调用者。

## 执行顺序与错误

每组恰好一个 SIMD16 向量。按组号升序执行完一整组再进入下一组，组内每条指令按通道号升序处理。多个通道对同一位置写入时最后一次生效。这一约定只用于 P0 的确定性测试。没有组间并发、共享内存、原子操作或屏障。

调用者检查 `gpuemu_status`，失败后立即读取 `gpuemu_last_error()`。字符串保存在当前线程，下一次返回状态码的 API 调用会清空或覆盖它。参数或解码错误不会开始执行。运行时错误立即终止，已经完成的写入保留，包括故障指令中较早通道的写入。出错的指令和未完成的组不计入统计。CLI 对错误和对拍失败均返回 1。

例如，17 个 uint32 的缓冲区却启动 18 个线程执行连续读取，第二组通道 1 会失败。错误中包含 `group=1 pc=1 lane=1 LD slot=0` 和目标地址。更多边界见 [unit.cpp](../tests/unit.cpp)。
