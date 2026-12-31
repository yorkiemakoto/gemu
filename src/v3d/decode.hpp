#pragma once

#include <gpuemu/v3d.hpp>
#include <stdexcept>

namespace gpuemu::v3d {

enum class Op {
    nop, mov, add, sub, min, max, umin, umax, shl, shr, asr, ror,
    bit_and, bit_or, bit_xor, bit_not, neg, clz, eidx, barrierid, tmuwt,
    fadd, faddnf, fsub, fmin, fmax, fcmp, fmul, recip, rsqrt, exp, log,
    multop, umul24, smul24, itof, utof, ftoiz, ftouz
};

enum class Target : uint8_t { discard = 6, unifa = 9, tmud = 11, tmua = 12, tmuau = 13, syncb = 18 };

enum class Unpack { absolute, none, low, high };

struct Source {
    uint32_t value = 0;
    bool immediate = false;
    Unpack unpack = Unpack::none;
};

struct Slot {
    Op op = Op::nop;
    unsigned dest = 0;
    bool magic = false;
    Source x, y;
    unsigned predicate = 0; // 1,2,3,4 -> A,B,!A,!B
    unsigned flags = 0;     // 1..3 push, 4..15 update
};

struct Instruction {
    Slot add, mul;
    bool thrsw = false, ldunif = false, ldunifa = false, ldtmu = false;
    bool uniform_rf = false;
    unsigned signal_dest = 0;

    bool branch = false, uniform_branch = false, msf_pixel = false;
    unsigned condition = 0;
    int32_t offset = 0;
};

[[noreturn]] inline void reject(const std::string &reason) {
    throw std::runtime_error(reason);
}

std::string location(size_t pc, uint64_t word);
Instruction decode(uint64_t word, size_t pc);
unsigned sources(Op op);
std::string describe(const Instruction &inst);

} // namespace gpuemu::v3d
