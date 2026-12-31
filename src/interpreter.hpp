#pragma once

#include "memory.hpp"
#include "v1.hpp"

namespace gpuemu {

void execute(AddressSpace &memory, std::span<const v1::Instruction> program,
             const gpuemu_launch &launch, gpuemu_stats &stats);

} // namespace gpuemu
