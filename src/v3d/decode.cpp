#include "decode.hpp"

#include <bit>
#include <iomanip>
#include <sstream>

namespace gpuemu::v3d {
namespace {

uint32_t small(unsigned index) {
    if (index < 16) return index;
    if (index < 32) return index - 32u;
    if (index < 48) return (index + 87u) << 23;
    reject("reserved small immediate " + std::to_string(index));
}

void set_flags(Instruction &i, unsigned f) {
    if (f == 16) reject("reserved flag encoding 16");
    if (f < 16) i.add.flags = f;
    else if (f < 32) i.mul.flags = f & 15;
    else if (f < 64) {
        Slot &conditional = f < 48 ? i.add : i.mul;
        Slot &writer = f < 48 ? i.mul : i.add;
        conditional.predicate = ((f >> 2) & 3) + 1;
        writer.flags = f & 3;
    } else {
        i.mul.predicate = ((f >> 4) & 3) + 1;
        if ((f & 15) < 4) i.add.predicate = (f & 3) + 1;
        else i.add.flags = f & 15;
    }
}

Op floating(Slot &s, unsigned code, Op op) {
    if ((code & 0x30) != 0) reject("packed floating output");
    const unsigned a = (code >> 2) & 3, b = code & 3;
    s.x.unpack = Unpack(a);
    s.y.unpack = Unpack(b);
    return op;
}

Op decode_add(Slot &s, unsigned code) {
    const auto b = s.y.value;
    if (code < 48 || (code >= 128 && code < 176)) {
        const auto left = (s.x.immediate ? 256u : 0u) + (code & 12) * 16 + s.x.value;
        const auto right = (s.y.immediate ? 256u : 0u) + (code & 3) * 64 + b;
        const auto op = code < 48 ? (left > right ? Op::faddnf : Op::fadd)
                                   : (left > right ? Op::fmax : Op::fmin);
        return floating(s, code, op);
    }
    if (code >= 64 && code < 112) return floating(s, code, Op::fsub);
    if (code >= 192 && code < 208) return floating(s, code, Op::fcmp);
    switch (code) {
    case 56: return Op::add;
    case 60: return Op::sub;
    case 120: return Op::min;
    case 121: return Op::max;
    case 122: return Op::umin;
    case 123: return Op::umax;
    case 124: return Op::shl;
    case 125: return Op::shr;
    case 126: return Op::asr;
    case 127: return Op::ror;
    case 181: return Op::bit_and;
    case 182: return Op::bit_or;
    case 183: return Op::bit_xor;
    case 186:
        if (b == 0) return Op::bit_not;
        if (b == 1) return Op::neg;
        if (b == 5) return Op::clz;
        break;
    case 187:
        if (b == 0) return Op::nop;
        if (b == 2) return Op::eidx;
        if (b == 14) return Op::barrierid;
        if (b == 15) return Op::tmuwt;
        break;
    case 188:
        if (b == 32) return Op::recip;
        if (b == 33) return Op::rsqrt;
        if (b == 34) return Op::exp;
        if (b == 35) return Op::log;
        break;
    case 245:
        if (b == 23) return Op::ftoiz;
        if (b == 39) return Op::ftouz;
        break;
    case 246:
        if (b == 32) return Op::itof;
        if (b == 36) return Op::utof;
        break;
    case 249:
        if (b == 3) return Op::mov;
        break;
    }
    reject("unsupported ADD opcode=" + std::to_string(code) + " B=" + std::to_string(b));
}

Op decode_mul(Slot &s, unsigned code) {
    if (code >= 16) return floating(s, code - 16, Op::fmul);
    switch (code) {
    case 1: return Op::add;
    case 2: return Op::sub;
    case 3: return Op::umul24;
    case 9: return Op::smul24;
    case 10: return Op::multop;
    case 14:
        if (s.y.value == 63) return Op::nop;
        if (s.y.value == 3) return Op::mov;
        break;
    }
    reject("unsupported MUL opcode=" + std::to_string(code) + " D=" + std::to_string(s.y.value));
}

} // namespace

unsigned sources(Op op) {
    switch (op) {
    case Op::nop: case Op::eidx: case Op::barrierid: case Op::tmuwt: return 0;
    case Op::mov: case Op::neg: case Op::clz: case Op::bit_not:
    case Op::itof: case Op::utof: case Op::ftoiz: case Op::ftouz:
    case Op::recip: case Op::rsqrt: case Op::exp: case Op::log: return 1;
    default: return 2;
    }
}

namespace {
std::string destination(const Slot &s) {
    if (!s.magic) return "rf" + std::to_string(s.dest);
    switch (static_cast<Target>(s.dest)) {
    case Target::discard: return "-";
    case Target::unifa: return "unifa";
    case Target::tmud: return "tmud";
    case Target::tmua: return "tmua";
    case Target::tmuau: return "tmuau";
    case Target::syncb: return "syncb";
    }
    reject("unsupported magic destination " + std::to_string(s.dest));
}

void validate(Slot &s) {
    if (s.x.immediate && sources(s.op) < 1) reject("immediate on unused first source");
    if (s.y.immediate && sources(s.op) < 2) reject("immediate on unused second source");
    if (s.x.immediate) s.x.value = small(s.x.value);
    if (s.y.immediate) s.y.value = small(s.y.value);
    if (s.magic) (void)destination(s);
    const bool sync = s.magic && s.dest == unsigned(Target::syncb);
    if (sync != (s.op == Op::barrierid) || (sync && (s.flags || s.predicate)))
        reject("expected unconditional BARRIERID to SYNCB");
    if ((s.op == Op::nop || s.op == Op::multop || s.op == Op::tmuwt) &&
        s.magic && s.dest != 6)
        reject("unexpected magic write on destinationless operation");
    if (s.op == Op::nop && (s.flags || s.predicate)) reject("conditional or flag-setting NOP");
    if ((s.op == Op::tmuwt || s.op == Op::multop) && (s.flags || s.predicate))
        reject("predicated or flag-setting TMUWT/MULTOP");
    if (s.op == Op::fcmp && (!s.magic || s.dest != 6))
        reject("only flag-producing FCMP is supported");
    if ((s.flags == 3 || s.flags >= 12) && s.op != Op::min && s.op != Op::sub &&
        s.op != Op::add && s.op != Op::fcmp)
        reject("unsupported carry source");
}

Instruction unpack(uint64_t word) {
    auto field = [word](unsigned shift, unsigned mask = 63) {
        return unsigned(word >> shift) & mask;
    };
    Instruction i;
    const auto mul = field(58), sig = field(53, 31), f = field(46, 127);
    if (!mul) {
        if ((sig & 24) != 16) reject("invalid instruction class");
        i.branch = true;
        i.msf_pixel = field(21, 3) == 1;
        i.condition = field(32, 7);
        i.uniform_branch = field(14, 1) != 0;
        if (i.condition == 1 || field(21, 3) > 1) reject("unsupported branch condition or MSFIGN");
        if (field(12, 3) != 1 || field(15, 7) != unsigned(i.uniform_branch))
            reject("only relative branch and relative uniform targets are supported");
        if (word & 0x009c0fffull) reject("reserved or register branch fields");
        i.offset = std::bit_cast<int32_t>((field(24, 255) << 24) | (field(35, 0x1fffff) << 3));
        return i;
    }

    i.add.dest = field(32);
    i.mul.dest = field(38);
    i.add.magic = field(44, 1) != 0;
    i.mul.magic = field(45, 1) != 0;
    i.add.x = {field(6), sig == 14};
    i.add.y = {field(0), sig == 15};
    i.mul.x = {field(18), sig == 30};
    i.mul.y = {field(12), sig == 31};
    switch (sig) {
    case 0: case 1: case 2: case 3: case 4: case 5: case 6: case 7:
        i.thrsw = sig & 1;
        i.ldunif = sig & 2;
        i.ldtmu = sig & 4;
        break;
    case 12: case 13: i.ldunif = true; i.thrsw = sig == 13; break;
    case 14: case 15: case 30: case 31: break;
    case 24: case 25: i.ldunifa = true; break;
    default: reject("unsupported signal " + std::to_string(sig));
    }
    i.uniform_rf = sig == 12 || sig == 13 || sig == 25;
    if (i.ldtmu || i.uniform_rf) {
        if (f >= 64) reject("magic signal destination");
        i.signal_dest = f;
    } else {
        set_flags(i, f);
    }
    i.add.op = decode_add(i.add, field(24, 255));
    i.mul.op = decode_mul(i.mul, mul);
    validate(i.add);
    validate(i.mul);
    auto writes = [](const Slot &s) {
        return s.op != Op::nop && s.op != Op::tmuwt && s.op != Op::multop &&
               !(s.magic && s.dest == 6);
    };
    if (writes(i.add) && writes(i.mul)) {
        if (i.add.magic && i.mul.magic) reject("two simultaneous peripheral writes");
        if (!i.add.magic && !i.mul.magic && i.add.dest == i.mul.dest)
            reject("overlapping ADD and MUL register writes");
    }
    for (const auto *slot : {&i.add, &i.mul}) {
        if (!writes(*slot) || slot->magic) continue;
        if ((i.ldtmu && slot->dest == i.signal_dest) ||
            ((i.ldunif || i.ldunifa) && slot->dest == (i.ldtmu ? 0 : i.signal_dest)))
            reject("overlapping ALU and signal register writes");
    }
    if (i.ldtmu && i.ldunif && !i.signal_dest) reject("two signal writes to rf0");
    return i;
}

std::string describe_slot(const Slot &s) {
    static constexpr const char *ops[] = {
        "nop","mov","add","sub","min","max","umin","umax","shl","shr","asr","ror",
        "and","or","xor","not","neg","clz","eidx","barrierid","tmuwt",
        "fadd","faddnf","fsub","fmin","fmax","fcmp","fmul","recip","rsqrt","exp","log",
        "multop","umul24","smul24","itof","utof","ftoiz","ftouz"
    };
    static constexpr const char *preds[] = {"", ".ifa", ".ifb", ".ifna", ".ifnb"};
    static constexpr const char *flags[] = {"", ".pushz", ".pushn", ".pushc", ".andz", ".andnz",
        ".nornz", ".norz", ".andn", ".andnn", ".nornn", ".norn", ".andc", ".andnc", ".nornc", ".norc"};
    std::ostringstream os;
    os << ops[unsigned(s.op)] << preds[s.predicate] << flags[s.flags];
    if (s.op == Op::nop) return os.str();
    os << ' ' << destination(s);
    auto operand = [&](Source src) {
        if (src.immediate) os << ", 0x" << std::hex << src.value << std::dec;
        else os << ", rf" << src.value;
        static constexpr const char *suffix[] = {".abs", "", ".l", ".h"};
        os << suffix[unsigned(src.unpack)];
    };
    if (sources(s.op)) operand(s.x);
    if (sources(s.op) == 2) operand(s.y);
    return os.str();
}

} // namespace

std::string location(size_t pc, uint64_t word) {
    std::ostringstream out;
    out << "pc=" << pc << " word=0x" << std::hex << std::setw(16) << std::setfill('0') << word;
    return out.str();
}

Instruction decode(uint64_t word, size_t pc) {
    try {
        return unpack(word);
    } catch (const std::runtime_error &e) {
        reject(location(pc, word) + ": " + e.what());
    }
}

std::string describe(const Instruction &i) {
    if (i.branch) {
        static constexpr const char *conds[] = {"", "?", ".a0", ".na0", ".alla", ".anyna", ".anya", ".allna"};
        return std::string(i.uniform_branch ? "bu" : "b") + conds[i.condition] +
               (i.msf_pixel ? "p " : " ") +
               std::to_string(i.offset) + (i.uniform_branch ? ", relative uniform" : "");
    }
    std::string text = describe_slot(i.add) + " ; " + describe_slot(i.mul);
    if (i.thrsw) text += " ; thrsw";
    if (i.ldtmu) text += " ; ldtmu.rf" + std::to_string(i.signal_dest);
    if (i.ldunif || i.ldunifa) {
        text += i.ldunif ? " ; ldunif" : " ; ldunifa";
        if (i.uniform_rf) text += "rf.rf" + std::to_string(i.signal_dest);
    }
    return text;
}

std::string disassemble(uint64_t word, size_t pc) {
    return location(pc, word) + " " + describe(decode(word, pc));
}

} // namespace gpuemu::v3d
