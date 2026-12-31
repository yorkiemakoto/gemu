#pragma once

#include <gemu/device.h>
#include <gemu/v3d.hpp>

namespace gpuemu::v3d {

struct TraceBuffer {
    uint32_t original; // logical capture address
    uint32_t address;  // replay VA
    uint32_t permissions;
    std::vector<uint32_t> before;
};

struct Dispatch {
    std::string entry;
    std::vector<TraceBuffer> buffers;
    std::vector<uint64_t> code;
    std::vector<uint32_t> uniforms;
    gemu_csd csd{};
    gemu_csd_options options{}; // host overrides, never deserialized
};

struct Capture {
    bool hardware; // source label supplied by producer, not authentication
    Dispatch dispatch;
    std::vector<std::vector<uint32_t>> expected; // writable BOs in file order
};

struct Replay {
    gemu_fence_info fence;
    std::vector<std::vector<uint32_t>> outputs;
};

// Throws std::runtime_error on invalid input, failed capture or execution fault.
Capture parse_trace(std::span<const uint8_t> bytes);
Replay replay(const Dispatch &dispatch);

} // namespace gpuemu::v3d
