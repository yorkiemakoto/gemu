#include "decode.hpp"
#include "../error.hpp"
#include "execute.hpp"
#include "timing.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <deque>
#include <iomanip>
#include <ostream>
#include <optional>

namespace gpuemu::v3d {
namespace {

constexpr uint32_t full = 0xffff;
using RegisterFile = std::array<Vector, 64>;

struct Output {
    Vector values{};
    uint32_t mask = full;
    uint32_t zero = 0, negative = 0, carry = 0;
};

// A host program has known lengths and is decoded in full before execution.
// CSD registers contain only addresses. Never read past a branch or thread
// end to guess the length of a guest stream.
struct Streams {
    const Program &program;
    WordMemory &memory;
    std::span<const Instruction> code;
    uint32_t code_va = 0, uniform_va = 0;

    size_t instructions() const { return code.empty() ? 65536 : code.size(); }
    size_t uniforms() const { return code.empty() ? 16384 : program.uniforms.size(); }

    Instruction fetch(size_t pc, uint64_t &word) const {
        if (!code.empty()) {
            word = program.code[pc];
            return code[pc];
        }
        const auto index = uint32_t(pc * 2);
        word = memory.load(code_va, index);
        word |= uint64_t(memory.load(code_va, index + 1)) << 32;
        return decode(word, pc);
    }
};

struct Wave {
    struct Atomic { Output address; unsigned op; };
    std::optional<Atomic> deferred;
    Timeline *model = nullptr;
    Observer observer{};
    gemu_event event{};
    std::ostream *trace = nullptr;
    uint32_t active = full;
    size_t pc = 0, target = 0;
    unsigned delay = 0, ending = 0, switch_delay = 0;
    bool last_switch = false, done = false, syncing = false;
    size_t barrier_pc = 0;
    uint64_t barrier_word = 0;
    uint32_t round = 0;

    [[noreturn]] void fault(const std::string &reason, gemu_status status = GEMU_INVALID_INSTRUCTION) {
        const auto detail = "group=" + std::to_string(event.group) + " wave=" + std::to_string(event.wave) +
               " " + location(pc, event.instruction) + ": " + reason;
        fail(status, "%s", detail.c_str());
    }

    bool waiting() const { return syncing && !switch_delay; }

    // Keep the issue PC and lane when a later instruction drains a store.
    std::vector<gemu_event> stores;

    void emit(const gemu_event &e) const {
        if (observer.emit) observer.emit(observer.user, &e);
        if (!trace || e.kind == GEMU_INSTRUCTION) return;
        *trace << "group=" << e.group << " wave=" << e.wave << " pc=" << e.pc;
        if (e.kind == GEMU_BARRIER_WAIT || e.kind == GEMU_BARRIER_RELEASE)
            *trace << (e.kind == GEMU_BARRIER_WAIT ? " barrier-wait" : " barrier-release")
                   << " round=" << e.value;
        else if (e.kind == GEMU_TMU_WAIT) *trace << " tmuwt";
        else {
            if (e.lane != UINT32_MAX) *trace << " lane=" << e.lane;
            *trace << (e.kind == GEMU_LOAD ? " load" : e.kind == GEMU_STORE ? " store" : " atomic-old")
                   << " address=0x" << std::hex << e.address << " value=0x" << e.value << std::dec;
        }
        *trace << '\n';
    }

    void drain(WordMemory &memory) {
        for (const auto &e : stores) {
            memory.store(e.address, 0, e.value);
            emit(e);
        }
        stores.clear();
    }

    void report(gemu_event_kind kind, uint32_t lane, uint32_t address, uint32_t value) {
        if (!observer.emit && !trace) return;
        event.kind = kind;
        event.lane = lane;
        event.address = address;
        event.value = value;
        emit(event);
    }

    RegisterFile rf{};
    uint32_t a = 0, b = 0;
    Vector rtop{};
    size_t uniform = 0;
    uint64_t unifa = 0;
    std::vector<Vector> data;
    std::deque<Vector> reads;

    uint32_t pop(const Streams &streams) {
        if (uniform >= streams.uniforms())
            reject("uniform stream exhausted index=" + std::to_string(uniform));
        if (streams.code.empty()) return streams.memory.load(streams.uniform_va, uint32_t(uniform++));
        return streams.program.uniforms[uniform++];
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
        case 4: return a == active;
        case 5: return a != active;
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
            case 3: a = ~(a | test) & active; break;
            }
        }
    }
};

// QPU float input .l/.h selects a binary16 field, widened before the FP32 op.
uint32_t widen_half(uint32_t h) {
    const uint32_t sign = (h & 0x8000u) << 16;
    const uint32_t exponent = (h >> 10) & 31;
    uint32_t fraction = h & 1023;
    if (exponent == 31) return sign | 0x7f800000u | (fraction << 13);
    if (exponent) return sign | ((exponent + 112) << 23) | (fraction << 13);
    if (!fraction) return sign;
    unsigned shift = unsigned(std::countl_zero(fraction)) - 21;
    return sign | ((113 - shift) << 23) | (((fraction << shift) & 1023) << 13);
}

uint32_t source(const Wave &w, Source s, unsigned lane) {
    uint32_t bits = s.immediate ? s.value : w.rf[s.value][lane];
    if (s.unpack == Unpack::low) return widen_half(bits);
    if (s.unpack == Unpack::high) return widen_half(bits >> 16);
    return s.unpack == Unpack::absolute ? bits & 0x7fffffff : bits;
}

int32_t signed_word(uint32_t v) { return std::bit_cast<int32_t>(v); }
uint32_t bits(float v) { return std::bit_cast<uint32_t>(v); }

Output evaluate(const Wave &w, const Slot &s) {
    Output out;
    out.mask = w.active & w.predicate(s.predicate);
    for (unsigned l = 0; l < 16; ++l) {
        if (!(out.mask & (1u << l))) continue;
        const auto x = source(w, s.x, l), y = source(w, s.y, l);
        const auto sx = signed_word(x), sy = signed_word(y);
        const auto fx = std::bit_cast<float>(x), fy = std::bit_cast<float>(y);
        auto &v = out.values[l];
        bool carry = false;
        constexpr uint32_t low = 0x00ffffff;
        switch (s.op) {
        case Op::nop: case Op::barrierid: case Op::tmuwt: break;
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

void atomic(Wave &w, WordMemory &memory, const Output &out, unsigned op) {
    Vector old{};
    for (unsigned lane = 0; lane < 16; ++lane) {
        if (!(out.mask & (1u << lane))) continue;
        const auto addr = out.values[lane];
        try {
            old[lane] = memory.load(addr, 0);
            uint32_t next = old[lane];
            if (w.data.empty()) next += op == 8 ? 1u : UINT32_MAX;
            else if (op == 0) next += w.data.front()[lane];
            else if (op == 8) next &= w.data.front()[lane];
            else next |= w.data.front()[lane];
            memory.store(addr, 0, next);
            w.report(GEMU_ATOMIC_OLD, lane, addr, old[lane]);
            w.report(GEMU_STORE, lane, addr, next);
        } catch (const Fault &f) {
            fail(f.status, "TMU atomic lane=%u %s", lane, f.message);
        }
    }
    w.reads.push_back(old);
    w.data.clear();
}

void tmu(Wave &w, WordMemory &memory, const Output &out, uint32_t config) {
    // TMUAU: bits 6:3 select the op. No TMUD means READ_INC/DEC,
    // one TMUD selects a write operation. Both return the previous word.
    if (config == 0xffffffc7 || config == 0xffffffcf || config == 0xffffff87) {
        const auto op = (config >> 3) & 15;
        if (w.data.size() > 1 || (!op && w.data.empty()))
            reject("unsupported atomic TMUD count or cache request");
        if (w.reads.size() == 16) reject("TMU read queue overflow");
        w.drain(memory);
        if (w.model) {
            w.model->memory(w.event.wave, Access::atomic, out.values, out.mask, 1);
            if (!w.model->due()) {
                w.deferred = Wave::Atomic{out, op};
                return;
            }
        }
        atomic(w, memory, out, op);
        return;
    }
    unsigned width = config & 7;
    if ((config & ~7u) != 0xfffffff8u || (width != 7 && (width < 2 || width > 4)))
        reject("unsupported TMU configuration " + std::to_string(config));
    if (width == 7) width = 1;
    const bool store = !w.data.empty();
    if (store && w.data.size() != width) reject("TMUD count does not match TMU width");
    if (!store && w.reads.size() + width > 16) reject("TMU read queue overflow");
    // At most one store packet per wave. Complete it before the next
    // request, a wait, a barrier or thread end. Validate at issue time.
    w.drain(memory);
    for (unsigned component = 0; component < width; ++component) {
        Vector result{};
        for (unsigned lane = 0; lane < 16; ++lane) {
            if (!(out.mask & (1u << lane))) continue;
            const auto base = out.values[lane];
            if (base > UINT32_MAX - component * 4)
                reject("TMU address overflow lane=" + std::to_string(lane));
            try {
                if (store) {
                    memory.check_store(base, component);
                    auto e = w.event;
                    e.kind = GEMU_STORE;
                    e.lane = lane;
                    e.address = base + 4 * component;
                    e.value = w.data[component][lane];
                    w.stores.push_back(e);
                } else {
                    result[lane] = memory.load(base, component);
                    w.report(GEMU_LOAD, lane, base + 4 * component, result[lane]);
                }
            } catch (const Fault &f) {
                fail(f.status, "TMU lane=%u %s", lane, f.message);
            }
        }
        if (!store) w.reads.push_back(result);
    }
    if (w.model) w.model->memory(w.event.wave, store ? Access::store : Access::load,
                                 out.values, out.mask, width);
    w.data.clear();
}

void commit(const Streams &streams, Wave &w, const Slot &s, const Output &out) {
    auto &memory = streams.memory;
    w.update(s.flags, out);
    if (s.op == Op::multop) { w.rtop = out.values; return; }
    if (s.op == Op::umul24) w.rtop.fill(0);
    if (s.op == Op::nop) return;
    if (s.op == Op::tmuwt) {
        w.drain(memory);
        w.report(GEMU_TMU_WAIT, UINT32_MAX, 0, 0);
        return;
    }
    if (!s.magic) {
        for (unsigned lane = 0; lane < 16; ++lane)
            if (out.mask & (1u << lane)) w.rf[s.dest][lane] = out.values[lane];
        return;
    }
    switch (static_cast<Target>(s.dest)) {
    case Target::discard: break;
    case Target::syncb:
        if (!w.switch_delay || w.syncing || w.ending || w.delay || w.last_switch)
            reject("BARRIERID requires a unique non-terminal THRSW or its delay slot");
        if (!w.data.empty() || !w.reads.empty()) reject("outstanding TMU data at barrier");
        w.drain(memory);
        w.syncing = true;
        w.barrier_pc = w.pc;
        w.barrier_word = w.event.instruction;
        break;
    case Target::unifa:
        if (out.mask != w.active) reject("conditional UNIFA");
        w.unifa = out.values[0];
        break;
    case Target::tmud:
        if (out.mask != w.active || w.data.size() >= 4) reject("conditional or overflowing TMUD");
        w.data.push_back(out.values);
        break;
    case Target::tmua: tmu(w, memory, out, UINT32_MAX); break;
    case Target::tmuau: tmu(w, memory, out, w.pop(streams)); break;
    }
}

void issue(const Streams &streams, Wave &w, const Instruction &i) {
    auto &memory = streams.memory;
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
    if (i.ldunif) scalar = w.pop(streams);
    if (i.ldunifa) {
        if (w.unifa > UINT32_MAX) reject("UNIFA address overflow");
        w.drain(memory);
        scalar = memory.load(w.unifa, 0);
        if (w.model) w.model->memory(w.event.wave, Access::unifa, {uint32_t(w.unifa)}, 1, 1);
        w.report(GEMU_LOAD, UINT32_MAX, uint32_t(w.unifa), scalar);
        w.unifa += 4;
    }
    commit(streams, w, i.add, add);
    commit(streams, w, i.mul, mul);
    if (i.ldunif || i.ldunifa) w.rf[i.ldtmu ? 0 : i.signal_dest].fill(scalar);
    if (i.ldtmu) w.rf[i.signal_dest] = response;
}

// Keep a fetched instruction across a dependency stall. Guest fetches are
// real DMA: neither retry them nor fetch past the virtual time boundary.
struct Pending {
    std::optional<Instruction> instruction;
    uint32_t masks = 0;
    bool retiring = false;
};

bool issue_step(const Streams &streams, Wave &w, uint64_t limit, Result &result, Pending &pending) {
    if (result.steps == limit) {
        if (!streams.code.empty()) w.event.instruction = streams.program.code[w.pc];
        else fail(GEMU_STEP_LIMIT, "group=%u wave=%u pc=%zu step limit reached",
                  w.event.group, w.event.wave, w.pc);
        w.fault("step limit reached", GEMU_STEP_LIMIT);
    }
    w.event.pc = uint32_t(w.pc);
    Instruction i;
    if (pending.instruction) {
        i = *pending.instruction;
        pending.instruction.reset();
    } else {
        try {
            i = streams.fetch(w.pc, w.event.instruction);
        } catch (const Fault &f) {
            fail(f.status, "group=%u wave=%u pc=%zu fetch: %s",
                 w.event.group, w.event.wave, w.pc, f.message);
        }
        if (w.observer.emit || w.model) {
            auto lanes = [&](const Slot &s) {
                return s.op == Op::nop ? 0u : w.active & w.predicate(s.predicate);
            };
            pending.masks = lanes(i.add) | (lanes(i.mul) << 16);
        }
        if (w.model) {
            w.model->prepare(w.event.wave, i, pending.masks, w.ending == 1);
            if (!w.model->due()) {
                pending.instruction = i;
                return false;
            }
        }
    }
    if (w.model) w.model->issue(w.event.wave, i, pending.masks);
    if (w.observer.emit) w.report(GEMU_INSTRUCTION, UINT32_MAX, 0, pending.masks);
    if (w.trace)
        *w.trace << "group=" << w.event.group << " wave=" << w.event.wave << " u=" << w.uniform
                 << " A=0x" << std::hex << w.a << std::dec << ' ' << location(w.pc, w.event.instruction)
                 << " " << describe(i) << '\n';
    try {
        // TSY blocks at the associated switch boundary. The remaining
        // delay slots in the supported sequence can only do ALU work.
        if (w.syncing && (i.ldtmu || i.ldunifa || i.thrsw ||
            (i.add.magic && i.add.dest != 6) || (i.mul.magic && i.mul.dest != 6)))
            reject("peripheral operation in barrier delay slot");
        if (i.branch) {
            if (w.delay || w.ending || w.switch_delay) reject("branch in delay slot");
            bool taken = w.taken(i.condition);
            auto dest = int64_t(w.pc) + 4 + (taken ? i.offset / 8 : 0);
            if (dest < 0 || uint64_t(dest) >= streams.instructions()) reject("branch target out of range");
            w.target = size_t(dest);
            if (i.uniform_branch) {
                const int32_t bytes = signed_word(w.pop(streams));
                if (taken) {
                    const auto index = int64_t(w.uniform) + bytes / 4;
                    if (bytes % 4 || index < 0 || uint64_t(index) > streams.uniforms())
                        reject("invalid relative uniform target");
                    w.uniform = size_t(index);
                }
            }
            w.delay = 4; // this instruction and three delay slots
        } else {
            if (w.delay && (i.ldunif || i.ldunifa ||
                (i.add.magic && (i.add.dest == 9 || i.add.dest == 13)) ||
                (i.mul.magic && (i.mul.dest == 9 || i.mul.dest == 13))))
                reject("uniform operation in branch delay slot");
            if (i.thrsw) {
                if (w.ending || w.delay) reject("THRSW in end or branch delay slot");
                if (w.switch_delay == 1 || (w.switch_delay && w.last_switch))
                    reject("illegal consecutive THRSW sequence");
                if (streams.program.single_segment || w.last_switch) {
                    w.ending = 3;
                } else if (w.switch_delay == 2) {
                    w.last_switch = true;
                } else w.switch_delay = 3;
            }
            issue(streams, w, i);
        }
    } catch (const Fault &f) {
        w.fault(f.message, f.status);
    } catch (const std::runtime_error &e) {
        w.fault(e.what());
    }
    return !w.deferred;
}

bool step(const Streams &streams, Wave &w, uint64_t limit, Result &result, Pending &pending) {
    auto &memory = streams.memory;
    auto end = [&] {
        w.drain(memory);
        w.done = true;
        result.last_rf = w.rf;
        ++result.waves;
        pending.retiring = false;
    };
    if (pending.retiring) { end(); return true; }
    // RMW effects occur together at the end of the modeled packet. Never
    // re-execute its ALUs, read the configuration twice or issue past it.
    if (w.deferred) {
        try {
            atomic(w, memory, w.deferred->address, w.deferred->op);
        } catch (const Fault &f) {
            w.fault(f.message, f.status);
        }
        w.deferred.reset();
    } else if (!issue_step(streams, w, limit, result, pending)) return false;
    if (w.switch_delay && --w.switch_delay == 0) {
        w.rtop.fill(0);
        if (w.model) w.model->clear_rtop(w.event.wave);
    }
    ++result.steps;
    if (w.ending && --w.ending == 0) {
        if (!w.data.empty() || !w.reads.empty()) w.fault("unconsumed TMU data at thread end");
        if (w.model && !w.stores.empty()) {
            w.model->end_store(w.event.wave);
            if (!w.model->due()) {
                pending.retiring = true;
                return false;
            }
        }
        end();
        return true;
    }
    const auto next = w.delay && --w.delay == 0 ? w.target : w.pc + 1;
    if (next >= streams.instructions()) w.fault("missing thread end or delay slot");
    w.pc = next;
    if (w.waiting()) {
        w.event.pc = uint32_t(w.barrier_pc);
        w.event.instruction = w.barrier_word;
        w.report(GEMU_BARRIER_WAIT, UINT32_MAX, 0, w.round);
    }
    return true;
}

struct Group {
    std::vector<Wave> waves;
    Pending pending;
    Timeline *model = nullptr;
    unsigned cursor = 0, issued = 0;

    void begin(const Program &p, uint32_t group, Observer observer, std::ostream *trace);
    bool advance(const Streams &streams, uint64_t limit, Result &result, uint64_t &budget);
};

void Group::begin(const Program &p, uint32_t group, Observer observer, std::ostream *trace) {
    const uint32_t x = group % p.groups, y = group / p.groups % p.groups_y;
    const uint32_t z = group / p.groups / p.groups_y;
    const auto shift = 32 - std::bit_width(std::max(64u, p.local_size) - 1);
    const auto count = (p.local_size + 15) / 16;
    waves.clear();
    waves.resize(count);
    if (model) model->group(p);
    for (uint32_t index = 0; index < count; ++index) {
        auto &w = waves[index];
        w.model = model;
        w.observer = observer;
        w.trace = trace;
        w.event.group = group;
        w.event.wave = index;
        const auto first = index * 16;
        w.active = (1u << std::min(16u, p.local_size - first)) - 1;
        w.rf[3].fill(x | (y << 16));
        // One resident group uses shared slot zero. The compiled kernel
        // converts LocalInvocationIndex to x/y/z in X-major order.
        for (uint32_t l = 0; l < 16; ++l) w.rf[2][l] = ((first + l) << shift) | z;
    }
}

// A host slice may stop inside a wave's quantum, even in a delay slot.
// Keep the issue order independent of the caller's budget.
bool Group::advance(const Streams &streams, uint64_t limit, Result &result, uint64_t &budget) {
    const auto &p = streams.program;
    const auto count = unsigned(waves.size());
    const unsigned quantum = p.reverse ? 64u : 8u;
    for (;;) {
        while (cursor < count) {
            auto &w = waves[p.reverse ? count - 1 - cursor : cursor];
            while (issued < quantum && !w.done && !w.waiting()) {
                if (!budget || (model && !model->due())) return false;
                if (!step(streams, w, limit, result, pending)) return false;
                --budget;
                ++issued;
            }
            issued = 0;
            ++cursor;
        }
        cursor = 0;
        unsigned done = 0, waiting = 0;
        Wave *first = nullptr;
        for (auto &w : waves) {
            if (w.done) ++done;
            if (!w.waiting()) continue;
            ++waiting;
            if (!first) first = &w;
            if (w.barrier_pc != first->barrier_pc)
                fail(GEMU_INVALID_INSTRUCTION,
                     "group=%u wave=%u pc=%zu barrier round=%u differs from wave=%u pc=%zu",
                     w.event.group, w.event.wave, w.barrier_pc, w.round,
                     first->event.wave, first->barrier_pc);
        }
        if (done == count) {
            if (model) model->synchronize(false);
            return true;
        }
        if (waiting == count) {
            if (model) model->synchronize(true);
            for (auto &w : waves) {
                w.report(GEMU_BARRIER_RELEASE, UINT32_MAX, 0, w.round);
                ++w.round;
                w.syncing = false;
            }
        } else if (first && done) {
            fail(GEMU_INVALID_INSTRUCTION,
                 "group=%u wave=%u pc=%zu barrier round=%u no progress: waiting=%u/%u ended=%u",
                 first->event.group, first->event.wave, first->barrier_pc, first->round,
                 waiting, count, done);
        }
    }
}

class GuestCsd final : public CsdRunner {
    Program program;
    Streams streams;
    uint64_t limit;
    Result &result;
    Group group;
    uint32_t next = 0;

public:
    GuestCsd(const uint32_t cfg[8], WordMemory &memory, uint64_t max_steps, Result &out,
             Timeline *model)
        : program(decode_csd(cfg)), streams{program, memory, {}, cfg[5] & ~7u, cfg[6]},
          limit(max_steps), result(out) { group.model = model; }

    bool advance(uint64_t budget) override {
        const auto total = program.groups * program.groups_y * program.groups_z;
        while (next < total) {
            if (!budget) return false;
            if (group.waves.empty()) group.begin(program, next, {}, nullptr);
            if (!group.advance(streams, limit, result, budget)) return false;
            group.waves.clear();
            ++next;
        }
        return !group.model || group.model->due();
    }
};
} // namespace

std::unique_ptr<CsdRunner> start_csd(const uint32_t cfg[8], WordMemory &memory,
                                     uint64_t limit, Result &result, Timeline *model) {
    return std::make_unique<GuestCsd>(cfg, memory, limit, result, model);
}

void execute(const Program &p, AddressSpace &memory, uint64_t limit, Result &result,
             Observer observer, std::ostream *trace, Timeline *model) {
    if (p.code.empty() || p.code.size() > 65536 || !p.groups || p.groups > 65535 ||
        !p.groups_y || p.groups_y > 65535 || !p.groups_z || p.groups_z > 65535 ||
        !p.local_size || p.local_size > 256 || !limit ||
        uint64_t(p.groups) * p.groups_y * p.groups_z * ((p.local_size + 15) / 16) > UINT32_MAX)
        reject("invalid V3D code length, dispatch shape or step budget");
    std::vector<Instruction> code;
    code.reserve(p.code.size());
    for (auto word : p.code) code.push_back(decode(word, code.size()));

    if (bool(p.shared_base) != bool(p.shared_bytes) || (p.shared_base | p.shared_bytes) % 4 ||
        p.shared_bytes > 65536 || uint64_t(p.shared_base) + p.shared_bytes > (1ull << 32))
        reject("invalid workgroup shared memory window");
    std::vector<uint32_t> shared(p.shared_bytes / 4);
    if (!shared.empty()) memory.map(p.shared_base, shared.data(), p.shared_bytes);
    const auto total = p.groups * p.groups_y * p.groups_z;
    for (uint32_t g = 0; g < total; ++g) {
        std::fill(shared.begin(), shared.end(), 0);
        Group group;
        group.model = model;
        group.begin(p, p.reverse ? total - 1 - g : g, observer, trace);
        uint64_t budget = UINT64_MAX;
        try {
            group.advance({p, memory, code}, limit, result, budget);
        } catch (...) {
            // Only host mappings have the P1 partial-progress contract.
            // Never retry a failed DMA or drain canceled guest stores.
            for (auto &w : group.waves) w.drain(memory);
            throw;
        }
    }
    if (!shared.empty()) memory.release(p.shared_base);
}

Result run(const Program &p, std::span<const Buffer> buffers, uint64_t limit, std::ostream *trace) {
    return run_observed(p, buffers, limit, trace, nullptr, nullptr);
}

static Result run_impl(const Program &p, std::span<const Buffer> buffers, uint64_t limit,
                       std::ostream *trace, gemu_observer observe, void *user, Timeline *model) {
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
        execute(p, memory, limit, result, {observe, user}, trace, model);
    } catch (const Fault &f) {
        reject(f.message);
    }
    return result;
}

Result run_observed(const Program &p, std::span<const Buffer> buffers, uint64_t limit,
                    std::ostream *trace, gemu_observer observe, void *user) {
    return run_impl(p, buffers, limit, trace, observe, user, nullptr);
}

Result Timing::run(const Program &p, std::span<const Buffer> buffers, uint64_t limit,
                   std::ostream *trace, gemu_observer observe, void *user) {
    model->begin();
    try {
        return run_impl(p, buffers, limit, trace, observe, user, model.get());
    } catch (...) {
        reset();
        throw;
    }
}

} // namespace gpuemu::v3d
