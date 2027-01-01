# Embedding GEMU

[Documentation](README.md) · [简体中文](api.zh-CN.md) · [Execution model](architecture.md)

## Choose an interface

| Need | Interface | Small client |
| --- | --- | --- |
| Choose a compute architecture at runtime | [C++20 dispatch](#dispatch-a-compiled-kernel) · [backend.hpp](../include/gemu/backend.hpp) | [crosscheck.cpp](../examples/compute/crosscheck.cpp) |
| Execute a V1 program | [C11 context](#gpuemu-v1-c-abi) | [c_smoke.c](../tests/c_smoke.c) |
| Run a QPU kernel directly | [C++20 program and buffers](#v3d-71-c20-api) | [pair_add.cpp](../examples/v3d/pair_add.cpp) |
| Submit CSD jobs or replay a capture | [C11 queue and C++20 capture reader](#v3d-device-and-capture) | [device.c](../tests/device.c) · [trace.cpp](../tests/trace.cpp) |
| Provide guest RAM and IRQ callbacks | [C11 MMIO](#v3d-mmio-c11-abi) · [Timing](#optional-v3d-timing) | [lanes.c](../examples/p3/lanes.c) |

## Dispatch a compiled kernel

Use [`gemu::compute`](../include/gemu/backend.hpp) to switch targets without changing the argument layout. After the [quickstart](../README.md#quickstart), save this complete client as `build-release/add.cpp`. It gives [`pair_add`](../examples/v3d/kernels.cu) two FP32 inputs, a writable output and a length of one.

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

Each invocation prints its backend followed by `sum=3 stores=1`. The first `1` in `Dispatch` sets the launch extent. The last argument in `args` tells the kernel how many elements are valid. That length check prevents the other 127 threads from touching memory.

The numeric addresses identify buffers in GEMU's address space. Keep the program, arguments and arrays alive until `run` returns. See the [library contract](compute.md#library-contract) for limits and fault behavior. For multiple dispatches and guard checks, see [crosscheck.cpp](../examples/compute/crosscheck.cpp).

## Compile the examples

Link the CMake target `gemu_lib` or its alias `gemu::gemu`. It exports the include directory and builds a static library. Use the C++ linker for either API. After the [Release build](../README.md), compile both complete clients from the repository root.

```sh
cc -std=c11 -Iinclude -c tests/c_smoke.c -o build-release/smoke.o
c++ build-release/smoke.o build-release/libgemu.a -o build-release/smoke
./build-release/smoke

c++ -std=c++20 -Iinclude examples/v3d/pair_add.cpp \
  build-release/libgemu.a -o build-release/pair_add
./build-release/pair_add examples/v3d/kernels.v3d
```

The [C11 client](../tests/c_smoke.c) exits silently with status 0 after checking 17 doubled squares, two groups and ten steps. The [C++20 client](../examples/v3d/pair_add.cpp) prints `3 7 waves=8`. CTest runs both as `abi.c11` and `v3d.cpp_example`.

If a C client links with undefined C++ symbols, compile its source with `cc` and use `c++` for the final link as above. When embedding via CMake, add the GEMU source directory with `add_subdirectory` before linking your target with `target_link_libraries(my_app PRIVATE gemu::gemu)`.

## Compatibility

| Interface | Preferred | Also supported |
| --- | --- | --- |
| CLI and build target | `gemu` | `gpuemu` |
| Library target and archive | `gemu_lib`, `libgemu.a` | `gpuemu_lib`, `libgpuemu.a` |
| C11 | `<gemu/gemu.h>`, `<gemu/v1.h>`, `gemu_*` | `<gpuemu/gpuemu.h>`, `<gpuemu/v1.h>`, `gpuemu_*` |
| C++20 compute | `<gemu/backend.hpp>`, `gemu::compute` | GEMU only |
| C++20 V3D | `<gemu/v3d.hpp>`, `gemu::v3d` | `<gpuemu/v3d.hpp>`, `gpuemu::v3d` |
| CMake options | `GEMU_SANITIZE`, `GEMU_EWOKOS_IMAGE`, `GEMU_EWOKOS_LEGACY_IMAGE` | Same suffixes with the `GPUEMU_` prefix |

Link one archive. Both export both sets of C functions and share the original types, context and thread-local error state. `gemu::v3d` aliases the original V3D namespace. The separate `gemu::compute` interface uses C++20 and leaves the C ABI unchanged. Both commands print `gemu` in help and diagnostics. The V1 program header and device name stay `GPUEMU-V1`. When both option spellings are defined, CMake uses `GEMU_*`, including cached values.

## GPUEMU-V1 C ABI

Use [gemu.h](../include/gemu/gemu.h) and [v1.h](../include/gemu/v1.h).

1. Pass the immutable singleton returned by `gemu_get_device()` to `gemu_create_context`. Each context has an independent address space and a 256 MiB budget. Serialize access to a context.
2. `gemu_alloc` returns a zero-filled, 256-byte-aligned allocation at or above 4 GiB. Keep addresses in `gemu_addr` (64 bits). `gemu_map` borrows caller-owned writable bytes at a nonzero GPU address. Mappings count against the same quota and cannot overlap or wrap.
3. `gemu_upload` and `gemu_download` copy nonempty byte ranges within one region, allowing interior offsets and overlapping host storage. Keep mapped storage alive until free or destruction. Avoid concurrent writes.
4. Encode 1–65,536 words with `gemu_v1_word` using the [V1 encoding](isa.md). Set `gemu_launch.code_words` to the word count, `threads` to a positive `uint32_t` and the three `buffers` elements to GPU byte addresses. A slot may point inside a mapping. The interpreter checks it on active access, using 4-byte alignment and a word index.
5. `gemu_dispatch` runs synchronously. A zero `max_steps` selects the device default of 10,000,000. Keep code and launch data readable during the call. Optional `gemu_stats` includes completed groups and successful instructions even on failure. Earlier lanes of a faulting store may already have written data.
6. `gemu_free` takes the exact region base. `gemu_destroy_context` releases all remaining regions. The caller retains ownership of mapped host storage.

Check each `gemu_status` against `GEMU_OK`. Read or copy `gemu_last_error()` immediately on failure. The next status-returning call on that thread clears the message. The C boundary translates exceptions into status codes.

## V3D 7.1 C++20 API

[`gemu::v3d`](../include/gemu/v3d.hpp) uses owning programs and borrowed buffers. It has no V1 context.

| Call | Contract |
| --- | --- |
| `extract(image, entry)` | Validate KFAT/KVD7 bytes and return the selected code words. No argument binding or instruction decoding. |
| `disassemble(word, pc)` | Decode one word to text. Supply a zero-based instruction index for diagnostics. |
| `bind(image, entry, args, invocations)` | Return a `Program` owning code, uniforms and dispatch shape. Supply one `uint32_t` per source parameter in order. Pointers are 32-bit GPU byte addresses (IOVAs). Scalars are bit patterns. `invocations` sizes the launch independently of the kernel's `n` argument. |
| `bind_nd(image, entry, args, {x,y,z})` | Invocation counts round up per axis to the compiled local shape. `bind` uses `{invocations,1,1}`. |
| `run(program, buffers, max_steps, trace)` | Map storage for this call, execute synchronously and return `Result`. The default budget is 10,000,000. Zero is invalid. Pass an `std::ostream*` for pre-instruction tracing. |

For raw code, fill `Program::code` and `uniforms` directly. Defaults are one group, 16 local invocations and a multi-segment end sequence. Use `single_segment = true` only for programs that end at the first THRSW plus two delay slots.

Each `Buffer` pairs a nonzero 4-byte-aligned IOVA with a writable `std::span<uint32_t>`. Keep spans valid throughout `run`. Ranges must fit in 32 bits without overlap, up to 256 MiB in total. Read all outputs from the borrowed arrays. `Result::last_rf[register][lane]` snapshots only the last wave. `steps` and `waves` cover the whole dispatch.

Image, decoding and execution faults throw `std::runtime_error`. Prior stores survive exceptions. See [limits](v3d-p1.md) and [fault examples](debugging.md).

## V3D device and capture

[device.h](../include/gemu/device.h) provides the C11 queue, BO and fence API. [trace.hpp](../include/gemu/trace.hpp) parses a dispatch separately from its expected outputs. The [queue guide](v3d-p2.md) covers lifetime, errors and examples.

`Program::groups`, `groups_y` and `groups_z` count groups per axis. `local_size` counts all invocations per group. `gemu_submit_csd_ex` copies optional `gemu_csd_options` alongside the CSD. It accepts `shared_base`, `shared_bytes` and `reverse` like `Program`. Zero selects the defaults. `Dispatch::options` holds host-only replay overrides. C layouts are unchanged. Rebuild C++ callers with the static library. See [workgroup semantics](v3d-p23.md).

For offline comparison, pass only `capture.dispatch` to `replay`, then compare `Replay::outputs` with `capture.expected` in writable BO order. To count instructions and memory operations in a C++ client, wrap a dispatch with [`Profiler::begin` and `finish`](v3d-p25.md#counting-rules).

## V3D MMIO C11 ABI

[mmio.h](../include/gemu/mmio.h) works from C11 and C++20. See the [complete client](../examples/p3/lanes.c) and [register and integration guide](v3d-p3.md).

| Call | Contract |
| --- | --- |
| `gemu_mmio_create` | Copies a `gemu_bus`. Guest physical read, write and IRQ callbacks are required. Error reporting is optional. DMA returns zero on success. Keep user data live through destruction. Serialize each instance. Callbacks must neither reenter nor throw. |
| `gemu_mmio_read / write` | Window-relative byte offset, aligned to four, size four. Supply the integer value of a little-endian register. CFG0 submits without DMA. Invalid accesses return `GEMU_INVALID_ARGUMENT`. |
| `gemu_mmio_query` | Copies the latest submission token, state, error, steps and completed waves without advancing work. The token is for host scheduling only. |
| `gemu_mmio_step` | Supply a token and a positive instruction budget. Stale or retired tokens are harmless. A fault returns its status and preserves `info.error` and earlier writes. |
| `gemu_mmio_reset / destroy` | Cancel work and lower asserted lines. The caller owns RAM. Remove host scheduling events before destruction. |

## Optional V3D timing

[Timing](../include/gemu/timing.hpp) exposes synchronous C++20 `run`, `replay`, `stats` and `reset`. The [C11 extension](../include/gemu/timing.h) adds configuration, validation, `gemu_mmio_advance` and `gemu_mmio_timing`. See the [timing guide](v3d-p4.md) for virtual clock conversion, deadlines and scope.

[EntryClock::estimate](v3d-p42.md#using-the-entry-clock) optionally estimates synchronous Pi 5 call time from a paired entry clock and the completed second replay. It does not advance the virtual clock.
