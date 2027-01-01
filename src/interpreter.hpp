#pragma once

#include "memory.hpp"
#include "v1.hpp"
#include <iosfwd>

namespace gpuemu {

struct V1Observation {
    std::ostream *trace;
    uint64_t loads{}, stores{};
};

void execute(AddressSpace &memory, std::span<const v1::Instruction> program,
             const gpuemu_launch &launch, gpuemu_stats &stats, V1Observation *observe = nullptr);

} // namespace gpuemu
