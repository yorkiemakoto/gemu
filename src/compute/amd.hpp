#pragma once

#include "internal.hpp"

namespace gemu::compute::detail::amd {

struct Kernel {
    std::vector<uint32_t> words;
    std::vector<uint8_t> parameters;
    std::vector<bool> defined;
    unsigned kernarg_sgpr{}, group_sgpr{}, group_dims{}, workitem_dims{};
    unsigned scalar_count{}, vector_count{}, dispatch_sgpr = UINT32_MAX;
};

enum class Op {
    suffix, end, nop, wait, clause, branch, execz, execnz, save, param,
    grid, sload, smov, sadd, ssub, smul, sabs, slt, seq, sne, seq64, sne64, scc0, scc1, vccz, vccnz,
    suadd, suaddc, sashr, sshl64, scselect, mask_and, mask_or, mask_remove,
    sgt, sge, sge_reg, sgt_exec, sle, sle_reg, le, ashr, lshl, smin, smax, subrev, mulhi,
    cvt_to_f32, cvt_to_u32, rcp, mad64, fma, fmac,
    mov, gt, ge, eq, choose, add, sub, mul, fadd, fmul, add_co, addc, addc_nc,
    add_co_reg, addc_reg, and32, or32, xor32, shl_or, shl64, load, store
};

struct Instruction {
    Op op{};
    std::string_view name{};
    Kind kind{};
    // Unified source numbers: scalar, inline constant or 256 + VGPR.
    // Destinations are plain register indices. PCs count 32-bit words.
    uint32_t next{}, dst{}, a{}, b{}, c{}, carry{};
    unsigned scalar_words = 1;
};

Kernel bind(Machine &);
std::vector<Instruction> decode(const Kernel &, Backend);

} // namespace gemu::compute::detail::amd
