#include "v1.hpp"
#include "error.hpp"

#include <cinttypes>

namespace gpuemu::v1 {

namespace {

const char *validate(Instruction i, size_t count) {
    if (i.dst >= GPUEMU_V1_REGISTERS || i.a >= GPUEMU_V1_REGISTERS ||
        i.b >= GPUEMU_V1_REGISTERS)
        return "invalid register";
    bool reserved = false;
    switch (i.op) {
    case GPUEMU_END:
        reserved = i.dst || i.a || i.b || i.imm;
        break;
    case GPUEMU_MOVI:
        reserved = i.a || i.b;
        break;
    case GPUEMU_TID:
    case GPUEMU_LANE:
    case GPUEMU_GROUP:
        reserved = i.a || i.b || i.imm;
        break;
    case GPUEMU_ADD:
    case GPUEMU_MUL:
    case GPUEMU_SUB:
    case GPUEMU_LT:
        reserved = i.imm != 0;
        break;
    case GPUEMU_LD:
    case GPUEMU_ST:
        if (i.imm >= 3)
            return "invalid buffer slot";
        reserved = i.op == GPUEMU_LD ? i.b != 0 : i.dst != 0;
        break;
    case GPUEMU_MASK:
        reserved = i.dst || i.b || i.imm;
        break;
    case GPUEMU_JMP:
    case GPUEMU_BANY:
        if (i.imm >= count)
            return "branch target outside program";
        reserved = i.dst || i.b || (i.op == GPUEMU_JMP && i.a);
        break;
    case GPUEMU_REDUCE_ADD:
        reserved = i.b || i.imm;
        break;
    default:
        return "unknown opcode";
    }
    return reserved ? "nonzero reserved field" : nullptr;
}

} // namespace

std::vector<Instruction> decode(std::span<const uint64_t> code) {
    std::vector<Instruction> program;
    program.reserve(code.size());
    for (const uint64_t word : code) {
        const Instruction i{uint8_t(word), uint8_t(word >> 8), uint8_t(word >> 16),
                            uint8_t(word >> 24), uint32_t(word >> 32)};
        if (const auto *reason = validate(i, code.size()))
            fail(GPUEMU_INVALID_INSTRUCTION, "pc=%zu word=0x%016" PRIx64 ": %s",
                 program.size(), word, reason);
        program.push_back(i);
    }
    return program;
}

} // namespace gpuemu::v1
