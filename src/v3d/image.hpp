#pragma once
#include <gemu/v3d.hpp>

namespace gpuemu::v3d {

// G2D sends scalar words and SSBO bindings separately, after KUDA launch shaping.
struct ComputeStage {
    Program program;
    bool four_threads;
};

ComputeStage bind_cl(std::span<const uint8_t> image, std::string_view entry,
                     std::span<const uint32_t> params, std::span<const uint32_t> ssbo,
                     uint32_t groups, uint32_t local);

} // namespace gpuemu::v3d
