#include "amd.hpp"

#include <algorithm>
#include <bit>
#include <cmath>

namespace gemu::compute::detail {
namespace {

using amd::Instruction;
using amd::Op;

struct Vector {
    std::array<uint32_t, 64> values{};
    uint64_t defined{};
};

struct Wave {
    Machine &m;
    const amd::Kernel &k;
    unsigned width;
    uint64_t exec, vcc{};
    bool has_vcc{}, has_scc{}, scc{}, kernarg_live = true;
    std::array<uint32_t, 102> scalar{};
    std::array<bool, 102> initialized{};
    std::vector<Vector> vectors;

    Wave(Machine &machine, const amd::Kernel &kernel, unsigned size)
        : m(machine), k(kernel), width(size),
          exec(mask_for(std::min(size, m.result.local_size - m.wave * size))),
          vectors(k.vector_count) {
        for (unsigned dim = 0; dim < k.group_dims; ++dim) put(k.group_sgpr + dim, dim ? 0 : m.group);
        for (unsigned dim = 0; dim < k.workitem_dims; ++dim) {
            vectors[dim].defined = exec;
            for (unsigned l = 0; l < width; ++l) vectors[dim].values[l] = dim ? 0 : m.wave * size + l;
        }
    }

    void put(unsigned r, uint32_t value) {
        if (r == k.kernarg_sgpr || r == k.kernarg_sgpr + 1) kernarg_live = false;
        scalar[r] = value;
        initialized[r] = true;
    }
    void write(unsigned r, unsigned lane, uint32_t value) {
        vectors[r].values[lane] = value;
        vectors[r].defined |= 1ull << lane;
    }
    uint32_t read(unsigned r, unsigned lane) const {
        if (r >= 256) {
            const auto &v = vectors[r - 256];
            if (!(v.defined & (1ull << lane))) m.fault(lane, "uninitialized VGPR");
            return v.values[lane];
        }
        if (r >= 240) {
            static constexpr float fp[] = {0.5f, -0.5f, 1.f, -1.f, 2.f, -2.f, 4.f, -4.f};
            return std::bit_cast<uint32_t>(fp[r - 240]);
        }
        if (r >= 193) return 192 - r;
        if (r >= 128) return r - 128;
        if (!initialized[r]) m.fault(lane, "uninitialized SGPR");
        return scalar[r];
    }
    uint64_t pair(unsigned r, unsigned lane) const {
        return uint64_t(read(r + 1, lane)) << 32 | read(r, lane);
    }
    uint64_t mask(unsigned r) const {
        if (r == 126) return exec;
        if (r == 106) {
            if (!has_vcc) m.fault(UINT32_MAX, "uninitialized VCC");
            return vcc;
        }
        return width == 32 ? read(r, UINT32_MAX) : pair(r, UINT32_MAX);
    }
    void set_mask(unsigned r, uint64_t value) {
        if (r == 126) {
            const auto valid = mask_for(std::min(width, m.result.local_size - m.wave * width));
            if (value & ~valid) m.fault(UINT32_MAX, "EXEC outside workgroup");
            exec = value;
        } else if (r == 106) {
            vcc = value;
            has_vcc = true;
        } else {
            put(r, uint32_t(value));
            if (width == 64) put(r + 1, uint32_t(value >> 32));
        }
    }
    void vector_op(const Instruction &i) {
        const auto op = i.op;
        if (!has_vcc && (op == Op::choose || op == Op::addc || op == Op::addc_nc))
            m.fault(UINT32_MAX, "uninitialized VCC");
        const auto carry_in = op == Op::addc_reg ? mask(i.c) : vcc;
        uint64_t flags{};
        for (uint64_t live = exec; live; live &= live - 1) {
            const auto lane = unsigned(std::countr_zero(live));
            const auto bit = 1ull << lane;
            if (op == Op::store) {
                const auto base = pair(i.a, lane);
                if (base > UINT64_MAX - (i.c - 1) * 4) m.fault(lane, "address overflow");
                for (unsigned n = 0; n < i.c; ++n)
                    m.store(lane, base + n * 4, read(i.b + n, lane));
                continue;
            }
            if (op == Op::load) {
                const auto base = pair(i.a, lane); // may overlap the destination VGPRs
                if (base > UINT64_MAX - (i.b - 1) * 4) m.fault(lane, "address overflow");
                for (unsigned n = 0; n < i.b; ++n)
                    write(i.dst + n, lane, m.load(lane, base + n * 4));
                continue;
            }
            const auto a = i.a == 255 ? i.c : read(i.a, lane);
            auto fp = [](uint32_t word) { return std::bit_cast<float>(word); };
            if (op == Op::mov) { write(i.dst, lane, a); continue; }
            if (op == Op::cvt_to_f32) {
                write(i.dst, lane, std::bit_cast<uint32_t>(float(a)));
                continue;
            }
            if (op == Op::cvt_to_u32) {
                const auto f = fp(a);
                if (!std::isfinite(f) || f < 0 || f >= 4294967296.0f)
                    m.fault(lane, "unsupported FP32 to u32 range");
                write(i.dst, lane, uint32_t(f));
                continue;
            }
            if (op == Op::rcp) {
                // Host FP32 reciprocal. No approximation of hardware ULPs.
                if (!std::isnormal(fp(a))) m.fault(lane, "unsupported reciprocal input");
                write(i.dst, lane, std::bit_cast<uint32_t>(1.0f / fp(a)));
                continue;
            }
            if (op == Op::shl64) {
                const auto value = pair(i.b, lane) << (a & 63);
                write(i.dst, lane, uint32_t(value));
                write(i.dst + 1, lane, uint32_t(value >> 32));
                continue;
            }
            const auto b = read(i.b, lane);
            uint32_t value;
            switch (op) {
            case Op::mad64: {
                const auto product = uint64_t(a) * b;
                const auto sum = product + pair(i.c, lane);
                if (sum < product) flags |= bit;
                write(i.dst, lane, uint32_t(sum));
                write(i.dst + 1, lane, uint32_t(sum >> 32));
                continue;
            }
            case Op::sgt: case Op::sgt_exec: if (int32_t(a) > int32_t(b)) flags |= bit; continue;
            case Op::sle: case Op::sle_reg: if (int32_t(a) <= int32_t(b)) flags |= bit; continue;
            case Op::sge: case Op::sge_reg: if (int32_t(a) >= int32_t(b)) flags |= bit; continue;
            case Op::le: if (a <= b) flags |= bit; continue;
            case Op::gt: if (a > b) flags |= bit; continue;
            case Op::ge: if (a >= b) flags |= bit; continue;
            case Op::eq: if (a == b) flags |= bit; continue;
            case Op::choose: value = (vcc & bit) ? b : a; break;
            case Op::add: value = a + b; break;
            case Op::sub: value = a - b; break;
            case Op::subrev: value = b - a; break;
            case Op::smin: value = int32_t(a) < int32_t(b) ? a : b; break;
            case Op::smax: value = int32_t(a) > int32_t(b) ? a : b; break;
            case Op::ashr: value = uint32_t(int32_t(b) >> (a & 31)); break;
            case Op::lshl: value = b << (a & 31); break;
            case Op::mul: value = a * b; break;
            case Op::mulhi: value = uint32_t((uint64_t(a) * b) >> 32); break;
            case Op::fadd: value = std::bit_cast<uint32_t>(fp(a) + fp(b)); break;
            case Op::fmul: value = std::bit_cast<uint32_t>(fp(a) * fp(b)); break;
            case Op::fma: case Op::fmac: {
                const auto z = read(op == Op::fma ? i.c : 256 + i.dst, lane);
                value = std::bit_cast<uint32_t>(std::fma(fp(a), fp(b), fp(z)));
                break;
            }
            case Op::and32: value = a & b; break;
            case Op::or32: value = a | b; break;
            case Op::xor32: value = a ^ b; break;
            case Op::shl_or: value = (a << (b & 31)) | read(i.c, lane); break;
            case Op::add_co_reg: case Op::addc_reg:
            case Op::add_co: case Op::addc: case Op::addc_nc: {
                const bool carry = op != Op::add_co && op != Op::add_co_reg && (carry_in & bit);
                const uint64_t sum = uint64_t(a) + b + carry;
                if (sum >> 32) flags |= bit;
                value = uint32_t(sum);
                break;
            }
            default: m.fault(lane, "invalid vector operation");
            }
            write(i.dst, lane, value);
        }
        if ((op == Op::mad64 && i.carry != 125) || op == Op::add_co_reg || op == Op::addc_reg)
            set_mask(i.carry, flags);
        if (op == Op::sgt_exec) exec = flags;
        if (op == Op::sge_reg || op == Op::sle_reg) set_mask(i.dst, flags);
        if (op == Op::gt || op == Op::ge || op == Op::eq || op == Op::sgt || op == Op::sge ||
            op == Op::le || op == Op::sle || op == Op::add_co || op == Op::addc) {
            has_vcc = true;
            vcc = flags;
        }
    }
    void condition(bool value) {
        has_scc = true;
        scc = value;
    }
    void run(const std::vector<Instruction> &code) {
        uint32_t pc{};
        for (;;) {
            const auto &i = code[pc];
            m.issue(pc, exec, i.name, i.kind);
            pc = i.next;
            switch (i.op) {
            case Op::end: return;
            case Op::nop: case Op::clause: case Op::wait:
                // This functional interpreter completes each access in order.
                break;
            case Op::branch: pc = i.dst; break;
            case Op::execz: if (!exec) pc = i.dst; break;
            case Op::execnz: if (exec) pc = i.dst; break;
            case Op::vccz: case Op::vccnz:
                if (!has_vcc) m.fault(UINT32_MAX, "uninitialized VCC");
                if ((vcc != 0) == (i.op == Op::vccnz)) pc = i.dst;
                break;
            case Op::scc0: case Op::scc1:
                if (!has_scc) m.fault(UINT32_MAX, "uninitialized SCC");
                if (scc == (i.op == Op::scc1)) pc = i.dst;
                break;
            case Op::seq64: case Op::sne64:
                condition((pair(i.a, UINT32_MAX) == 0) == (i.op == Op::seq64));
                break;
            case Op::scselect: {
                if (!has_scc) m.fault(UINT32_MAX, "uninitialized SCC");
                const auto value = read(scc ? i.a : i.b, UINT32_MAX);
                put(i.dst, value);
                if (i.scalar_words == 2) put(i.dst + 1, value); // -1 or 0
                break;
            }
            case Op::smov: {
                const auto value = i.a == 126 ? uint32_t(exec) : read(i.a, UINT32_MAX);
                put(i.dst, value);
                if (i.b == 2) put(i.dst + 1, value); // -1 or 0
                break;
            }
            case Op::sshl64: {
                const auto value = pair(i.a, UINT32_MAX) << (read(i.b, UINT32_MAX) & 63);
                put(i.dst, uint32_t(value));
                put(i.dst + 1, uint32_t(value >> 32));
                condition(value != 0);
                break;
            }
            case Op::sashr: {
                const auto value = int32_t(read(i.a, UINT32_MAX)) >> (read(i.b, UINT32_MAX) & 31);
                put(i.dst, uint32_t(value));
                condition(value != 0);
                break;
            }
            case Op::suadd: case Op::suaddc: {
                if (i.op == Op::suaddc && !has_scc) m.fault(UINT32_MAX, "uninitialized SCC");
                const auto sum = uint64_t(read(i.a, UINT32_MAX)) + read(i.b, UINT32_MAX) +
                                 (i.op == Op::suaddc && scc);
                put(i.dst, uint32_t(sum));
                condition((sum >> 32) != 0);
                break;
            }
            case Op::sabs: {
                auto a = read(i.a, UINT32_MAX);
                put(i.dst, int32_t(a) < 0 ? 0 - a : a);
                condition(a != 0);
                break;
            }
            case Op::slt: case Op::seq: case Op::sne: case Op::smul: case Op::sadd: case Op::ssub: {
                const auto a = read(i.a, UINT32_MAX), b = read(i.b, UINT32_MAX);
                if (i.op == Op::slt) condition(int32_t(a) < int32_t(b));
                else if (i.op == Op::seq) condition(a == b);
                else if (i.op == Op::sne) condition(a != b);
                else if (i.op == Op::smul) put(i.dst, a * b);
                else {
                    const int64_t x = int32_t(a), y = int32_t(b);
                    const auto z = i.op == Op::sadd ? x + y : x - y;
                    put(i.dst, uint32_t(z));
                    condition(z < INT32_MIN || z > INT32_MAX);
                }
                break;
            }
            case Op::mask_and: case Op::mask_or: case Op::mask_remove: {
                // GCN also uses single-word scalar logic outside the wave mask.
                const bool narrow = width == 64 && i.scalar_words == 1;
                const auto a = narrow ? read(i.a, UINT32_MAX) : mask(i.a);
                const auto b = i.b == 255 ? i.c : narrow ? read(i.b, UINT32_MAX) : mask(i.b);
                const auto result = i.op == Op::mask_or ? a | b :
                                    i.op == Op::mask_and ? a & b : a & ~b;
                if (narrow) put(i.dst, uint32_t(result));
                else set_mask(i.dst, result);
                condition(result != 0);
                break;
            }
            case Op::save:
                if (!has_vcc) m.fault(UINT32_MAX, "uninitialized VCC");
                put(i.dst, uint32_t(exec));
                if (width == 64) put(i.dst + 1, uint32_t(exec >> 32));
                exec &= vcc;
                condition(exec != 0);
                break;
            case Op::grid:
                // HSA dispatch packet grid_size_x includes all padded work-items.
                if (initialized[i.a] || initialized[i.a + 1])
                    m.fault(UINT32_MAX, "dispatch pointer overwritten");
                put(i.dst, m.result.groups * m.result.local_size);
                break;
            case Op::sload: {
                const auto address = pair(i.a, UINT32_MAX);
                if (address > UINT64_MAX - i.b) m.fault(UINT32_MAX, "address overflow");
                put(i.dst, m.load(UINT32_MAX, address + i.b));
                break;
            }
            case Op::param:
                if (!kernarg_live) m.fault(UINT32_MAX, "kernarg pointer overwritten");
                for (unsigned j = 0; j < i.b; ++j) {
                    // A burst may cover a final unused ABI alignment word.
                    // Preserve that register as undefined if read later.
                    if (i.a + j * 4 + 4 > k.parameters.size()) {
                        put(i.dst + j, 0);
                        initialized[i.dst + j] = false;
                        continue;
                    }
                    uint32_t value{};
                    for (unsigned n = 0; n < 4; ++n)
                        value |= uint32_t(k.parameters[i.a + j * 4 + n]) << (8 * n);
                    put(i.dst + j, value);
                }
                break;
            default: vector_op(i);
            }
        }
    }
};

} // namespace

void amdgpu(Machine &m) {
    const auto kernel = amd::bind(m);
    const auto code = amd::decode(kernel, m.job.target);
    const unsigned lanes = backend(m.job.target).lanes;
    for (m.group = 0; m.group < m.result.groups; ++m.group) {
        for (m.wave = 0; m.wave * lanes < m.result.local_size; ++m.wave) {
            Wave(m, kernel, lanes).run(code);
            ++m.result.waves;
        }
    }
}

} // namespace gemu::compute::detail
