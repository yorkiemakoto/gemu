#include "timing.hpp"
#include "../call.hpp"

#include <algorithm>
#include <bit>
#include <charconv>
#include <istream>

namespace {
const char *invalid(const gemu_timing_config &c) {
    if (!c.clock_mhz || c.clock_mhz > 10000 || c.keep_cache > 1)
        return "expected clock_mhz 1..10000 and keep_cache 0 or 1";
    if (!std::has_single_bit(c.line_bytes) || c.line_bytes < 4 || c.line_bytes > 4096)
        return "line_bytes must be a power of two from 4 to 4096";
    auto geometry = [](uint32_t sets, uint32_t ways) {
        return std::has_single_bit(sets) && ways && ways <= 32 &&
               uint64_t(sets) * ways <= 1u << 20;
    };
    if (!geometry(c.l1_sets, c.l1_ways) || !geometry(c.l2_sets, c.l2_ways))
        return "expected power-of-two cache sets, 1..32 ways, at most 1048576 lines per cache";
    if (!c.dram_outstanding || c.dram_outstanding > 256 ||
        !c.dram_bytes_per_cycle || c.dram_bytes_per_cycle > 4096)
        return "expected dram_outstanding 1..256 and dram_bytes_per_cycle 1..4096";
    for (auto v : {c.l1_latency, c.l2_latency, c.dram_latency, c.add_latency, c.mul_latency,
                   c.sfu_latency, c.add_interval, c.mul_interval, c.sfu_interval,
                   c.shared_latency, c.atomic_latency, c.barrier_latency})
        if (!v || v > 1000000) return "latencies and intervals must be 1..1000000 cycles";
    return nullptr;
}

bool special(gpuemu::v3d::Op op) {
    using gpuemu::v3d::Op;
    return op == Op::recip || op == Op::rsqrt || op == Op::log || op == Op::exp;
}
} // namespace

extern "C" gemu_timing_config gemu_timing_default(void) {
    return {
        .clock_mhz = 1000, .keep_cache = 0,
        .line_bytes = 64, .l1_sets = 64, .l1_ways = 4, .l2_sets = 512, .l2_ways = 8,
        .l1_latency = 3, .l2_latency = 12, .dram_latency = 80,
        .dram_bytes_per_cycle = 16, .dram_outstanding = 8,
        .add_latency = 2, .mul_latency = 3, .sfu_latency = 8,
        .add_interval = 1, .mul_interval = 1, .sfu_interval = 4,
        .shared_latency = 2, .atomic_latency = 4, .barrier_latency = 6
    };
}

extern "C" gemu_status gemu_timing_validate(const gemu_timing_config *config) {
    return gpuemu::call([&] {
        if (!config) gpuemu::fail(GEMU_INVALID_ARGUMENT, "null timing config");
        if (auto why = invalid(*config)) gpuemu::fail(GEMU_INVALID_ARGUMENT, "%s", why);
    });
}

namespace gpuemu::v3d {

namespace {
void validate(const SyncCalibration &c) {
    if (c.train_sha256.size() != 64 || c.train_sha256.find_first_not_of("0123456789abcdef") != std::string::npos ||
        !std::has_single_bit(c.cap) || c.cap > 32 || c.dependency > 1 ||
        c.reference_ns > 1000000 || c.fixed_ns > 1000000 ||
        std::max({c.compute_ps, c.memory_ps, c.transaction_ps, c.byte_ps, c.reference_ps}) > 100000 ||
        (c.memory_ps && (c.transaction_ps || c.byte_ps)) ||
        !(c.reference_ns || c.reference_ps) ||
        !(c.fixed_ns || c.compute_ps || c.memory_ps || c.transaction_ps || c.byte_ps))
        reject("invalid sync calibration values");
}
} // namespace

SyncCalibration SyncCalibration::load(std::istream &input) {
    // Strict versioned lines in canonical order. Reject partial reads, unknown
    // or repeated fields, excessive lengths, embedded NULs and trailing bytes.
    char buffer[96];
    auto line = [&](std::string_view prefix) {
        if (!input.getline(buffer, sizeof buffer) || input.eof()) reject("invalid sync calibration line");
        std::string_view value(buffer, size_t(input.gcount()) - 1);
        if (value.ends_with('\r')) value.remove_suffix(1);
        if (!value.starts_with(prefix)) reject("expected sync field " + std::string(prefix));
        return value.substr(prefix.size());
    };
    auto number = [&](std::string_view key) {
        auto value = line(key);
        uint32_t n = 0;
        const auto end = value.data() + value.size();
        auto result = std::from_chars(value.data(), end, n);
        if (result.ec != std::errc{} || result.ptr != end) reject("invalid sync calibration integer");
        return n;
    };
    if (!line("gemu-p41-sync-v1").empty()) reject("unknown sync calibration version");
    SyncCalibration c{std::string(line("train_sha256=")), number("reference_ns="),
        number("reference_ps="), number("fixed_ns="), number("cap="), number("dependency="),
        number("compute_ps="), number("memory_ps="), number("transaction_ps="), number("byte_ps=")};
    if (input.peek() != std::istream::traits_type::eof() || input.bad())
        reject("invalid sync calibration end");
    validate(c);
    return c;
}

SyncEstimate SyncCalibration::estimate(const gemu_timing_stats &s, uint32_t waves) const {
    validate(*this);
    if (!waves || !s.issue_cycles) reject("expected completed timing sample");
    const auto scale = 1e6 * std::min(waves, cap);
    const double compute = double(s.issue_cycles) + double(s.stall_pipeline) +
        double(s.stall_barrier) + double(s.stall_drain) + dependency * double(s.stall_dependency);
    SyncEstimate e{};
    e.reference_us = reference_ns / 1000.0 + reference_ps * double(s.cycles) / 1e6;
    e.fixed_us = fixed_ns / 1000.0;
    e.compute_us = compute_ps * compute / scale;
    e.memory_us = (memory_ps * double(s.stall_memory) + transaction_ps * double(s.transactions)) / scale;
    e.transfer_us = byte_ps * (double(s.dram_read_bytes) + double(s.dram_write_bytes)) / 1e6;
    e.total_us = e.fixed_us + e.compute_us + e.memory_us + e.transfer_us;
    return e;
}

bool EntryClock::supports(const SyncCalibration &c) {
    return c.train_sha256 == "482777bb5bcd09d513644f32318954cb09ab5e76a4f0934dcc43a77dec178bfd" &&
        c.reference_ns == 17950 && c.reference_ps == 617 && c.fixed_ns == 15807 &&
        c.cap == 1 && c.dependency == 1 && c.compute_ps == 1770 && c.memory_ps == 197 &&
        !c.transaction_ps && !c.byte_ps;
}

uint32_t EntryClock::age_ticks() const {
    // ns is the interpolated clock between two counter reads. Allow two
    // nanoseconds of truncation. Check bounds before scaling untrusted ns.
    if (hz != 54000000 || common != 1 || u1_us != u2_us || !tick_us || tick_us >= 1000000 ||
        cnt1 > cnt2 || cnt2 > start || 54ull*u2_us > cnt1 ||
        ns > (1000ull*cnt2 + 108)/54 || 54*ns + 108 < 1000ull*cnt1)
        reject("invalid or unstable Pi 5 entry clock");
    return start - 54*u2_us;
}

double EntryClock::estimate(const SyncCalibration &c, const gemu_timing_stats &s, uint32_t waves) const {
    if (!supports(c)) reject("entry phase requires frozen P4.1 calibration");
    if (!waves || !s.issue_cycles) reject("expected completed timing sample");
    const uint64_t age = age_ticks();
    auto remaining = s.cycles;
    for (auto count : {s.issue_cycles, s.stall_dependency, s.stall_pipeline, s.stall_memory,
                       s.stall_barrier, s.stall_drain}) {
        if (count > remaining) reject("inconsistent timing counters");
        remaining -= count;
    }
    if (remaining) reject("inconsistent timing counters");

    // Compare in integer ps. Rounding a floating sum at either boundary can
    // move the prediction by a whole tick. 54 ticks/us times scale 1/2 = 27.
    constexpr uint64_t ps = 1'000'000;
    const auto limit = (UINT64_MAX - age*ps) / 27;
    uint64_t call = 1000ull*c.fixed_ns;
    auto add = [&](uint64_t count, uint32_t cost) {
        if (count > (limit-call)/cost) reject("phase estimate overflow");
        call += count*cost;
    };
    add(s.cycles - s.stall_memory, c.compute_ps);
    add(s.stall_memory, c.memory_ps);
    if (call < threshold_us*ps) return double(call) / ps;
    const uint64_t num = age*ps + 27*call;
    const uint64_t den = 54*ps*tick_us;
    const auto periods = num/den + (num%den != 0);
    return double(periods*54*tick_us - age) / 54;
}

Timing::Timing(const gemu_timing_config &config) : model(std::make_unique<Timeline>(config)) {}
Timing::~Timing() = default;
void Timing::reset() { model->reset(); }
gemu_timing_stats Timing::stats() const { return model->stats; }

Timeline::Timeline(const gemu_timing_config &config)
    : cfg(config), l1{{}, cfg.l1_ways}, l2{{}, cfg.l2_ways} {
    if (auto why = invalid(cfg)) reject(why);
    l1.lines.resize(cfg.l1_sets * cfg.l1_ways);
    l2.lines.resize(cfg.l2_sets * cfg.l2_ways);
    slots.resize(cfg.dram_outstanding);
}

void Timeline::Cache::begin(bool warm) {
    port = 0;
    for (auto &entry : lines) {
        if (warm) entry.ready = 0;
        else entry = {};
    }
}

void Timeline::invalidate() {
    l1.begin(false);
    l2.begin(false);
    stamp = 0;
}

void Timeline::reset() {
    invalidate();
    stats = {};
    waves.clear();
    elapsed = UINT64_MAX;
}

void Timeline::begin() {
    stats = {};
    elapsed = UINT64_MAX;
    if (cfg.keep_cache) {
        l1.begin(true);
        l2.begin(true);
    } else invalidate();
    std::fill(slots.begin(), slots.end(), 0);
    bus = command = add = mul = sfu = retire = 0;
}

void Timeline::group(const Program &program) {
    waves.assign((program.local_size + 15) / 16, {});
    shared_base = program.shared_base;
    shared_bytes = program.shared_bytes;
}

Timeline::Line &Timeline::Cache::select(uint32_t tag) {
    const auto index = (tag % (lines.size() / ways)) * ways;
    auto *victim = &lines[index];
    for (unsigned i = 0; i < ways; ++i) {
        auto &entry = lines[index + i];
        if (entry.stamp && entry.tag == tag) return entry;
        if (entry.stamp < victim->stamp) victim = &entry;
    }
    return *victim;
}

// Reserve a miss slot through the final data beat. Both directions share
// one FIFO bus. Ties follow request order and then lowest slot number.
uint64_t Timeline::dram(uint64_t at, bool write) {
    auto &slot = *std::min_element(slots.begin(), slots.end());
    command = std::max({at, slot, command});
    auto transfer = std::max(bus, command + cfg.dram_latency);
    const auto beats = 1 + (cfg.line_bytes - 1) / cfg.dram_bytes_per_cycle;
    stats.dram_queue_cycles += transfer - at - cfg.dram_latency;
    stats.dram_busy_cycles += beats;
    (write ? stats.dram_write_bytes : stats.dram_read_bytes) += cfg.line_bytes;
    slot = bus = transfer + beats;
    const auto live = std::count_if(slots.begin(), slots.end(), [this](auto t) { return t > command; });
    stats.dram_peak = std::max(stats.dram_peak, uint64_t(live));
    return bus;
}

// Non-inclusive write-back caches. A full-line L1 writeback allocates
// at L2 without fetching old bytes. Replacement waits for the victim.
uint64_t Timeline::lower(uint32_t tag, uint64_t at, bool write) {
    (write ? stats.l2_write_bytes : stats.l2_read_bytes) += cfg.line_bytes;
    at = std::max(l2.port, at);
    l2.port = at + 1;
    auto &entry = l2.select(tag);
    auto ready = at + cfg.l2_latency;
    if (entry.stamp && entry.tag == tag) {
        ++(entry.ready > at ? stats.l2.merged : stats.l2.hits);
        ready = std::max(ready, entry.ready);
        entry.stamp = ++stamp;
        entry.dirty |= write;
        return ready;
    } else {
        ++stats.l2.misses;
        if (entry.stamp) ++stats.l2.evictions;
        ready = std::max(ready, entry.ready);
        if (entry.dirty) {
            ++stats.l2.writebacks;
            ready = dram(ready, true);
        }
        if (!write) ready = dram(ready, false);
    }
    entry = {++stamp, ready, tag, write};
    return ready;
}

uint64_t Timeline::line(uint32_t tag, uint64_t at, bool write) {
    at = std::max(l1.port, at);
    l1.port = at + 1;
    auto &entry = l1.select(tag);
    auto ready = at + cfg.l1_latency;
    if (entry.stamp && entry.tag == tag) {
        ++(entry.ready > at ? stats.l1.merged : stats.l1.hits);
        ready = std::max(ready, entry.ready);
        entry.stamp = ++stamp;
        entry.dirty |= write;
        return ready;
    } else {
        ++stats.l1.misses;
        if (entry.stamp) ++stats.l1.evictions;
        ready = std::max(ready, entry.ready);
        if (entry.dirty) {
            ++stats.l1.writebacks;
            ready = lower(entry.tag, ready, true);
        }
        ready = lower(tag, ready, false);
    }
    entry = {++stamp, ready, tag, write};
    return ready;
}

void Timeline::memory(unsigned wave, Access kind, const Vector &bases, uint32_t mask, unsigned width) {
    auto &w = waves[wave];
    const bool rmw = kind == Access::atomic;
    const bool store = kind == Access::store;
    auto &words = rmw ? stats.atomics : store ? stats.stores : stats.loads;
    ++stats.packets;
    uint64_t ready = request;
    // Use the same component-major, lane-minor order as the executor. Every
    // successful access is aligned, so a word belongs to exactly one line.
    uint32_t tags[64];
    unsigned count = 0;
    for (unsigned c = 0; c < width; ++c) {
        for (auto bits = mask; bits; bits &= bits - 1) {
            const auto address = bases[unsigned(std::countr_zero(bits))] + 4 * c;
            ++words;
            const auto tag = address / cfg.line_bytes;
            if (address - shared_base < shared_bytes) {
                ++stats.shared_words;
                if (rmw) ready += cfg.shared_latency;
                else ready = std::max(ready, request + cfg.shared_latency);
            } else if (rmw || std::find(tags, tags + count, tag) == tags + count) {
                tags[count++] = tag;
                ++stats.transactions;
                const auto at = rmw ? ready : request;
                ready = std::max(ready, line(tag, at, store || rmw));
            }
            if (rmw) ready += cfg.atomic_latency;
        }
    }
    w.memory = std::max(w.memory, ready);
    // A serialized atomic packet cannot be overtaken by a later DMA.
    if (rmw) wait(ready, stats.stall_memory);
    if (store) w.store = ready;
    else if (kind == Access::unifa) w.scalar = ready;
    else for (unsigned i = 0; i < width; ++i) w.responses[w.tail++ % 16] = ready;
}

// The functional scheduler fixes the order. Independent instructions and
// other waves may issue while earlier ALU or memory operations are in flight.
// Charge each uncovered interval once, in a documented tie-breaking order.
void Timeline::wait(uint64_t until, uint64_t &counter) {
    if (until <= stats.cycles) return;
    counter += until - stats.cycles;
    stats.cycles = until;
}

void Timeline::prepare(unsigned wave, const Instruction &i, uint32_t masks, bool last) {
    if (stats.cycles > UINT64_MAX - (1ull << 40)) reject("timing cycle limit");
    const auto &w = waves[wave];
    uint64_t dependency = i.branch && i.condition ? w.flags : 0;
    uint64_t pipeline = 0, memory = w.scalar;
    bool drain = last || i.ldunifa;
    if (i.ldunifa) dependency = std::max(dependency, w.unifa);
    if (i.ldtmu && w.head != w.tail) memory = std::max(memory, w.responses[w.head % 16]);
    auto check = [&](const Slot &s, uint32_t mask, uint64_t port) {
        if (s.predicate || s.flags) dependency = std::max(dependency, w.flags);
        if (s.op == Op::tmuwt || s.op == Op::barrierid)
            memory = std::max(memory, w.memory);
        if (s.magic && (s.dest == unsigned(Target::tmua) || s.dest == unsigned(Target::tmuau))) {
            dependency = std::max(dependency, w.tmud);
            drain = true;
        }
        if (!mask) return;
        pipeline = std::max(pipeline, port);
        if (special(s.op)) pipeline = std::max(pipeline, sfu);
        if (s.op == Op::umul24) dependency = std::max(dependency, w.rtop);
        auto reg = [&](unsigned index) {
            for (auto bits = mask; bits; bits &= bits - 1)
                dependency = std::max(dependency, w.rf[index][unsigned(std::countr_zero(bits))]);
        };
        const auto n = sources(s.op);
        if (n >= 1 && !s.x.immediate) reg(s.x.value);
        if (n == 2 && !s.y.immediate) reg(s.y.value);
        if (!s.magic && s.op != Op::multop && s.op != Op::tmuwt) reg(s.dest);
    };
    check(i.add, masks & 65535, add);
    check(i.mul, masks >> 16, mul);
    auto signal = [&](unsigned reg) {
        for (auto t : w.rf[reg]) dependency = std::max(dependency, t);
    };
    if (i.ldunif || i.ldunifa) signal(i.ldtmu ? 0 : i.signal_dest);
    if (i.ldtmu) signal(i.signal_dest);
    if (drain) memory = std::max(memory, w.store);
    wait(dependency, stats.stall_dependency);
    wait(pipeline, stats.stall_pipeline);
    wait(memory, stats.stall_memory);
}

void Timeline::issue(unsigned wave, const Instruction &i, uint32_t masks) {
    auto &w = waves[wave];
    const auto now = stats.cycles++;
    ++stats.issue_cycles;
    if ((masks & 65535) && (masks >> 16)) ++stats.dual_issues;
    for (auto &other : waves) {
        if (&other != &w && other.memory > now) {
            ++stats.overlap_issues;
            break;
        }
    }
    request = now;
    if (i.ldtmu && w.head != w.tail) ++w.head;
    auto slot = [&](const Slot &s, uint32_t mask, uint64_t &port, uint32_t latency, uint32_t interval) {
        if (!mask) return;
        port = now + interval;
        if (special(s.op)) {
            sfu = now + cfg.sfu_interval;
            latency = cfg.sfu_latency;
        }
        const auto ready = now + latency;
        if (s.flags) w.flags = ready;
        if (s.op == Op::tmuwt || s.op == Op::barrierid) return;
        retire = std::max(retire, ready);
        if (s.op == Op::multop) { w.rtop = ready; return; }
        if (s.op == Op::umul24) w.rtop = 0;
        if (s.magic) {
            switch (static_cast<Target>(s.dest)) {
            case Target::tmud: w.tmud = std::max(w.tmud, ready); break;
            case Target::unifa: w.unifa = ready; break;
            case Target::tmua: case Target::tmuau: request = ready; break;
            default: break;
            }
        } else {
            for (auto bits = mask; bits; bits &= bits - 1)
                w.rf[s.dest][unsigned(std::countr_zero(bits))] = ready;
        }
    };
    slot(i.add, masks & 65535, add, cfg.add_latency, cfg.add_interval);
    slot(i.mul, masks >> 16, mul, cfg.mul_latency, cfg.mul_interval);
    if (i.ldunif || i.ldunifa) w.rf[i.ldtmu ? 0 : i.signal_dest].fill(now + 1);
    if (i.ldtmu) w.rf[i.signal_dest].fill(now + 1);
}

void Timeline::end_store(unsigned wave) {
    wait(waves[wave].store, stats.stall_memory);
}

void Timeline::synchronize(bool barrier) {
    for (auto &w : waves) wait(w.memory, stats.stall_memory);
    wait(retire, stats.stall_drain);
    if (barrier) {
        ++stats.barriers;
        wait(stats.cycles + cfg.barrier_latency, stats.stall_barrier);
    }
}

} // namespace gpuemu::v3d
