#include "timing.hpp"
#include <gemu/profile.hpp>

#include <algorithm>
#include <charconv>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <stdexcept>

namespace {
namespace qpu = gemu::v3d;

struct Setting {
    std::string_view name;
    uint32_t gemu_timing_config::*member;
};
#define FIELD(x) {#x, &gemu_timing_config::x}
constexpr Setting settings[] = {
    FIELD(clock_mhz), FIELD(keep_cache), FIELD(line_bytes), FIELD(l1_sets), FIELD(l1_ways),
    FIELD(l2_sets), FIELD(l2_ways), FIELD(l1_latency), FIELD(l2_latency), FIELD(dram_latency),
    FIELD(dram_bytes_per_cycle), FIELD(dram_outstanding), FIELD(add_latency), FIELD(mul_latency),
    FIELD(sfu_latency), FIELD(add_interval), FIELD(mul_interval), FIELD(sfu_interval),
    FIELD(shared_latency), FIELD(atomic_latency), FIELD(barrier_latency)
};
#undef FIELD

std::vector<qpu::EntryClock> entry_clocks(const char *path) {
    std::ifstream input(path);
    if (!input) throw std::runtime_error("cannot open entry clocks");
    std::vector<qpu::EntryClock> clocks;
    char buffer[128];
    auto line = [&]() {
        if (!input.getline(buffer, sizeof buffer) || input.eof())
            throw std::runtime_error("invalid entry clock line");
        std::string_view text(buffer, size_t(input.gcount()) - 1);
        if (text.ends_with('\r')) text.remove_suffix(1);
        return text;
    };
    if (line() != "gemu-p42-entry-v1") throw std::runtime_error("unknown entry clock version");
    while (input.peek() != std::istream::traits_type::eof()) {
        if (clocks.size() >= 1000) throw std::runtime_error("too many entry clocks");
        auto text = line();
        auto number = [&](auto &n, bool last = false) {
            const auto end = text.data() + text.size();
            const auto [ptr, err] = std::from_chars(text.data(), end, n);
            if (err != std::errc{} || (last ? ptr != end : ptr == end || *ptr != ','))
                throw std::runtime_error("invalid entry clock field");
            if (!last) text.remove_prefix(size_t(ptr - text.data()) + 1);
        };
        auto &p = clocks.emplace_back();
        number(p.hz);
        number(p.common);
        number(p.u1_us);
        number(p.cnt1);
        number(p.ns);
        number(p.tick_us);
        number(p.cnt2);
        number(p.u2_us);
        number(p.start, true);
        p.age_ticks();
    }
    if (input.bad() || clocks.empty()) throw std::runtime_error("invalid entry clock file");
    return clocks;
}

void cache(std::ostream &out, const gemu_cache_stats &c) {
    auto probes = c.hits + c.misses + c.merged;
    out << "{\"hits\":" << c.hits << ",\"misses\":" << c.misses << ",\"merged\":" << c.merged
        << ",\"hit_rate\":" << (probes ? double(c.hits) / double(probes) : 0)
        << ",\"evictions\":" << c.evictions << ",\"writebacks\":" << c.writebacks << '}';
}
} // namespace

bool TimingOptions::parse(std::string_view flag, const char *value) {
    if (flag == "--timing-phase" && !phase_path) {
        phase_path = value;
        return true;
    }
    if (flag == "--timing-sync" && !sync_path) {
        sync_path = value;
        return true;
    }
    if (flag == "--timing" && !path) {
        path = value;
        return true;
    }
    if (flag != "--timing-set" && flag != "--timing-repeat") return false;
    std::string_view text = value;
    const auto split = text.find('=');
    const bool repeats = flag == "--timing-repeat";
    if (!repeats && split == text.npos) throw std::runtime_error("expected --timing-set key=value");
    const auto key = repeats ? "--timing-repeat" : text.substr(0, split);
    if (!keys.insert(key).second) throw std::runtime_error("duplicate timing setting");
    if (!repeats) text.remove_prefix(split + 1);
    uint32_t number = 0;
    const auto end = text.data() + text.size();
    const auto r = std::from_chars(text.data(), end, number);
    if (r.ec != std::errc{} || r.ptr != end) throw std::runtime_error("invalid decimal timing setting");
    if (repeats) {
        if (!number || number > 1000) throw std::runtime_error("expected 1..1000 timing repetitions");
        repeat = number;
        return true;
    }
    for (auto &s : settings) {
        if (key != s.name) continue;
        config.*s.member = number;
        return true;
    }
    throw std::runtime_error("unknown timing setting: " + std::string(key));
}

TimingReport::TimingReport(const TimingOptions &opts) : options(opts) {
    if (!opts.requested()) return;
    if (!opts.path) throw std::runtime_error("timing options require --timing NEW_JSONL");
    if (opts.sync_path) {
        for (auto key : opts.keys)
            if (key != "--timing-repeat" && key != "keep_cache")
                throw std::runtime_error("--timing-sync requires default P4 settings except keep_cache");
        std::ifstream input(opts.sync_path);
        if (!input) throw std::runtime_error("cannot open sync calibration");
        calibration = qpu::SyncCalibration::load(input);
    }
    if (opts.phase_path) {
        if (!calibration || !qpu::EntryClock::supports(*calibration) ||
            opts.repeat != 2 || opts.config.keep_cache != 1)
            throw std::runtime_error("--timing-phase requires frozen pi5.sync, keep_cache=1 and repeat 2");
        clocks = entry_clocks(opts.phase_path);
    }
    timing = std::make_unique<qpu::Timing>(opts.config);
    file.reset(std::fopen(opts.path, "wx"));
    if (!file) throw std::runtime_error("cannot create timing output: " + std::string(opts.path));
}

void TimingReport::write(std::string_view entry, bool reverse, unsigned repetition, uint32_t waves) {
    const auto s = timing->stats();
    const auto &c = options.config;
    struct Component { const char *name; uint64_t cycles; };
    const Component costs[] = {{"issue", s.issue_cycles}, {"dependency", s.stall_dependency},
        {"pipeline", s.stall_pipeline}, {"memory", s.stall_memory}, {"barrier", s.stall_barrier},
        {"drain", s.stall_drain}};
    auto bottleneck = std::max_element(std::begin(costs), std::end(costs),
                                       [](auto a, auto b) { return a.cycles < b.cycles; });
    std::ostringstream out;
    out << std::setprecision(12)
        << "{\"model\":\"gemu-p4-v1\",\"calibrated\":false,\"dispatch\":" << dispatch
        << ",\"repetition\":" << repetition << ",\"entry\":\"";
    for (auto ch : entry) {
        if (ch >= 32 && ch < 127 && ch != '"' && ch != '\\') out << ch;
        else out << "\\u00" << std::hex << std::setfill('0') << std::setw(2)
                 << unsigned(uint8_t(ch)) << std::dec;
    }
    out << "\",\"schedule\":\"" << (reverse ? "reverse64" : "forward8")
        << "\",\"config\":{";
    for (auto &field : settings) {
        if (&field != settings) out << ',';
        out << '"' << field.name << "\":" << c.*field.member;
    }
    out << "},\"waves\":" << waves << ",\"cycles\":" << s.cycles
        << ",\"modeled_us\":" << double(s.cycles) / c.clock_mhz
        << ",\"bottleneck\":\"" << bottleneck->name << '"';
#define COUNTER(x) out << ",\"" #x "\":" << s.x
    COUNTER(issue_cycles);
    COUNTER(stall_dependency);
    COUNTER(stall_pipeline);
    COUNTER(stall_memory);
    COUNTER(stall_barrier);
    COUNTER(stall_drain);
    COUNTER(dual_issues);
    COUNTER(overlap_issues);
    COUNTER(barriers);
    COUNTER(loads);
    COUNTER(stores);
    COUNTER(atomics);
    COUNTER(shared_words);
    COUNTER(packets);
    COUNTER(transactions);
    COUNTER(l2_read_bytes);
    COUNTER(l2_write_bytes);
    COUNTER(dram_read_bytes);
    COUNTER(dram_write_bytes);
    COUNTER(dram_busy_cycles);
    COUNTER(dram_queue_cycles);
    COUNTER(dram_peak);
#undef COUNTER
    out << ",\"logical_bytes\":" << (s.loads + s.stores + s.atomics) * 4
        << ",\"transaction_bytes\":" << s.transactions * c.line_bytes
        << ",\"dram_bytes_per_cycle\":" << double(s.dram_read_bytes + s.dram_write_bytes) / double(s.cycles)
        << ",\"l1\":";
    cache(out, s.l1);
    out << ",\"l2\":";
    cache(out, s.l2);
    if (calibration) {
        const auto &p = *calibration;
        const auto e = p.estimate(s, waves);
        out << ",\"sync\":{\"model\":\"gemu-p41-sync-v1\",\"train_sha256\":\"" << p.train_sha256
            << "\",\"reference_ns\":" << p.reference_ns << ",\"reference_ps\":" << p.reference_ps
            << ",\"fixed_ns\":" << p.fixed_ns << ",\"cap\":" << p.cap << ",\"dependency\":" << p.dependency
            << ",\"compute_ps\":" << p.compute_ps << ",\"memory_ps\":" << p.memory_ps
            << ",\"transaction_ps\":" << p.transaction_ps << ",\"byte_ps\":" << p.byte_ps
            << ",\"reference_us\":" << e.reference_us << ",\"fixed_us\":" << e.fixed_us
            << ",\"compute_us\":" << e.compute_us << ",\"memory_us\":" << e.memory_us
            << ",\"transfer_us\":" << e.transfer_us << ",\"total_us\":" << e.total_us << '}';
    }
    if (!clocks.empty() && repetition == 2) {
        out << ",\"phase\":{\"model\":\"gemu-p42-phase-v1\",\"threshold_us\":"
            << qpu::EntryClock::threshold_us << ",\"scale\":" << qpu::EntryClock::scale
            << ",\"samples\":[";
        for (const auto &p : clocks) {
            if (&p != clocks.data()) out << ',';
            out << "{\"age_ticks\":" << p.age_ticks() << ",\"tick_us\":" << p.tick_us
                << ",\"total_us\":" << p.estimate(*calibration, s, waves) << '}';
        }
        out << "]}";
    }
    out << "}\n";
    if (std::fputs(out.str().c_str(), file.get()) < 0 || std::fflush(file.get()))
        throw std::runtime_error("timing write failed");
}

qpu::Result TimingReport::run(std::string_view entry, const qpu::Program &program,
                              std::span<const qpu::Buffer> buffers, uint64_t limit,
                              std::ostream *trace, const gemu_csd &job) {
    if (!timing) return qpu::run_observed(program, buffers, limit, trace, job.observe, job.user);
    if (calibration && program.reverse) throw std::runtime_error("--timing-sync requires forward order");
    if (!clocks.empty() && dispatch) throw std::runtime_error("--timing-phase requires one dispatch");
    ++dispatch;
    for (unsigned i = 1; i < options.repeat; ++i) {
        std::vector<std::vector<uint32_t>> storage;
        std::vector<qpu::Buffer> copies;
        for (auto b : buffers) {
            storage.emplace_back(b.words.begin(), b.words.end());
            copies.push_back({b.address, storage.back()});
        }
        auto r = timing->run(program, copies, limit);
        write(entry, program.reverse, i, r.waves);
    }
    auto r = timing->run(program, buffers, limit, trace, job.observe, job.user);
    write(entry, program.reverse, options.repeat, r.waves);
    return r;
}

qpu::Replay TimingReport::replay(const qpu::Dispatch &d) {
    if (!timing) return qpu::replay(d);
    if (calibration && d.options.reverse) throw std::runtime_error("--timing-sync requires forward order");
    ++dispatch;
    if (options.repeat > 1) {
        auto copy = d;
        copy.csd.observe = nullptr;
        copy.csd.user = nullptr;
        for (unsigned i = 1; i < options.repeat; ++i) {
            auto r = timing->replay(copy);
            write(d.entry, d.options.reverse != 0, i, r.fence.waves);
        }
    }
    auto r = timing->replay(d);
    write(d.entry, d.options.reverse != 0, options.repeat, r.fence.waves);
    return r;
}
