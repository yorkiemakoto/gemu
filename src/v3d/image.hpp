#pragma once
#include <gemu/v3d.hpp>
#include <gemu/device.h>

namespace gpuemu::v3d {

// G2D sends scalar words and SSBO bindings separately, after KUDA launch shaping.
struct ComputeStage {
    Program program;
    bool four_threads;
};

ComputeStage bind_cl(std::span<const uint8_t> image, std::string_view entry,
                     std::span<const uint32_t> params, std::span<const uint32_t> ssbo,
                     Extent groups, uint32_t local);

// CL_PROGRAM uploads a GPD3 blob without the enclosing KUDA module.
ComputeStage bind_gpd3(std::span<const uint8_t> blob, std::span<const uint32_t> params,
                       std::span<const uint32_t> ssbo, Extent groups, uint32_t local);
gemu_csd make_csd(const ComputeStage &stage, uint32_t code, uint32_t uniforms);

} // namespace gpuemu::v3d
