#include "amd.hpp"

#include <algorithm>
#include <sstream>

namespace gemu::compute::detail::amd {
namespace {

struct Decoder {
    const Kernel &k;
    bool rdna;
    uint32_t pc{};

    [[noreturn]] void error(std::string_view message) const {
        std::ostringstream out;
        out << (rdna ? "gfx1030" : "gfx900") << " pc=" << pc << " (0x"
            << std::hex << k.words[pc] << "): " << message;
        reject(out.str());
    }

    void vgpr(unsigned r, unsigned count = 1) const {
        if (r + count > k.vector_count) error("invalid VGPR");
    }
    void sgpr(unsigned r, unsigned count) const {
        if (r + count > k.scalar_count || r % std::min(4u, count)) error("invalid SGPR");
    }
    void source(unsigned r) const {
        if (r >= 256) vgpr(r - 256);
        else if (r >= k.scalar_count && !(r >= 128 && r <= 208) && !(r >= 240 && r <= 247))
            error("unsupported scalar source");
    }
    unsigned second() const {
        if (pc + 1 >= k.words.size()) error("missing second instruction word");
        return k.words[pc + 1];
    }

    Instruction decode() const {
        const unsigned w = k.words[pc], hi = w >> 16;
        const unsigned a = w & 511, b = 256 + ((w >> 9) & 255), dst = (w >> 17) & 255;
        if (w == 0xbf810000) return {Op::end, "s_endpgm", Kind::alu, pc + 1};
        if (w == 0xbf800000) return {Op::nop, "s_nop", Kind::alu, pc + 1};
        if (hi == 0xbf8c) return {Op::wait, "s_waitcnt", Kind::alu, pc + 1};
        if (rdna && (w == 0xbfa00001 || w == 0xbfa00002))
            return {Op::nop, "s_inst_prefetch", Kind::alu, pc + 1};
        if (rdna && (w & 0xffffffc0) == 0xbfa10000)
            return {Op::clause, "s_clause", Kind::alu, pc + 1};
        if (hi == 0xbf82 || (hi >= 0xbf84 && hi <= 0xbf89)) {
            auto to = uint32_t(int32_t(pc) + 1 + int16_t(w));
            if (hi == 0xbf84) return {Op::scc0, "s_cbranch_scc0", Kind::branch, pc + 1, to};
            if (hi == 0xbf85) return {Op::scc1, "s_cbranch_scc1", Kind::branch, pc + 1, to};
            if (hi == 0xbf82) return {Op::branch, "s_branch", Kind::branch, pc + 1, to};
            if (hi == 0xbf86) return {Op::vccz, "s_cbranch_vccz", Kind::branch, pc + 1, to};
            if (hi == 0xbf87) return {Op::vccnz, "s_cbranch_vccnz", Kind::branch, pc + 1, to};
            if (hi == 0xbf88) return {Op::execz, "s_cbranch_execz", Kind::branch, pc + 1, to};
            return {Op::execnz, "s_cbranch_execnz", Kind::branch, pc + 1, to};
        }
        if ((w & 0xff80ffff) == (rdna ? 0xbe803c6a : 0xbe80206a)) {
            const auto reg = hi & 127;
            sgpr(reg, rdna ? 1 : 2);
            return {Op::save, rdna ? "s_and_saveexec_b32" : "s_and_saveexec_b64",
                    Kind::alu, pc + 1, reg};
        }
        const auto sd = hi & 127, sx = w & 255, sy = (w >> 8) & 255;
        if ((w & 0xff80ff00) == (rdna ? 0xbe800300u : 0xbe800000u) ||
            (!rdna && (w & 0xff80ff00) == 0xbe800100)) {
            const auto count = sy == 1 ? 2u : 1u;
            sgpr(sd, count);
            if (count == 2 && sx != 128 && sx != 193) error("unsupported s_mov_b64 source");
            if (sx != 126) source(sx);
            return {Op::smov, count == 2 ? "s_mov_b64" : "s_mov_b32", Kind::alu,
                    pc + 1, sd, sx, count};
        }
        if ((w & 0xff80ff00) == (rdna ? 0xbe803400u : 0xbe803000u)) {
            sgpr(sd, 1); source(sx);
            return {Op::sabs, "s_abs_i32", Kind::alu, pc + 1, sd, sx};
        }
        if ((hi == 0xbf12 || hi == 0xbf13) && sy == 128) {
            sgpr(sx, 2);
            if (hi == 0xbf12) return {Op::seq64, "s_cmp_eq_u64", Kind::alu, pc + 1, 0, sx};
            return {Op::sne64, "s_cmp_lg_u64", Kind::alu, pc + 1, 0, sx};
        }
        if (hi == 0xbf04 || hi == 0xbf06 || hi == 0xbf07) {
            source(sx); source(sy);
            if (hi == 0xbf04) return {Op::slt, "s_cmp_lt_i32", Kind::alu, pc + 1, 0, sx, sy};
            if (hi == 0xbf07) return {Op::sne, "s_cmp_lg_u32", Kind::alu, pc + 1, 0, sx, sy};
            return {Op::seq, "s_cmp_eq_u32", Kind::alu, pc + 1, 0, sx, sy};
        }
        const auto sop2 = w & 0xff800000;
        if (sop2 == 0x85000000 || (!rdna && sop2 == 0x85800000)) {
            const bool wide = sop2 == 0x85800000;
            sgpr(sd, wide ? 2 : 1); source(sx); source(sy);
            if (wide && (sx != 193 || sy != 128)) error("unsupported s_cselect_b64 inputs");
            return {Op::scselect, wide ? "s_cselect_b64" : "s_cselect_b32", Kind::alu,
                    pc + 1, sd, sx, sy, 0, 0, wide ? 2u : 1u};
        }
        if (sop2 == (rdna ? 0x8f800000u : 0x8e800000u)) {
            sgpr(sd, 2); sgpr(sx, 2); source(sy);
            return {Op::sshl64, "s_lshl_b64", Kind::alu, pc + 1, sd, sx, sy};
        }
        if (sop2 == (rdna ? 0x91000000u : 0x90000000u)) {
            sgpr(sd, 1); source(sx); source(sy);
            return {Op::sashr, "s_ashr_i32", Kind::alu, pc + 1, sd, sx, sy};
        }
        if (sop2 == 0x80000000 || sop2 == 0x82000000 ||
            sop2 == 0x81000000 || sop2 == 0x81800000 ||
            sop2 == (rdna ? 0x93000000u : 0x92000000u)) {
            sgpr(sd, 1); source(sx); source(sy);
            if (sop2 == 0x80000000) return {Op::suadd, "s_add_u32", Kind::alu, pc + 1, sd, sx, sy};
            if (sop2 == 0x82000000) return {Op::suaddc, "s_addc_u32", Kind::alu, pc + 1, sd, sx, sy};
            if (sop2 == 0x81000000) return {Op::sadd, "s_add_i32", Kind::alu, pc + 1, sd, sx, sy};
            if (sop2 == 0x81800000) return {Op::ssub, "s_sub_i32", Kind::alu, pc + 1, sd, sx, sy};
            return {Op::smul, "s_mul_i32", Kind::alu, pc + 1, sd, sx, sy};
        }
        const bool narrow_and = sop2 == (rdna ? 0x87000000u : 0x86000000u);
        const bool narrow_or = sop2 == (rdna ? 0x88000000u : 0x87000000u);
        const bool mask_and = narrow_and || (!rdna && sop2 == 0x86800000);
        const bool mask_or = narrow_or || (!rdna && sop2 == 0x87800000);
        if (mask_and || mask_or || sop2 == (rdna ? 0x8a000000u : 0x89800000u)) {
            const auto count = rdna || narrow_or || narrow_and ? 1u : 2u;
            auto special = [&](unsigned r) { return (rdna || count == 2) && (r == 106 || r == 126); };
            if (!special(sd)) sgpr(sd, count);
            if (!special(sx)) sgpr(sx, count);
            const bool literal = count == 1 && sy == 255;
            if (!special(sy) && !literal) {
                if (count == 1) source(sy);
                else sgpr(sy, 2);
            }
            const auto op = mask_and ? Op::mask_and : mask_or ? Op::mask_or : Op::mask_remove;
            const auto name = mask_and ? (count == 1 ? "s_and_b32" : "s_and_b64") :
                              mask_or ? (count == 1 ? "s_or_b32" : "s_or_b64") :
                                        (count == 1 ? "s_andn2_b32" : "s_andn2_b64");
            return {op, name, Kind::alu, pc + 1 + literal, sd, sx, sy,
                    literal ? second() : 0, 0, count};
        }
        if ((w & 0xffe3e000) == (rdna ? 0xf4000000u : 0xc0020000u)) {
            unsigned size = (w >> 18) & 7, reg = (w >> 6) & 127;
            unsigned ext = second(), off = ext & 0xfffff;
            static constexpr std::string_view names[] = {
                "s_load_dword", "s_load_dwordx2", "s_load_dwordx4", "s_load_dwordx8", "s_load_dwordx16"
            };
            const unsigned base = (w & 63) * 2;
            if (size > 4 || (ext & 0xfff00000) != (rdna ? 0xfa000000u : 0u) || off % 4)
                error("invalid kernarg load encoding");
            sgpr(reg, 1u << size);
            if (base != k.kernarg_sgpr) {
                sgpr(base, 2);
                if (size != 0) error("unsupported scalar load width");
                if (base == k.dispatch_sgpr) {
                    if (off != 12) error("unsupported dispatch packet field");
                    return {Op::grid, names[0], Kind::alu, pc + 2, reg, base};
                }
                return {Op::sload, names[0], Kind::scalar_load, pc + 2, reg, base, off};
            }
            if (off >= k.parameters.size() ||
                off + (4u << size) > ((k.parameters.size() + 7) & ~size_t{7}))
                error("invalid kernarg load");
            for (unsigned i = off; i < off + (4u << size); ++i)
                if (i < k.defined.size() && !k.defined[i]) error("read of unavailable kernarg bytes");
            return {Op::param, names[size], Kind::alu, pc + 2, reg, off, 1u << size};
        }
        const bool wide_store = w == (rdna ? 0xdc788000u : 0xdc7c8000u);
        const bool wide = wide_store || w == (rdna ? 0xdc388000u : 0xdc5c8000u);
        if (wide || w == (rdna ? 0xdc308000u : 0xdc508000u) || w == 0xdc708000) {
            const bool store = wide_store || w == 0xdc708000;
            const auto ext = second(), addr = ext & 255, data = (ext >> 8) & 255, vd = ext >> 24;
            if (((ext >> 16) & 255) != (rdna ? 125u : 127u) || (store ? vd : data))
                error("unsupported global address mode");
            vgpr(addr, 2);
            vgpr(store ? data : vd, wide ? 4 : 1);
            if (store) return {Op::store, wide ? "global_store_dwordx4" : "global_store_dword",
                               Kind::store, pc + 2, 0, addr + 256, data + 256, wide ? 4u : 1u};
            return {Op::load, wide ? "global_load_dwordx4" : "global_load_dword",
                    Kind::load, pc + 2, vd, addr + 256, wide ? 4u : 1u};
        }
        const auto vop1 = w & 0xfe01fe00;
        if (vop1 == 0x7e000200 || vop1 == 0x7e000c00 || vop1 == 0x7e000e00 ||
            vop1 == (rdna ? 0x7e005400u : 0x7e004400u)) {
            vgpr(dst); source(a);
            if (vop1 == 0x7e000200) return {Op::mov, "v_mov_b32", Kind::alu, pc + 1, dst, a};
            if (vop1 == 0x7e000c00) return {Op::cvt_to_f32, "v_cvt_f32_u32", Kind::alu, pc + 1, dst, a};
            if (vop1 == 0x7e000e00) return {Op::cvt_to_u32, "v_cvt_u32_f32", Kind::alu, pc + 1, dst, a};
            return {Op::rcp, "v_rcp_f32", Kind::alu, pc + 1, dst, a};
        }
        const auto vopc = w & 0xfffe0000;
        if (rdna && ((w & 0xffffff00) == 0xd4860000 || (w & 0xffffff00) == 0xd4830000)) {
            const auto ext = second(), x = ext & 511, y = (ext >> 9) & 511;
            if (ext >> 18 != 128) error("unsupported comparison modifier");
            sgpr(w & 255, 1); source(x); source(y);
            if (hi == 0xd483) return {Op::sle_reg, "v_cmp_le_i32", Kind::alu, pc + 2, w & 255, x, y};
            return {Op::sge_reg, "v_cmp_ge_i32", Kind::alu, pc + 2, w & 255, x, y};
        }
        if (rdna && vopc == 0x7d280000) {
            source(a); source(b);
            return {Op::sgt_exec, "v_cmpx_gt_i32", Kind::alu, pc + 1, 0, a, b};
        }
        if (vopc == (rdna ? 0x7d080000u : 0x7d880000u) ||
            vopc == (rdna ? 0x7d0c0000u : 0x7d8c0000u)) {
            source(a); source(b);
            if (vopc & 0x40000) return {Op::sge, "v_cmp_ge_i32", Kind::alu, pc + 1, 0, a, b};
            return {Op::sgt, "v_cmp_gt_i32", Kind::alu, pc + 1, 0, a, b};
        }
        if (vopc == (rdna ? 0x7d060000u : 0x7d860000u)) {
            source(a); source(b);
            return {Op::sle, "v_cmp_le_i32", Kind::alu, pc + 1, 0, a, b};
        }
        if (vopc == (rdna ? 0x7d860000u : 0x7d960000u)) {
            source(a); source(b);
            return {Op::le, "v_cmp_le_u32", Kind::alu, pc + 1, 0, a, b};
        }
        if (vopc == (rdna ? 0x7d8c0000u : 0x7d9c0000u)) {
            source(a); source(b);
            return {Op::ge, "v_cmp_ge_u32", Kind::alu, pc + 1, 0, a, b};
        }
        if (vopc == (rdna ? 0x7d880000u : 0x7d980000u) ||
            vopc == (rdna ? 0x7d840000u : 0x7d940000u)) {
            source(a); source(b);
            if (vopc & 0x80000) return {Op::gt, "v_cmp_gt_u32", Kind::alu, pc + 1, 0, a, b};
            return {Op::eq, "v_cmp_eq_u32", Kind::alu, pc + 1, 0, a, b};
        }
        // VOP2 and VOP3 encodings differ across generations, including the
        // meaning of the same opcode. Never try the other target on a miss.
        struct Encoding { unsigned vega, navi; Op op; std::string_view name; };
        static constexpr Encoding short_ops[] = {
            {0x00, 0x02, Op::choose, "v_cndmask_b32"},
            {0x02, 0x06, Op::fadd, "v_add_f32"},
            {0x0a, 0x10, Op::fmul, "v_mul_f32"},
            {0x18, 0x22, Op::smin, "v_min_i32"},
            {0x1a, 0x24, Op::smax, "v_max_i32"},
            {0x22, 0x30, Op::ashr, "v_ashrrev_i32"},
            {0x24, 0x34, Op::lshl, "v_lshlrev_b32"},
            {0x26, 0x36, Op::and32, "v_and_b32"},
            {0x28, 0x38, Op::or32, "v_or_b32"},
            {0x2a, 0x3a, Op::xor32, "v_xor_b32"},
            {0x32, 0xff, Op::add_co, "v_add_co_u32"},
            {0x38, 0xff, Op::addc, "v_addc_co_u32"},
            {0xff, 0x56, Op::fmac, "v_fmac_f32"},
            {0x68, 0x4a, Op::add, "v_add_u32"},
            {0x6a, 0x4c, Op::sub, "v_sub_u32"},
            {0x6c, 0x4e, Op::subrev, "v_subrev_u32"},
        };
        for (const auto &e : short_ops) if ((w >> 24 & 0xfe) == (rdna ? e.navi : e.vega)) {
            vgpr(dst); source(b);
            if (a == 255) return {e.op, e.name, Kind::alu, pc + 2, dst, a, b, second()};
            source(a);
            return {e.op, e.name, Kind::alu, pc + 1, dst, a, b};
        }
        if (!rdna && (hi == 0xd119 || hi == 0xd11c) && !(w & 0x8000)) {
            const auto ext = second(), x = ext & 511, y = (ext >> 9) & 511, z = (ext >> 18) & 511;
            const auto carry = (w >> 8) & 127;
            if (ext >> 27 || (hi == 0xd119 && z)) error("unsupported add carry operands");
            source(x); source(y); sgpr(carry, 2); vgpr(w & 255);
            if (hi == 0xd11c) sgpr(z, 2);
            return {hi == 0xd119 ? Op::add_co_reg : Op::addc_reg,
                    hi == 0xd119 ? "v_add_co_u32" : "v_addc_co_u32", Kind::alu,
                    pc + 2, w & 255, x, y, z, carry};
        }
        if ((rdna && (w >> 8) == 0xd5767d) || (!rdna && hi == 0xd1e8 && !(w & 0x8000))) {
            const auto ext = second(), x = ext & 511, y = (ext >> 9) & 511, z = (ext >> 18) & 511;
            const auto carry = (w >> 8) & 127;
            if (ext >> 27 || z < 256) error("unsupported v_mad_u64_u32 operands");
            if (!rdna) sgpr(carry, 2);
            source(x); source(y); vgpr(z - 256, 2); vgpr(w & 255, 2);
            return {Op::mad64, "v_mad_u64_u32", Kind::alu, pc + 2, w & 255, x, y, z, carry};
        }
        static constexpr Encoding long_ops[] = {
            {0xd1cb00, UINT32_MAX, Op::fma, "v_fma_f32"},
            {0xd20000, 0xd76f00, Op::shl_or, "v_lshl_or_b32"},
            {0xd28f00, 0xd6ff00, Op::shl64, "v_lshlrev_b64"},
            {0xd28500, 0xd56900, Op::mul, "v_mul_lo_u32"},
            {0xd28600, 0xd56a00, Op::mulhi, "v_mul_hi_u32"},
            {UINT32_MAX, 0xd70f6a, Op::add_co, "v_add_co_u32"},
            {UINT32_MAX, 0xd5287d, Op::addc_nc, "v_add_co_ci_u32"},
        };
        for (const auto &e : long_ops) if ((w >> 8) == (rdna ? e.navi : e.vega)) {
            auto ext = second(), x = ext & 511, y = (ext >> 9) & 511, z = (ext >> 18) & 511;
            if (ext >> 27) error("unsupported VOP3 modifiers");
            vgpr(w & 255, e.op == Op::shl64 ? 2 : 1);
            source(x); source(y);
            if (e.op == Op::shl64) {
                if (y < 256) error("expected vector pair");
                vgpr(y - 256, 2);
            }
            if (e.op == Op::shl_or || e.op == Op::fma) source(z);
            else if (z != (e.op == Op::addc_nc ? 106u : rdna ? 128u : 0u))
                error("unsupported VOP3 source");
            return {e.op, e.name, Kind::alu, pc + 2, w & 255, x, y, z};
        }
        error("unsupported instruction");
    }

    std::vector<Instruction> program() {
        std::vector<Instruction> out(k.words.size());
        for (pc = 0; pc < out.size(); pc = out[pc].next) out[pc] = decode();
        for (pc = 0; pc < out.size(); ++pc) {
            const auto &i = out[pc];
            if (i.kind == Kind::branch && (i.dst >= out.size() || out[i.dst].op == Op::suffix))
                error("invalid branch target");
            if (i.op != Op::suffix && i.op != Op::end && i.op != Op::branch && i.next == out.size())
                error("kernel can fall through");
        }
        return out;
    }
};

} // namespace

std::vector<Instruction> decode(const Kernel &kernel, Backend target) {
    return Decoder{kernel, target == Backend::gfx1030}.program();
}

} // namespace gemu::compute::detail::amd
