#include "internal.hpp"

#include <algorithm>
#include <bit>
#include <charconv>
#include <cmath>
#include <map>
#include <set>

namespace gemu::compute::detail {
namespace {

using Text = std::string_view;
using Index = uint32_t;
constexpr Index none = UINT32_MAX;

enum class Source { reg, literal, thread, block, local, groups, lane };
struct Operand {
    Source source = Source::literal;
    uint64_t value = 0;
};

enum class Op {
    move, sign_extend, param, load, store, add, sub, mul, mad, wide, signed_wide,
    fadd, fsub, fmul, fma, bit_and, bit_or, bit_xor, bit_not, shl, shr, sar,
    min, max, divide, rem, compare, select, jump, finish
};
struct Instruction {
    Text name;
    Op op{};
    Index dst = none, guard = none;
    bool negate = false;
    unsigned bits = 32;
    Operand x, y, z;
    std::array<Index, 4> components{};
    unsigned words = 1;
    int32_t offset = 0;
    Text label{}, comparison{};
    bool is_signed = false;
};
struct Parameter { unsigned bits, alignment; };
struct Kernel {
    std::vector<Instruction> code;
    std::vector<Parameter> params;
    uint32_t registers{}, local{}, maximum = 1024;
};

bool letter(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || c == '$';
}
bool digit(char c) { return c >= '0' && c <= '9'; }
bool one_of(Text s, std::initializer_list<Text> options) {
    return std::find(options.begin(), options.end(), s) != options.end();
}

struct Scanner {
    Text input, token{};
    size_t line = 1;
    [[noreturn]] void error(const std::string &message) const {
        reject("PTX line " + std::to_string(line) + ": " + message +
               (token.empty() ? " at end of file" : " near '" + std::string(token) + "'"));
    }
    void next() {
        while (!input.empty()) {
            char c = input.front();
            if (input.starts_with("//")) {
                input.remove_prefix(std::min(input.size(), input.find('\n')));
            } else if (input.starts_with("/*")) {
                auto end = input.find("*/", 2);
                if (end == Text::npos) error("unterminated comment");
                line += size_t(std::count(input.begin(), input.begin() + ptrdiff_t(end), '\n'));
                input.remove_prefix(end + 2);
            } else if (c == '\n' || c == ' ' || c == '\t' || c == '\r') {
                if (c == '\n') ++line;
                input.remove_prefix(1);
            } else break;
        }
        size_t n = 0;
        while (n < input.size()) {
            char c = input[n];
            if (!letter(c) && !digit(c) && c != '.' && c != '%') break;
            ++n;
        }
        if (n > 255) error("token too long");
        token = input.substr(0, n ? n : 1);
        input.remove_prefix(token.size());
    }
    Text take() {
        if (token.empty()) error("unexpected end");
        auto s = token;
        next();
        return s;
    }
    bool accept(Text s) {
        if (token != s) return false;
        next();
        return true;
    }
    void need(Text s) {
        if (!accept(s)) error("expected " + std::string(s));
    }
    Text identifier() {
        if (token.empty() || !(letter(token.front()) || token.front() == '%') ||
            token.find_first_of(".%", 1) != Text::npos) error("expected identifier");
        return take();
    }
    uint64_t integer(uint64_t bound, bool allow_bits = false) {
        Text s = token;
        int base = 10;
        if (s.starts_with("0x") || s.starts_with("0X") ||
            (allow_bits && s.size() == 10 && (s.starts_with("0f") || s.starts_with("0F")))) {
            s.remove_prefix(2);
            base = 16;
        } else if (s.size() > 1 && s[0] == '0') {
            base = 8;
        }
        uint64_t n{};
        if (s.empty()) error("missing integer");
        auto r = std::from_chars(s.data(), s.data() + s.size(), n, base);
        if (r.ec != std::errc{} || r.ptr != s.data() + s.size() || n > bound)
            error("invalid integer");
        next();
        return n;
    }
    unsigned width() {
        if (one_of(token, {".s32", ".u32", ".f32", ".b32"})) { next(); return 32; }
        if (one_of(token, {".s64", ".u64", ".b64"})) { next(); return 64; }
        if (accept(".pred")) return 1;
        error("unsupported type");
    }
};

struct Binding { Index index; unsigned bits; };
using Bindings = std::map<std::string, Binding, std::less<>>;

struct Parser : Scanner {
    Bindings regs, params;
    std::map<Text, Index> labels;
    Kernel k;

    Index reg(unsigned bits) {
        auto it = regs.find(token);
        if (it == regs.end() || it->second.bits != bits) error("undeclared register or width mismatch");
        next();
        return it->second.index;
    }

    Operand source(unsigned bits) {
        if (bits == 32) {
            if (accept("%tid.x")) return {Source::thread};
            if (accept("%ctaid.x")) return {Source::block};
            if (accept("%ntid.x")) return {Source::local};
            if (accept("%nctaid.x")) return {Source::groups};
            if (accept("%laneid")) return {Source::lane};
        }
        if (bits != 1 && !token.empty() && (digit(token.front()) || token == "-")) {
            const bool neg = accept("-");
            auto n = integer(bits == 64 ? UINT64_MAX : UINT32_MAX, bits == 32);
            if (neg) n = 0 - n;
            return {Source::literal, bits == 32 ? uint32_t(n) : n};
        }
        return {Source::reg, reg(bits)};
    }

    void address(Instruction &i) {
        need("[");
        i.x = {Source::reg, reg(64)};
        const bool plus = accept("+");
        const bool neg = accept("-");
        if (neg || plus) {
            auto offset = int32_t(integer(INT32_MAX));
            i.offset = neg ? -offset : offset;
        }
        need("]");
    }

    void decode(Instruction &i) {
        const Text name = i.name;
        if (name == "ret" || name == "exit") { i.op = Op::finish; return; }
        if (name == "bra" || (name == "bra.uni" && i.guard == none)) { i.op = Op::jump; i.label = identifier(); return; }
        const auto split = name.rfind('.');
        if (split == Text::npos) error("unsupported opcode " + std::string(name));
        auto op = name.substr(0, split), type = name.substr(split + 1);
        bool integer32 = one_of(type, {"u32", "s32"});
        bool integer64 = one_of(type, {"u64", "s64"});
        bool bit = one_of(type, {"b32", "b64"});
        if (!integer32 && !integer64 && !bit && type != "f32")
            error("unsupported type in " + std::string(name));
        i.bits = integer64 || type == "b64" ? 64 : 32;
        i.is_signed = type == "s32" || type == "s64";
        if (op == "ld.param") {
            i.op = Op::param;
            i.dst = reg(i.bits);
            need(","); need("[");
            auto it = params.find(token);
            if (it == params.end() || it->second.bits != i.bits) error("unknown parameter or width mismatch");
            i.x.value = it->second.index;
            next(); need("]");
            return;
        }
        if (i.bits == 32 && one_of(op, {"ld.global.v2", "st.global.v2",
                                        "ld.global.v4", "st.global.v4"})) {
            const bool load = op.starts_with("ld.");
            i.op = load ? Op::load : Op::store;
            i.words = op.ends_with("v4") ? 4 : 2;
            if (!load) { address(i); need(","); }
            need("{");
            for (unsigned n = 0; n < i.words; ++n) {
                if (n) need(",");
                i.components[n] = reg(32);
                for (unsigned j = 0; load && j < n; ++j)
                    if (i.components[n] == i.components[j]) error("duplicate vector destination");
            }
            need("}");
            if (load) { need(","); address(i); }
            return;
        }
        if (op == "ld.global" && i.bits == 32) {
            i.op = Op::load;
            i.dst = reg(32);
            need(","); address(i);
            return;
        }
        if (op == "st.global" && i.bits == 32) {
            i.op = Op::store;
            address(i); need(",");
            i.y = source(32);
            return;
        }
        unsigned count = 2, dst = i.bits, x = i.bits;
        if (op == "mov" || name == "cvta.to.global.u64" || name == "cvta.global.u64") {
            i.op = Op::move; count = 1;
        } else if (one_of(name, {"cvt.u64.u32", "cvt.s64.u32", "cvt.s64.s32", "cvt.u64.s32",
                                  "cvt.u32.u64", "cvt.s32.s64"})) {
            i.op = type == "s32" ? Op::sign_extend : Op::move;
            dst = i.bits = x == 32 ? 64 : 32;
            count = 1;
        } else if (op.starts_with("setp.")) {
            i.comparison = op.substr(5);
            if (!one_of(i.comparison, {"eq","ne"}) &&
                (!(integer32 || integer64) || !one_of(i.comparison, {"ge","gt","le","lt"})))
                error("unsupported comparison");
            if (type == "f32") error("unsupported float comparison");
            i.op = Op::compare; dst = 1;
        } else if (op == "selp") { i.op = Op::select; count = 3; }
        else if (op == "mul.wide" && integer32) {
            i.op = i.is_signed ? Op::signed_wide : Op::wide; dst = i.bits = 64;
        } else if (op == "mad.lo" && (integer32 || integer64)) { i.op = Op::mad; count = 3; }
        else if (op == "add" && (integer32 || integer64)) i.op = Op::add;
        else if (op == "sub" && (integer32 || integer64)) i.op = Op::sub;
        else if (op == "min" && (integer32 || integer64)) i.op = Op::min;
        else if (op == "max" && (integer32 || integer64)) i.op = Op::max;
        else if (op == "div" && (integer32 || integer64)) i.op = Op::divide;
        else if (op == "rem" && (integer32 || integer64)) i.op = Op::rem;
        else if (op == "mul.lo" && (integer32 || integer64)) i.op = Op::mul;
        else if (op == "and" && bit) i.op = Op::bit_and;
        else if (op == "or" && bit) i.op = Op::bit_or;
        else if (op == "xor" && bit) i.op = Op::bit_xor;
        else if (op == "not" && bit) { i.op = Op::bit_not; count = 1; }
        else if (op == "shl" && bit) i.op = Op::shl;
        else if (op == "shr" && (bit || integer32 || integer64)) i.op = i.is_signed ? Op::sar : Op::shr;
        else if (one_of(name, {"add.f32", "add.rn.f32"})) i.op = Op::fadd;
        else if (one_of(name, {"sub.f32", "sub.rn.f32"})) i.op = Op::fsub;
        else if (one_of(name, {"mul.f32", "mul.rn.f32"})) i.op = Op::fmul;
        else if (name == "fma.rn.f32") { i.op = Op::fma; count = 3; }
        else error("unsupported opcode " + std::string(name));
        i.dst = reg(dst);
        need(","); i.x = source(x);
        if (count >= 2) {
            need(",");
            i.y = source(op == "shl" || op == "shr" ? 32 : x);
        }
        if (count == 3) { need(","); i.z = source(i.op == Op::select ? 1 : x); }
    }

    void parameters() {
        need("(");
        if (!accept(")")) {
            do {
                need(".param");
                const unsigned bits = width();
                if (bits == 1 || params.size() == 256) error("invalid kernel parameter");
                unsigned alignment = 1;
                if (accept(".ptr")) {
                    if (bits != 64) error("expected 64-bit pointer");
                    accept(".global");
                    if (accept(".align")) {
                        alignment = unsigned(integer(256));
                        if (!std::has_single_bit(alignment)) error("invalid pointer alignment");
                    }
                }
                auto id = identifier();
                if (!params.emplace(id, Binding{Index(params.size()), bits}).second)
                    error("duplicate parameter");
                k.params.push_back({bits, alignment});
            } while (accept(","));
            need(")");
        }
        if (token == ".reqntid" || token == ".maxntid") {
            bool fixed = take() == ".reqntid";
            auto n = uint32_t(integer(1024));
            if (!n) error("invalid CTA size");
            if (accept(",")) {
                need("1");
                if (accept(",")) need("1");
            }
            if (fixed) k.local = n;
            k.maximum = n;
        }
    }

    void registers() {
        unsigned bits = width();
        do {
            auto name = identifier();
            bool bank = accept("<");
            auto count = bank ? uint32_t(integer(512)) : 1u;
            if (bank) need(">");
            if (!count || k.registers + count > 512) error("invalid register count");
            for (uint32_t j = 0; j < count; ++j) {
                std::string id(name);
                if (bank) id += std::to_string(j);
                if (id == "%laneid" || params.contains(id) ||
                    !regs.emplace(id, Binding{k.registers++, bits}).second)
                    error("duplicate or reserved register");
            }
        } while (accept(","));
        need(";");
    }

    void body() {
        need("{");
        while (accept(".reg")) registers();
        while (!accept("}")) {
            if (accept(".pragma")) {
                need("\""); need("nounroll"); need("\""); need(";");
                continue;
            }
            Instruction i;
            if (accept("@")) {
                i.negate = accept("!");
                i.guard = reg(1);
            }
            i.name = take();
            if (i.guard == none && accept(":")) {
                if (!letter(i.name.front()) || !labels.emplace(i.name, Index(k.code.size())).second)
                    error("invalid or duplicate label");
                continue;
            }
            if (k.code.size() == 65536) error("too many instructions");
            decode(i);
            need(";");
            k.code.push_back(i);
        }
        if (k.code.empty()) error("empty entry");
        for (auto &i : k.code) if (i.op == Op::jump) {
            auto it = labels.find(i.label);
            if (it == labels.end() || it->second >= k.code.size()) error("invalid branch target");
            i.dst = it->second;
        }
        const auto &last = k.code.back();
        if (last.guard != none || (last.op != Op::finish && last.op != Op::jump))
            error("entry can fall through");
    }

    Kernel parse(Text text, Text entry) {
        if (text.find('\0') != Text::npos)
            reject("invalid PTX text");
        input = text;
        next();
        need(".version");
        if (token.size() != 3 || token[1] != '.' || !digit(token[2]) ||
            (token[0] != '7' && token[0] != '8') || token[2] > '8') error("unsupported PTX version");
        auto version = take();
        need(".target");
        if (!one_of(token, {"sm_70","sm_72","sm_75","sm_80","sm_86","sm_87","sm_89","sm_90"}) ||
            (token >= "sm_89" && version < "7.8") || (token == "sm_87" && version < "7.4") ||
            (token == "sm_86" && version < "7.1")) error("unsupported PTX target");
        next();
        need(".address_size"); need("64");
        std::set<Text> entries;
        Kernel selected;
        while (!token.empty()) {
            accept(".visible"); need(".entry");
            auto name = identifier();
            if (entries.size() == 1024 || !entries.insert(name).second) error("too many or duplicate entries");
            k = {}; regs.clear(); params.clear(); labels.clear();
            parameters();
            body();
            if (name == entry) selected = std::move(k);
        }
        if (selected.code.empty()) reject("unknown PTX entry: " + std::string(entry));
        return selected;
    }
};

int64_t as_signed(uint64_t n, unsigned bits) {
    return bits == 32 ? int32_t(n) : int64_t(n);
}

uint64_t alu(const Instruction &i, uint64_t a, uint64_t b, uint64_t c) {
    auto fp = [](uint64_t n) { return std::bit_cast<float>(uint32_t(n)); };
    switch (i.op) {
    case Op::move: return a;
    case Op::sign_extend: return uint64_t(int64_t(int32_t(a)));
    case Op::add: return a + b;
    case Op::sub: return a - b;
    case Op::wide:
    case Op::mul: return a * b;
    case Op::signed_wide: return uint64_t(int64_t(int32_t(a)) * int32_t(b));
    case Op::mad: return a * b + c;
    case Op::fadd: return std::bit_cast<uint32_t>(fp(a) + fp(b));
    case Op::fsub: return std::bit_cast<uint32_t>(fp(a) - fp(b));
    case Op::fmul: return std::bit_cast<uint32_t>(fp(a) * fp(b));
    case Op::fma: return std::bit_cast<uint32_t>(std::fma(fp(a), fp(b), fp(c)));
    case Op::bit_and: return a & b;
    case Op::bit_or: return a | b;
    case Op::bit_xor: return a ^ b;
    case Op::bit_not: return ~a;
    case Op::shl: return b < i.bits ? a << b : 0;
    case Op::shr: return b < i.bits ? a >> b : 0;
    case Op::sar: return uint64_t(as_signed(a, i.bits) >> std::min<uint64_t>(i.bits - 1, b));
    case Op::min: case Op::max: {
        const bool lt = i.is_signed ? as_signed(a, i.bits) < as_signed(b, i.bits) : a < b;
        return lt == (i.op == Op::min) ? a : b;
    }
    case Op::divide: case Op::rem: {
        if (!i.is_signed) return i.op == Op::divide ? a / b : a % b;
        const auto x = as_signed(a, i.bits), y = as_signed(b, i.bits);
        return uint64_t(i.op == Op::divide ? x / y : x % y);
    }
    case Op::compare: {
        bool lt = i.is_signed ? as_signed(a, i.bits) < as_signed(b, i.bits) : a < b;
        if (i.comparison == "eq") return a == b;
        if (i.comparison == "ne") return a != b;
        if (i.comparison == "lt") return lt;
        if (i.comparison == "le") return lt || a == b;
        if (i.comparison == "gt") return !lt && a != b;
        return !lt;
    }
    case Op::select: return c ? a : b;
    default: reject("unexpected PTX arithmetic operation");
    }
}

void warp(Machine &m, const Kernel &k, unsigned lanes) {
    std::vector<std::array<uint64_t, 32>> registers(k.registers);
    std::vector<uint32_t> defined(k.registers);
    std::array<Index, 32> pcs{};
    std::fill(pcs.begin() + lanes, pcs.end(), none);
    // Issue one instruction to the lanes at the lowest live PC. A jump
    // affects only participating lanes and a return retires only its caller.
    for (;;) {
        Index pc = *std::min_element(pcs.begin(), pcs.end());
        if (pc == none) return;
        const auto &i = k.code[pc];
        m.pc = pc;
        auto read = [&](Index r, unsigned l) {
            if (!(defined[r] & (1u << l))) m.fault(l, "uninitialized PTX register");
            return registers[r][l];
        };
        uint32_t mask = 0;
        for (unsigned l = 0; l < lanes; ++l) {
            if (pcs[l] != pc) continue;
            ++pcs[l];
            if (i.guard == none || bool(read(i.guard, l)) != i.negate) mask |= 1u << l;
        }
        m.issue(pc, mask, i.name, i.op == Op::load ? Kind::load :
                i.op == Op::store ? Kind::store : i.op == Op::jump ? Kind::branch : Kind::alu);
        for (unsigned l = 0; l < lanes; ++l) {
            if (!(mask & (1u << l))) continue;
            auto value = [&](Operand o) -> uint64_t {
                switch (o.source) {
                case Source::reg: return read(Index(o.value), l);
                case Source::thread: return m.wave * 32 + l;
                case Source::local: return m.result.local_size;
                case Source::block: return m.group;
                case Source::groups: return m.result.groups;
                case Source::lane: return l;
                case Source::literal: return o.value;
                }
                reject("unexpected PTX source");
            };
            uint64_t result;
            if (i.op == Op::finish) { pcs[l] = none; continue; }
            if (i.op == Op::jump) { pcs[l] = i.dst; continue; }
            if (i.op == Op::param) result = m.job.args[i.x.value];
            else if (i.op == Op::load || i.op == Op::store) {
                const auto base = value(i.x);
                const auto address = base + uint64_t(int64_t(i.offset));
                if ((i.offset > 0 && address < base) || (i.offset < 0 && address > base))
                    m.fault(l, "address overflow");
                if (i.words > 1) {
                    if (address % (4 * i.words)) m.fault(l, "unaligned PTX vector address");
                    for (unsigned n = 0; n < i.words; ++n) {
                        const auto r = i.components[n];
                        if (i.op == Op::store) m.store(l, address + 4 * n, uint32_t(read(r, l)));
                        else {
                            registers[r][l] = m.load(l, address + 4 * n);
                            defined[r] |= 1u << l;
                        }
                    }
                    continue;
                }
                if (i.op == Op::store) { m.store(l, address, uint32_t(value(i.y))); continue; }
                result = m.load(l, address);
            } else {
                auto a = value(i.x), b = value(i.y);
                if (i.op == Op::divide || i.op == Op::rem) {
                    if (!b) m.fault(l, "division by zero");
                    if (i.is_signed && a == (1ull << (i.bits - 1)) && as_signed(b, i.bits) == -1)
                        m.fault(l, "signed division overflow");
                }
                result = alu(i, a, b, value(i.z));
            }
            registers[i.dst][l] = i.bits == 32 ? uint32_t(result) : result;
            defined[i.dst] |= 1u << l;
        }
    }
}

} // namespace

void ptx(Machine &m) {
    const auto &job = m.job;
    if (job.image.size() > 4 * 1024 * 1024) reject("PTX file too large");
    // Names and comparison suffixes remain views into this immutable copy.
    const std::string text(reinterpret_cast<const char *>(job.image.data()), job.image.size());
    auto k = Parser{}.parse(text, job.entry);
    if (k.params.size() != job.args.size()) reject("PTX argument count mismatch");
    for (size_t i = 0; i < k.params.size(); ++i) {
        if (k.params[i].bits == 32 && job.args[i] > UINT32_MAX) reject("PTX argument overflow");
        if (job.args[i] % k.params[i].alignment) reject("PTX pointer argument violates .align");
    }
    const auto local = k.local ? k.local : job.local_size ? job.local_size : std::min(k.maximum, 32u);
    if (local > k.maximum) reject("PTX block exceeds maxntid");
    m.shape(local);
    for (m.group = 0; m.group < m.result.groups; ++m.group) {
        for (m.wave = 0; m.wave * 32 < local; ++m.wave) {
            warp(m, k, std::min(local - 32 * m.wave, 32u));
            ++m.result.waves;
        }
    }
}

} // namespace gemu::compute::detail
