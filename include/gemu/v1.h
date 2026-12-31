#ifndef GEMU_V1_H
#define GEMU_V1_H

#include <gpuemu/v1.h>

/* One encoding for both API spellings. The file header remains GPUEMU-V1. */
typedef enum gpuemu_v1_opcode gemu_v1_opcode;
#define GEMU_END GPUEMU_END
#define GEMU_MOVI GPUEMU_MOVI
#define GEMU_TID GPUEMU_TID
#define GEMU_LANE GPUEMU_LANE
#define GEMU_GROUP GPUEMU_GROUP
#define GEMU_ADD GPUEMU_ADD
#define GEMU_MUL GPUEMU_MUL
#define GEMU_SUB GPUEMU_SUB
#define GEMU_LT GPUEMU_LT
#define GEMU_LD GPUEMU_LD
#define GEMU_ST GPUEMU_ST
#define GEMU_MASK GPUEMU_MASK
#define GEMU_JMP GPUEMU_JMP
#define GEMU_BANY GPUEMU_BANY
#define GEMU_REDUCE_ADD GPUEMU_REDUCE_ADD

#define GEMU_V1_WIDTH GPUEMU_V1_WIDTH
#define GEMU_V1_REGISTERS GPUEMU_V1_REGISTERS
#define GEMU_V1_MAX_WORDS GPUEMU_V1_MAX_WORDS

static inline uint64_t gemu_v1_word(uint8_t op, uint8_t dst, uint8_t a,
                                    uint8_t b, uint32_t imm) {
    return gpuemu_v1_word(op, dst, a, b, imm);
}

#endif
