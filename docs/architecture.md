# Execution model

[Documentation](README.md) · [简体中文](architecture.zh-CN.md) · [Library API](api.md)

GEMU executes kernels on the CPU one workgroup at a time. V1 and V3D use 16-lane waves. PTX groups 32 threads into a warp with per-thread program counters. AMDGPU uses 64 lanes on gfx900 and 32 on gfx1030. One **step** counts one instruction issued to a wave or warp. A V3D dual-issue word counts once. The [serial cost model](compute.md#estimate-serial-costs) assigns configurable weights to PTX and AMDGPU events.

For V1 and V3D commands with multiple passes, each **pass** is a dispatch. The CLI sums counters and carries the remaining step budget into the next dispatch.

## Which path executes the work?

| Entry point | Submission and progress | Memory and result |
| --- | --- | --- |
| [Common compute interface](compute.md) | `run FILE --backend NAME` → `gemu::compute::run` → selected interpreter | Borrowed buffers with explicit addresses and permissions. Optional CPU check |
| [V1 text](isa.md) | `gemu_dispatch` → V1 decode → synchronous interpreter | Three slots in a host context. CLI compares integer results |
| [Raw QPU or image](v3d-p1.md) | Raw words or `bind` → `Program` → `run` | Borrowed buffers at 32-bit GPU addresses. Optional CPU check |
| [Capture](v3d-p2.md) | Parse → relocate → `bind_cl` → submit compute shader dispatch (CSD) → wait | Queue retains buffer objects (BOs). `diff` checks writable bytes after execution |
| [Host KUDA](v3d-p24.md) | Application → runtime → shared-memory transport → CSD queue and fence | Copies live buffers through BOs. A dispatch returns synchronously |
| [MMIO](v3d-p3.md) | Driver writes CFG0 → host steps or advances the device → IRQ | GPU page table → DMA callbacks into guest RAM. [QEMU](../ports/qemu/README.md) supplies the virtual machine |
| [Physical Pi 5](v3d-p2.md#capture-on-an-authorized-ewokos-pi-5) | Client → EwokOS G2D service → board driver → GPU | The client records requests and readbacks. Replay reconstructs the dispatch on the host |

All V3D host paths share the [QPU scheduler](../src/v3d/execute.cpp). Only the physical board executes on silicon. The choice of front end changes what can be observed. A G2D capture contains no hardware PCs or IRQ timestamps.

The V1 and V3D instruction sets use 64-bit words and different encodings. They share checked memory and C error handling. The [dispatch layer](../src/compute/backend.cpp) reuses their interpreters. PTX text and AMDGPU ELF objects have their own loaders and execution state. The CLI owns input generation and reference checks.

## GPUEMU-V1

1. [The loader](../cli/main.cpp) reads the output shape and reference operation from the first line. It generates `A[i] = i + 1` and `B[i] = 2*i + 3`. Slots 0 and 1 hold inputs. Slot 2 holds output.
2. [gemu_dispatch](../src/gemu.cpp) forwards to the [C ABI implementation](../src/api.cpp), which copies the launch descriptor. [The decoder](../src/v1.cpp) validates every word, including unreachable branches, before any store.
3. [The interpreter](../src/interpreter.cpp) creates one wave per group. Each lane starts with 16 zeroed registers. The final wave activates only valid threads. `MASK` can remove active lanes. Lanes write in ascending order, so the last active writer wins on an address collision.
4. For `elements` the CLI downloads one output per input. For `groups`, each group writes a partial result. The CLI rebinds that output to slot 0 and runs the same words until one value remains. The CPU reference never supplies intermediate results.

For [reduce_sum](../examples/reduce_sum) with 17 threads, the first two groups write 136 and 17. The next pass writes 153. Three groups execute ten instructions each, including `END`. The checksum sums output words in 64 bits. Verification compares each output modulo 2³².

## V3D 7.1

1. [The CLI](../cli/v3d.cpp) reads raw QPU words or selects an exact image entry. [The binder](../src/v3d/image.cpp) validates the container, expands uniforms and sets the group count and local size. Disassembly uses `extract` and decodes words individually without running them.
2. [Run](../src/v3d/execute.cpp) maps borrowed buffers, checks the dispatch shape and [decodes](../src/v3d/decode.cpp) all selected words. The [workgroup scheduler](v3d-p23.md) interleaves `ceil(local_size / 16)` waves per group. Each wave resets registers, predicates, the uniform cursor and TMU queues. The program must guard threads beyond the logical input size.
3. Both ALU slots read the old state. Signal inputs are fetched before the ADD and MUL slots commit, followed by signal writeback. Relative branches have three delay slots. Thread termination has two. See the [support matrix](v3d-p1.md) for restrictions.
4. A raw or manually bound run prints mapped words and `OK`. With `--check` the CLI supplies a known argument layout, executes the kernel and compares all outputs. `chunk_sum` assigns up to 16 inputs to **one invocation**. With local size 128, all three default passes fit in one group each, giving 24 waves in total.

The [device queue](v3d-p2.md) retains mappings at submission. At fence wait the device fetches code and uniforms from retained BOs and calls the same QPU interpreter.

[The MMIO path](v3d-p3.md) shares CSD decoding and the workgroup scheduler. CFG0 snapshots registers. Each step resumes the current group, wave, issue quantum and pending TMU stores, fetching instructions and uniforms on demand through the page table. Only the last successful DMA write permits a completion interrupt. Reset drops pending stores and invalidates the scheduling token.

[Optional timing](v3d-p4.md) schedules issue and retirement using the same decoded operands, masks and TMU addresses. Readiness is tracked per wave. The resident group shares cache tags and a DRAM bus. Virtual-time MMIO holds pending effects until due and completes only after the last modeled cycle.

## Fault boundary

[AddressSpace](../src/memory.cpp) checks byte ranges, overflow and word alignment. V1 accesses stay within the region containing the bound slot address. QPU memory instructions supply their own 32-bit GPU addresses. The engines stop at a fault and retain prior stores. See [tracing and errors](debugging.md) for reproductions.
