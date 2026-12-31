#pragma once

#include <gpuemu/v1.h>
#include <span>
#include <vector>

namespace gpuemu::v1 {

struct Instruction {
    uint8_t op, dst, a, b;
    uint32_t imm;
};

std::vector<Instruction> decode(std::span<const uint64_t> code);

} // namespace gpuemu::v1
