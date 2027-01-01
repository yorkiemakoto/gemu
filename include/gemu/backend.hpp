#pragma once

#include <cstdint>
#include <iosfwd>
#include <span>
#include <string_view>

namespace gemu::compute {

// Explicit selection. No detection from a filename or a kernel name.
enum class Backend { invalid, v1, v3d, ptx, gfx900, gfx1030 };

struct BackendInfo {
    Backend id;
    std::string_view name, format;
    uint32_t lanes, address_bits;
    bool entry_required, model_available;
};

std::span<const BackendInfo> backends() noexcept;
const BackendInfo &backend(std::string_view name);
const BackendInfo &backend(Backend id);

enum class Access { read = 1, write = 2, read_write = 3 };

struct Buffer {
    uint64_t address;
    std::span<uint32_t> words;
    Access access = Access::read_write;
};

// Optional serial cost model for PTX and AMDGPU. Coefficients are assumptions.
// Costs are additive for each issue, branch, nonempty global load/store
// packet and distinct aligned sector per packet. No hardware calibration.
struct Costs {
    uint32_t issue = 1, branch = 1, load = 8, store = 4, sector = 1;
    uint32_t sector_bytes = 32;
};

struct Dispatch {
    Backend target = Backend::invalid;
    std::span<const uint8_t> image{}; // V1: little-endian instruction bytes
    std::string_view entry{};
    uint32_t invocations = 0;
    std::span<const uint64_t> args{}; // V1: three slot addresses. Others: source order.
    uint32_t local_size = 0; // zero selects the entry default
    uint64_t max_steps = 10'000'000;
    std::ostream *trace = nullptr;
    const Costs *costs = nullptr;
};

struct Result {
    Backend target{};
    uint32_t groups{}, waves{}, local_size{};
    uint64_t steps{}, loads{}, stores{}; // SIMD instructions and transferred 32-bit words
    uint64_t branches{}, load_packets{}, store_packets{}; // PTX and AMDGPU only
    uint64_t sectors{}, model_cycles{}; // both zero unless costs are supplied
};

// All spans are borrowed for this call. Throws std::runtime_error on invalid
// code, arguments or a device fault. Already committed stores are retained.
Result run(const Dispatch &, std::span<const Buffer> buffers = {});

} // namespace gemu::compute
