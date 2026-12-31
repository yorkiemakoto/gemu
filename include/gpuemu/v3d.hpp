#pragma once

#include <array>
#include <iosfwd>
#include <span>
#include <stddef.h>
#include <stdint.h>
#include <string>
#include <string_view>
#include <vector>

namespace gpuemu::v3d {

// Synchronous C++20 API. Buffers borrow writable storage for the duration of run().
// Addresses and pointer arguments are 32-bit GPU IOVAs, never host pointers.
struct Buffer {
    uint32_t address;
    std::span<uint32_t> words;
};

struct Program {
    std::vector<uint64_t> code;
    std::vector<uint32_t> uniforms;
    uint32_t groups = 1;
    uint32_t local_size = 16;
    bool single_segment = false;
    // groups is X. local_size is the product of the three compiled dimensions.
    uint32_t groups_y = 1, groups_z = 1;
    uint32_t shared_base = 0, shared_bytes = 0; // optional group-private TMU window
    bool reverse = false; // alternate group/wave order and issue quantum for testing
};

using Vector = std::array<uint32_t, 16>;
struct Result {
    uint64_t steps = 0;
    uint32_t waves = 0;
    std::array<Vector, 64> last_rf{};
};

// The bound launch consumes the reflected arguments in source ordinal order.
// grid_stride kernels may reduce the requested group count.
Program bind(std::span<const uint8_t> image, std::string_view entry,
             std::span<const uint32_t> args, uint32_t invocations);
using Extent = std::array<uint32_t, 3>;
Program bind_nd(std::span<const uint8_t> image, std::string_view entry,
                std::span<const uint32_t> args, Extent invocations);
std::vector<uint64_t> extract(std::span<const uint8_t> image, std::string_view entry);
std::string disassemble(uint64_t word, size_t pc = 0);

// Throws std::runtime_error on a malformed image, unsupported instruction or fault.
Result run(const Program &program, std::span<const Buffer> buffers = {},
           uint64_t max_steps = 10'000'000, std::ostream *trace = nullptr);

} // namespace gpuemu::v3d
