#include <gemu/profile.hpp>
#include "decode.hpp"

#include <bit>
#include <cstdio>
#include <iomanip>
#include <map>
#include <sstream>
#include <unordered_map>
#include <unordered_set>

namespace gpuemu::v3d {
namespace {

using File = std::unique_ptr<FILE, decltype(&std::fclose)>;

File create(const char *path) {
    File f(path ? std::fopen(path, "wx") : nullptr, std::fclose);
    if (path && !f) reject("cannot create profile output: " + std::string(path));
    return f;
}

std::string quoted_name(std::string_view name) {
    std::ostringstream out;
    out << '"';
    for (char c : name) {
        if (c >= 32 && c < 127 && c != '"' && c != '\\') out << c;
        else out << "\\u00" << std::hex << std::setw(2) << std::setfill('0') << unsigned(uint8_t(c));
    }
    out << '"';
    return out.str();
}

// The Fenwick tree has one live bit per line, at its latest reference.
// Compact timestamps when full so space scales with unique lines, not steps.
struct Recency {
    std::unordered_map<uint32_t, size_t> last;
    std::vector<uint32_t> lines, tree;
    size_t end = 0;
    std::map<size_t, uint64_t> histogram;

    void update(size_t i, uint32_t delta) {
        for (; i < tree.size(); i += i & -i) tree[i] += delta;
    }

    void compact() {
        lines.resize(2 * last.size() + 64);
        tree.assign(lines.size(), 0);
        size_t live = 0;
        // last never shrinks. Move live entries toward the front in order.
        for (size_t i = 1; i <= end; ++i) {
            auto &pos = last.at(lines[i]);
            if (pos != i) continue;
            lines[++live] = lines[i];
            pos = live;
            update(live, 1);
        }
        end = live;
    }

    void touch(uint32_t line) {
        if (end + 1 >= lines.size()) compact();
        auto &prev = last[line];
        if (prev) {
            size_t distance = last.size();
            for (size_t i = prev; i; i &= i - 1) distance -= tree[i];
            ++histogram[distance];
            update(prev, uint32_t(-1));
        }
        prev = ++end;
        lines[end] = line;
        update(end, 1);
    }
};

bool alu(Op op) {
    return op != Op::nop && op != Op::barrierid && op != Op::tmuwt;
}

bool arithmetic(Op op) {
    switch (op) {
    case Op::nop: case Op::mov: case Op::eidx: case Op::barrierid: case Op::tmuwt:
    case Op::shl: case Op::shr: case Op::asr: case Op::ror: case Op::clz:
    case Op::bit_and: case Op::bit_or: case Op::bit_xor: case Op::bit_not:
        return false;
    default: return true;
    }
}

struct Counts {
    uint64_t instructions = 0, branches = 0, slots = 0, lanes = 0, math = 0, math_lanes = 0;
    uint64_t loads = 0, stores = 0, atomics = 0;

    void issue(const Instruction &i, uint32_t masks) {
        ++instructions;
        if (i.branch) { ++branches; return; }
        auto count = [&](Op op, uint32_t mask) {
            if (!alu(op)) return;
            const auto n = unsigned(std::popcount(mask));
            ++slots;
            lanes += n;
            if (arithmetic(op)) { ++math; math_lanes += n; }
        };
        count(i.add.op, masks & 65535);
        count(i.mul.op, masks >> 16);
    }

    void access(gemu_event_kind kind) {
        if (kind == GEMU_LOAD) ++loads;
        else if (kind == GEMU_STORE) ++stores;
        else ++atomics;
    }

    void print(std::ostream &out) const {
        out << "\"instructions\":" << instructions << ",\"branches\":" << branches
            << ",\"alu_slots\":" << slots << ",\"active_lanes\":" << lanes
            << ",\"arithmetic_slots\":" << math << ",\"arithmetic_lanes\":" << math_lanes
            << ",\"loads\":" << loads << ",\"stores\":" << stores << ",\"atomics\":" << atomics;
    }
};

struct DispatchStats {
    struct PC { Instruction op; Counts counts; };
    std::map<uint32_t, PC> pcs;
    Counts total;
    Recency reuse;
    std::unordered_set<uint32_t> addresses;

    void instruction(const gemu_event &e) {
        auto [it, added] = pcs.try_emplace(e.pc);
        auto &pc = it->second;
        if (added) pc.op = decode(e.instruction, e.pc);
        pc.counts.issue(pc.op, e.value);
        total.issue(pc.op, e.value);
    }

    void access(const gemu_event &e, gemu_event_kind kind, uint32_t size) {
        total.access(kind);
        pcs.at(e.pc).counts.access(kind);
        addresses.insert(e.address);
        reuse.touch(e.address / size);
    }

    void print(std::ostream &out) const {
        total.print(out);
        out << ",\"lane_capacity\":" << total.slots * 16
            << ",\"utilization\":" << std::setprecision(12)
            << (total.slots ? double(total.lanes) / double(total.slots * 16) : 0)
            << ",\"load_bytes\":" << total.loads * 4 << ",\"store_bytes\":" << total.stores * 4
            << ",\"atomic_bytes\":" << total.atomics * 4
            << ",\"unique_addresses\":" << addresses.size() << ",\"unique_lines\":" << reuse.last.size()
            << ",\"cold\":" << reuse.last.size() << ",\"reuse_distance\":{";
        bool first = true;
        for (auto [d, n] : reuse.histogram) {
            out << (first ? "" : ",") << '"' << d << "\":" << n;
            first = false;
        }
        out << "},\"pcs\":{";
        first = true;
        for (const auto &[index, pc] : pcs) {
            out << (first ? "" : ",") << '"' << index << "\":{";
            pc.counts.print(out);
            out << '}';
            first = false;
        }
        out << '}';
    }
};

} // namespace

struct Profiler::Impl {
    File summary, events;
    uint32_t line_size;
    uint64_t dispatch = 0;
    std::string entry;
    bool reverse = false, active = false, atomic = false;
    uint32_t old = 0;
    gemu_observer forward = nullptr;
    void *user = nullptr;
    DispatchStats stats;

    Impl(const char *jsonl, const char *csv, uint32_t size)
        : summary(create(jsonl)), events(create(csv)), line_size(size) {
        if (events) std::fputs("dispatch,op,pc,group,wave,lane,address,value,old\n", events.get());
    }

    void observe(const gemu_event &e) {
        if (forward) forward(user, &e);
        if (e.kind == GEMU_INSTRUCTION) {
            if (summary) stats.instruction(e);
        } else if (e.kind == GEMU_ATOMIC_OLD) {
            // The interpreter emits the corresponding STORE immediately next.
            atomic = true;
            old = e.value;
        } else if (e.kind == GEMU_LOAD || e.kind == GEMU_STORE) {
            if (summary) stats.access(e, atomic ? GEMU_ATOMIC_OLD : e.kind, line_size);
            if (events) {
                std::fprintf(events.get(), "%llu,%s,%u,%u,%u,%u,%u,%u,",
                             static_cast<unsigned long long>(dispatch),
                             atomic ? "atomic" : e.kind == GEMU_LOAD ? "load" : "store",
                             e.pc, e.group, e.wave, e.lane, e.address, e.value);
                if (atomic) std::fprintf(events.get(), "%u", old);
                std::fputc('\n', events.get());
            }
            atomic = false;
        }
    }
};

Profiler::Profiler(const char *jsonl, const char *csv, uint32_t line_size) {
    if (!jsonl && !csv) reject("expected a profile or events path");
    if (!std::has_single_bit(line_size) || line_size < 4 || line_size > 4096)
        reject("line size must be a power of two from 4 to 4096");
    state = std::make_unique<Impl>(jsonl, csv, line_size);
}

Profiler::~Profiler() = default;

void Profiler::cancel() {
    state->stats = {};
    state->active = state->atomic = false;
}

gemu_csd Profiler::begin(gemu_csd job, std::string_view entry, bool reverse) {
    auto &s = *state;
    if (s.active) reject("profile dispatch already active");
    s.active = true;
    s.entry = entry;
    s.reverse = reverse;
    s.forward = job.observe;
    s.user = job.user;
    ++s.dispatch;
    job.user = &s;
    job.observe = [](void *p, const gemu_event *e) { static_cast<Impl *>(p)->observe(*e); };
    return job;
}

void Profiler::finish() {
    auto &s = *state;
    if (!s.active || s.atomic) reject("incomplete profile dispatch");
    if (s.summary) {
        std::ostringstream out;
        out << "{\"dispatch\":" << s.dispatch << ",\"entry\":" << quoted_name(s.entry)
            << ",\"line_size\":" << s.line_size << ",\"schedule\":"
            << (s.reverse ? "\"reverse64\"" : "\"forward8\"") << ',';
        s.stats.print(out);
        out << "}\n";
        std::fputs(out.str().c_str(), s.summary.get());
        s.stats = {};
    }
    for (auto file : {s.events.get(), s.summary.get()})
        if (file && (std::fflush(file) || std::ferror(file))) reject("profile write failed");
    s.active = false;
}

} // namespace gpuemu::v3d
