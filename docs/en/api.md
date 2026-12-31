# Embedding GPUEMU

[Documentation](../README.md) · [简体中文](../api.md) · [Execution model](architecture.md)

Link the CMake target `gpuemu_lib`. It exports the include directory and builds a static library. Use the C++ linker for either API. After the [Release build](../../README.md), compile both complete clients from the repository root.

```sh
cc -std=c11 -Iinclude -c tests/c_smoke.c -o build-release/smoke.o
c++ build-release/smoke.o build-release/libgpuemu.a -o build-release/smoke
./build-release/smoke

c++ -std=c++20 -Iinclude examples/v3d/pair_add.cpp build-release/libgpuemu.a -o build-release/pair_add
./build-release/pair_add examples/v3d/kernels.v3d
```

The [C11 client](../../tests/c_smoke.c) exits silently with status 0 after checking 17 doubled squares, two groups and ten steps. The [C++20 client](../../examples/v3d/pair_add.cpp) prints `3 7 waves=8`. CTest runs both as `abi.c11` and `v3d.cpp_example`.

## GPUEMU-V1 C ABI

Use [gpuemu.h](../../include/gpuemu/gpuemu.h) and [v1.h](../../include/gpuemu/v1.h).

1. Pass the immutable singleton returned by `gpuemu_get_device()` to `gpuemu_create_context`. Each context has an independent address space and a 256 MiB budget. Serialize access to a context.
2. `gpuemu_alloc` returns a zero-filled, 256-byte-aligned allocation at or above 4 GiB. Keep addresses in `gpuemu_addr` (64 bits). `gpuemu_map` borrows caller-owned writable bytes at a nonzero GPU address. Mappings count against the same quota and cannot overlap or wrap.
3. `gpuemu_upload` and `gpuemu_download` copy nonempty byte ranges within one region, allowing interior offsets and overlapping host storage. Keep mapped storage alive until free or destruction. Avoid concurrent writes.
4. Encode 1–65,536 words with `gpuemu_v1_word` using the [V1 encoding](isa.md). Set `gpuemu_launch.code_words` to the word count, `threads` to a positive `uint32_t` and `buffers[3]` to GPU byte addresses. A slot may point inside a mapping. The interpreter checks it on active access, using 4-byte alignment and a word index.
5. `gpuemu_dispatch` runs synchronously. A zero `max_steps` selects the device default of 10,000,000. Keep code and launch data readable during the call. Optional `gpuemu_stats` includes completed groups and successful instructions even on failure. Earlier lanes of a faulting store may already have written data.
6. `gpuemu_free` takes the exact region base. `gpuemu_destroy_context` releases all remaining regions. The caller retains ownership of mapped host storage.

Check each `gpuemu_status` against `GPUEMU_OK`. Read or copy `gpuemu_last_error()` immediately on failure. The next status-returning call on that thread clears the message. The C boundary translates exceptions into status codes.

## V3D 7.1 C++20 API

[`gpuemu::v3d`](../../include/gpuemu/v3d.hpp) uses owning programs and borrowed buffers. It has no V1 context.

| Call | Contract |
| --- | --- |
| `extract(image, entry)` | Validate KFAT/KVD7 bytes and return the selected code words. No argument binding or instruction decoding. |
| `disassemble(word, pc)` | Decode one word to text. Supply a zero-based instruction index for diagnostics. |
| `bind(image, entry, args, invocations)` | Return a `Program` owning code, uniforms and dispatch shape. Supply one `uint32_t` per source parameter in order. Pointers are 32-bit GPU byte addresses (IOVAs). Scalars are bit patterns. `invocations` sizes the launch independently of the kernel's `n` argument. |
| `run(program, buffers, max_steps, trace)` | Map storage for this call, execute synchronously and return `Result`. The default budget is 10,000,000. Zero is invalid. Pass an `std::ostream*` for pre-instruction tracing. |

For raw code, fill `Program::code` and `uniforms` directly. Defaults are one group, 16 local invocations and a multi-segment end sequence. Use `single_segment = true` only for programs that end at the first THRSW plus two delay slots.

Each `Buffer` pairs a nonzero 4-byte-aligned IOVA with a writable `std::span<uint32_t>`. Keep spans valid throughout `run`. Ranges must fit in 32 bits without overlap, up to 256 MiB in total. Read all outputs from the borrowed arrays. `Result::last_rf[register][lane]` snapshots only the last wave. `steps` and `waves` cover the whole dispatch.

Image, decoding and execution faults throw `std::runtime_error`. Prior stores survive exceptions. See [limits](v3d-p1.md) and [fault examples](debugging.md).
