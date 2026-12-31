#ifndef GPUEMU_V1_H
#define GPUEMU_V1_H

#include <stdint.h>

/* GPUEMU-V1 experimental encoding. Unused fields must be zero. */
enum gpuemu_v1_opcode {
    GPUEMU_END = 0x01,
    GPUEMU_MOVI = 0x02,
    GPUEMU_TID = 0x03,
    GPUEMU_LANE = 0x04,
    GPUEMU_GROUP = 0x05,
    GPUEMU_ADD = 0x10,
    GPUEMU_MUL = 0x11,
    GPUEMU_SUB = 0x12,
    GPUEMU_LT = 0x13,
    GPUEMU_LD = 0x20,
    GPUEMU_ST = 0x21,
    GPUEMU_MASK = 0x30,
    GPUEMU_JMP = 0x31,
    GPUEMU_BANY = 0x32,
    GPUEMU_REDUCE_ADD = 0x40
};

enum {
    GPUEMU_V1_WIDTH = 16,
    GPUEMU_V1_REGISTERS = 16,
    GPUEMU_V1_MAX_WORDS = 65536
};

static inline uint64_t gpuemu_v1_word(uint8_t op, uint8_t dst, uint8_t a,
                                      uint8_t b, uint32_t imm) {
    return (uint64_t)op | ((uint64_t)dst << 8) | ((uint64_t)a << 16) |
           ((uint64_t)b << 24) | ((uint64_t)imm << 32);
}

#endif
