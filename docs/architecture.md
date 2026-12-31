# Execution model

[Documentation](README.md) · [简体中文](architecture.zh-CN.md) · [Library API](api.md)

Both backends execute on the CPU, one workgroup at a time. A **wave** is one vector of 16 lanes sharing a program counter (PC). A **step** counts one executed instruction word for one wave, including a dual-issue word. A **pass** is one CLI dispatch. The CLI sums counters across passes and carries the remaining step budget into the next dispatch.

```text
V1 text ------> load -> gemu_dispatch -> v1::decode -> execute

KFAT / KVD7 --> bind --+
Raw QPU words ---------+-> Program -> run -> decode -> Group::advance

.gemutrace -> bind_cl -> BOs + CSD -> submit -> wait -> decode -> Group::advance

MMIO -> CFG0 snapshot -> step -> Group::advance -> GPU MMU -> guest DMA
```

The two ISAs use 64-bit words and different encodings. They share checked memory and C error handling. The CLI chooses the backend explicitly and owns input generation, repeated dispatch and reference checks.

## GPUEMU-V1

1. [The loader](../cli/main.cpp) reads the output shape and reference operation from the first line. It generates `A[i] = i + 1` and `B[i] = 2*i + 3`. Slots 0 and 1 hold inputs. Slot 2 holds output.
2. [gemu_dispatch](../src/gemu.cpp) forwards to the [C ABI implementation](../src/api.cpp), which copies the launch descriptor. [The decoder](../src/v1.cpp) validates every word, including unreachable branches, before any store.
3. [The interpreter](../src/interpreter.cpp) creates one wave per group. Each lane starts with 16 zeroed registers. The final wave activates only valid threads. `MASK` can remove active lanes. Lanes write in ascending order, so the last active writer wins on an address collision.
4. For `elements` the CLI downloads one output per input. For `groups`, each group writes a partial result. The CLI rebinds that output to slot 0 and runs the same words until one value remains. The CPU reference never supplies intermediate results.

For [reduce_sum](../examples/reduce_sum) with 17 threads, the first two groups write 136 and 17. The next pass writes 153. Three groups execute ten instructions each, including `END`. The checksum sums output words in 64 bits. Verification compares each output modulo 2³².

## V3D 7.1

1. [The CLI](../cli/v3d.cpp) reads raw QPU words or selects an exact image entry. [The binder](../src/v3d/image.cpp) validates the container, expands uniforms and sets the group count and local size. Disassembly uses `extract` and decodes words individually without running them.
2. [Run](../src/v3d/execute.cpp) maps borrowed buffers, checks the dispatch shape and [decodes](../src/v3d/decode.cpp) all selected words. The [P2.3 scheduler](v3d-p23.md) interleaves `ceil(local_size / 16)` waves per group. Each wave resets registers, predicates, the uniform cursor and TMU queues. The program must guard threads beyond the logical input size.
3. Both ALU slots read the old state. Signal inputs are fetched before the ADD and MUL slots commit, followed by signal writeback. Relative branches have three delay slots. Thread termination has two. See the [support matrix](v3d-p1.md) for restrictions.
4. A raw or manually bound run prints mapped words and `OK`. With `--check` the CLI supplies a known argument layout, executes the kernel and compares all outputs. `chunk_sum` assigns up to 16 inputs to **one invocation**. With local size 128, all three default passes fit in one group each, giving 24 waves in total.

The [P2 device path](v3d-p2.md) queues mappings. At fence wait the device fetches code and uniforms from retained BOs and calls the same QPU interpreter.

[P3](v3d-p3.md) shares CSD decoding and the workgroup scheduler. CFG0 snapshots registers. Each step resumes the current group, wave, issue quantum and pending TMU stores, fetching instructions and uniforms on demand through the page table. Only the last successful DMA write permits a completion interrupt. Reset drops pending stores and invalidates the scheduling token.

[P4](v3d-p4.md) optionally schedules issue and retirement using the same decoded operands, masks and TMU addresses. A per-wave scoreboard shares cache tags and a DRAM bus across the resident group. Virtual-time MMIO holds pending effects until due and completes only after the last modeled cycle.

## Fault boundary

[AddressSpace](../src/memory.cpp) checks byte ranges, overflow and word alignment. V1 accesses stay within the region containing the bound slot address. QPU memory instructions supply their own 32-bit GPU addresses. The engines stop at a fault and retain prior stores. See [tracing and errors](debugging.md) for reproductions.
