#include "decode.hpp"
#include "../error.hpp"
#include "execute.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <deque>
#include <iomanip>
#include <ostream>

namespace gpuemu::v3d {
namespace {

constexpr uint32_t full = 0xffff;
using RegisterFile = std::array<Vector, 64>;

struct Output {
    Vector values{};
    uint32_t mask = full;
    uint32_t zero = 0, negative = 0, carry = 0;
};

struct Wave {
    Observer observer{};
    gemu_event event{};

    void report(gemu_event_kind kind, uint32_t lane, uint32_t address, uint32_t value) {
        if (!observer.emit) return;
        event.kind = kind;
        event.lane = lane;
        event.address = address;
        event.value = value;
        observer.emit(observer.user, &event);
    }

    RegisterFile rf{};
    uint32_t a = 0, b = 0;
    Vector rtop{};
    size_t uniform = 0;
    uint64_t unifa = 0;
    std::vector<Vector> data;
    std::deque<Vector> reads;

    uint32_t pop(const Program &p) {
        if (uniform >= p.uniforms.size()) reject("uniform stream exhausted index=" + std::to_string(uniform));
        return p.uniforms[uniform++];
    }

    uint32_t predicate(unsigned cond) const {
        switch (cond) {
        case 1: return a;
        case 2: return b;
        case 3: return full ^ a;
        case 4: return full ^ b;
        default: return full;
        }
    }

    bool taken(unsigned cond) const {
        switch (cond) {
        case 0: return true;
        case 2: return a & 1;
        case 3: return !(a & 1);
        case 4: return a == full;
        case 5: return a != full;
        case 6: return a != 0;
        case 7: return a == 0;
        default: reject("invalid branch condition");
        }
    }

    void update(unsigned flags, const Output &o) {
        if (!flags) return;
        unsigned kind = flags < 4 ? flags : flags / 4;
        uint32_t test = kind == 1 ? o.zero : kind == 2 ? o.negative : o.carry;
        if (flags < 4) {
            b = a;
            a = test;
        } else {
            switch (flags % 4) {
            case 0: a &= test; break;
            case 1: a &= ~test; break;
            case 2: a = ~a & test; break;
            case 3: a = ~(a | test) & full; break;
            }
        }
    }
};

uint32_t source(const Wave &w, Source s, unsigned lane) {
    uint32_t bits = s.immediate ? s.value : w.rf[s.value][lane];
    return s.absolute ? bits & 0x7fffffff : bits;
}

int32_t signed_word(uint32_t v) { return std::bit_cast<int32_t>(v); }
uint32_t bits(float v) { return std::bit_cast<uint32_t>(v); }

Output evaluate(const Wave &w, const Slot &s) {
    Output out;
    out.mask = w.predicate(s.predicate);
    for (unsigned l = 0; l < 16; ++l) {
        if (!(out.mask & (1u << l))) continue;
        const auto x = source(w, s.x, l), y = source(w, s.y, l);
        const auto sx = signed_word(x), sy = signed_word(y);
        const auto fx = std::bit_cast<float>(x), fy = std::bit_cast<float>(y);
        auto &v = out.values[l];
        bool carry = false;
        constexpr uint32_t low = 0x00ffffff;
        switch (s.op) {
        case Op::nop: case Op::tmuwt: break;
        case Op::mov: v = x; break;
        case Op::add: v = x + y; carry = v < x; break;
        case Op::sub: v = x - y; carry = x < y; break;
        case Op::min: v = sx < sy ? x : y; carry = sx > sy; break;
        case Op::max: v = sx > sy ? x : y; break;
        case Op::umin: v = std::min(x, y); break;
        case Op::umax: v = std::max(x, y); break;
        case Op::shl: v = x << (y & 31); break;
        case Op::shr: v = x >> (y & 31); break;
        case Op::asr: v = uint32_t(sx >> (y & 31)); break;
        case Op::ror: v = std::rotr(x, int(y & 31)); break;
        case Op::bit_and: v = x & y; break;
        case Op::bit_or: v = x | y; break;
        case Op::bit_xor: v = x ^ y; break;
        case Op::bit_not: v = ~x; break;
        case Op::neg: v = 0u - x; break;
        case Op::clz: v = uint32_t(std::countl_zero(x)); break;
        case Op::eidx: v = l; break;
        case Op::multop: v = x * y - (x & low) * (y & low); break;
        case Op::umul24: v = (x & low) * (y & low) + w.rtop[l]; break;
        case Op::smul24:
            v = uint32_t(signed_word(x << 8) >> 8) * uint32_t(signed_word(y << 8) >> 8);
            break;
        case Op::fadd: case Op::faddnf: v = bits(fx + fy); break;
        case Op::fsub: v = bits(fx - fy); break;
        case Op::fmul: v = bits(fx * fy); break;
        case Op::fmin: v = bits(std::fmin(fx, fy)); break;
        case Op::fmax: v = bits(std::fmax(fx, fy)); break;
        case Op::fcmp:
            v = fx == fy ? 0u : fx < fy ? UINT32_MAX : 1u;
            carry = fx <= fy;
            break;
        case Op::exp: v = bits(std::exp2(fx)); break;
        case Op::log: v = bits(std::log2(fx)); break;
        case Op::recip: v = bits(1.0f / fx); break;
        case Op::rsqrt: v = bits(1.0f / std::sqrt(fx)); break;
        case Op::itof: v = bits(float(sx)); break;
        case Op::utof: v = bits(float(x)); break;
        case Op::ftoiz:
            if (!(fx >= -0x1p31f && fx < 0x1p31f)) reject("FTOIZ out of range");
            v = uint32_t(int32_t(fx));
            break;
        case Op::ftouz:
            if (!(fx >= 0 && fx < 0x1p32f)) reject("FTOUZ out of range");
            v = uint32_t(fx);
            break;
        }
        if (v == 0) out.zero |= 1u << l;
        if (v >> 31) out.negative |= 1u << l;
        if (carry) out.carry |= 1u << l;
    }
    return out;
}

void tmu(Wave &w, AddressSpace &memory, const Output &out, uint32_t config) {
    unsigned width = config & 7;
    if ((config & ~7u) != 0xfffffff8u || (width != 7 && (width < 2 || width > 4)))
        reject("unsupported TMU configuration " + std::to_string(config));
    if (width == 7) width = 1;
    const bool store = !w.data.empty();
    if (store && w.data.size() != width) reject("TMUD count does not match TMU width");
    if (!store && w.reads.size() + width > 16) reject("TMU read queue overflow");
    for (unsigned component = 0; component < width; ++component) {
        Vector result{};
        for (unsigned lane = 0; lane < 16; ++lane) {
            if (!(out.mask & (1u << lane))) continue;
            const auto base = out.values[lane];
            if (base > UINT32_MAX - component * 4) reject("TMU address overflow");
            try {
                if (store) memory.store(base, component, w.data[component][lane]);
                else result[lane] = memory.load(base, component);
                w.report(store ? GEMU_STORE : GEMU_LOAD, lane, base + 4 * component,
                         store ? w.data[component][lane] : result[lane]);
            } catch (const Fault &f) {
                fail(f.status, "TMU lane=%u %s", lane, f.message);
            }
        }
        if (!store) w.reads.push_back(result);
    }
    w.data.clear();
}

void commit(const Program &p, Wave &w, AddressSpace &memory, const Slot &s, const Output &out) {
    w.update(s.flags, out);
    if (s.op == Op::multop) { w.rtop = out.values; return; }
    if (s.op == Op::umul24) w.rtop.fill(0);
    if (s.op == Op::nop || s.op == Op::tmuwt) return;
    if (!s.magic) {
        for (unsigned lane = 0; lane < 16; ++lane)
            if (out.mask & (1u << lane)) w.rf[s.dest][lane] = out.values[lane];
        return;
    }
    switch (static_cast<Target>(s.dest)) {
    case Target::discard: break;
    case Target::unifa:
        if (out.mask != full) reject("conditional UNIFA");
        w.unifa = out.values[0];
        break;
    case Target::tmud:
        if (out.mask != full || w.data.size() >= 4) reject("conditional or overflowing TMUD");
        w.data.push_back(out.values);
        break;
    case Target::tmua: tmu(w, memory, out, UINT32_MAX); break;
    case Target::tmuau: tmu(w, memory, out, w.pop(p)); break;
    }
}

void issue(const Program &p, Wave &w, AddressSpace &memory, const Instruction &i) {
    // Both ALUs, their predicates and signal sources see pre-instruction state.
    const auto add = evaluate(w, i.add);
    const auto mul = evaluate(w, i.mul);
    Vector response{};
    if (i.ldtmu) {
        if (w.reads.empty()) reject("LDTMU with empty response queue");
        response = w.reads.front();
        w.reads.pop_front();
    }
    uint32_t scalar = 0;
    if (i.ldunif) scalar = w.pop(p);
    if (i.ldunifa) {
        if (w.unifa > UINT32_MAX) reject("UNIFA address overflow");
        scalar = memory.load(w.unifa, 0);
        w.report(GEMU_LOAD, UINT32_MAX, uint32_t(w.unifa), scalar);
        w.unifa += 4;
    }
    commit(p, w, memory, i.add, add);
    commit(p, w, memory, i.mul, mul);
    if (i.ldunif || i.ldunifa) w.rf[i.ldtmu ? 0 : i.signal_dest].fill(scalar);
    if (i.ldtmu) w.rf[i.signal_dest] = response;
}

void run_wave(const Program &p, std::span<const Instruction> code, AddressSpace &memory,
              uint32_t group, uint32_t first, uint64_t limit, Result &result,
              Observer observer, std::ostream *trace) {
    Wave w;
    w.observer = observer;
    w.event.group = group;
    w.event.wave = first / 16;
    // V3D 7.1 compute payload, one-dimensional workgroups.
    const auto shift = 32 - std::bit_width(std::max(64u, p.local_size) - 1);
    w.rf[3].fill(group);
    for (uint32_t lane = 0; lane < 16; ++lane) w.rf[2][lane] = (first + lane) << shift;

    size_t pc = 0, target = 0;
    unsigned delay = 0, ending = 0;
    bool last_switch = false;
    unsigned switch_delay = 0;
    while (true) {
        auto fault = [&](const std::string &reason, gemu_status status = GEMU_INVALID_INSTRUCTION) {
            const auto detail = "group=" + std::to_string(group) + " wave=" + std::to_string(first / 16) +
                   " " + location(pc, p.code[pc]) + ": " + reason;
            fail(status, "%s", detail.c_str());
        };
        if (result.steps == limit) fault("step limit reached", GEMU_STEP_LIMIT);
        const auto &i = code[pc];
        w.event.pc = uint32_t(pc);
        w.event.instruction = p.code[pc];
        w.report(GEMU_INSTRUCTION, UINT32_MAX, 0, 0);
        if (trace)
            *trace << "group=" << group << " wave=" << first / 16 << " u=" << w.uniform
                   << " A=0x" << std::hex << w.a << std::dec << ' ' << location(pc, p.code[pc])
                   << " " << describe(i) << '\n';
        try {
            if (i.branch) {
                if (delay || ending || switch_delay) reject("branch in delay slot");
                bool taken = w.taken(i.condition);
                auto dest = int64_t(pc) + 4 + (taken ? i.offset / 8 : 0);
                if (dest < 0 || uint64_t(dest) >= code.size()) reject("branch target out of range");
                target = size_t(dest);
                if (i.uniform_branch) {
                    const int32_t bytes = signed_word(w.pop(p));
                    if (taken) {
                        const auto index = int64_t(w.uniform) + bytes / 4;
                        if (bytes % 4 || index < 0 || uint64_t(index) > p.uniforms.size())
                            reject("invalid relative uniform target");
                        w.uniform = size_t(index);
                    }
                }
                delay = 4; // this instruction and three delay slots
            } else {
                if (delay && (i.ldunif || i.ldunifa ||
                    (i.add.magic && (i.add.dest == 9 || i.add.dest == 13)) ||
                    (i.mul.magic && (i.mul.dest == 9 || i.mul.dest == 13))))
                    reject("uniform operation in branch delay slot");
                if (i.thrsw) {
                    if (ending || delay) reject("THRSW in end or branch delay slot");
                    if (switch_delay == 1 || (switch_delay && last_switch))
                        reject("illegal consecutive THRSW sequence");
                    if (p.single_segment || last_switch) {
                        ending = 3;
                    } else if (switch_delay == 2) {
                        last_switch = true;
                    } else switch_delay = 3;
                }
                issue(p, w, memory, i);
            }
        } catch (const Fault &f) {
            fault(f.message, f.status);
        } catch (const std::runtime_error &e) {
            fault(e.what());
        }
        if (switch_delay && --switch_delay == 0) w.rtop.fill(0);
        ++result.steps;
        if (ending && --ending == 0) {
            if (!w.data.empty() || !w.reads.empty()) fault("unconsumed TMU data at thread end");
            result.last_rf = w.rf;
            ++result.waves;
            return;
        }
        const auto next = delay && --delay == 0 ? target : pc + 1;
        if (next >= code.size()) fault("missing thread end or delay slot");
        pc = next;
    }
}

} // namespace

void execute(const Program &p, AddressSpace &memory, uint64_t limit, Result &result,
             Observer observer, std::ostream *trace) {
    if (p.code.empty() || p.code.size() > 65536 || !p.groups || p.groups > 65535 ||
        !p.local_size || p.local_size % 16 || p.local_size > 256 || !limit)
        reject("invalid V3D code length, dispatch shape or step budget");
    std::vector<Instruction> code;
    code.reserve(p.code.size());
    for (auto word : p.code) code.push_back(decode(word, code.size()));

    for (uint32_t g = 0; g < p.groups; ++g)
        for (uint32_t first = 0; first < p.local_size; first += 16)
            run_wave(p, code, memory, g, first, limit, result, observer, trace);
}

Result run(const Program &p, std::span<const Buffer> buffers, uint64_t limit, std::ostream *trace) {
    AddressSpace memory(256ull << 20);
    for (auto buffer : buffers) {
        if (buffer.address % 4 || buffer.words.size() > ((1ull << 32) - buffer.address) / 4)
            reject("unaligned or overflowing 32-bit mapping");
        try {
            memory.map(buffer.address, buffer.words.data(), buffer.words.size_bytes());
        } catch (const Fault &f) {
            reject(f.message);
        }
    }
    Result result;
    try {
        execute(p, memory, limit, result, {}, trace);
    } catch (const Fault &f) {
        reject(f.message);
    }
    return result;
}

} // namespace gpuemu::v3d
