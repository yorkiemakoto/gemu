#include <gemu/timing.hpp>

#include <array>
#include <cstdio>
#include <sstream>
#include <stdexcept>

namespace {
using namespace gemu::v3d;
#define CHECK(expr) do { if (!(expr)) throw std::runtime_error( \
    "line " + std::to_string(__LINE__) + ": " #expr); } while (false)

// Native V3D 7.1 words independent of the GEMU decoder and cache model.
constexpr uint64_t nop = 0x38003186bb03f000, sw = 0x38203186bb03f000;
constexpr uint64_t eidx = 0x39816184bb03f002, shift = 0x39e021867c03f102;
constexpr uint64_t address = 0x3800318c3803f146, response = 0x38833186bb03f000;
constexpr uint64_t broadcast = 0x3800318cf903f143, data = 0x3800318bf903f103;
constexpr uint64_t wait = 0x38002189bb03f00f, sync = 0x38203192bb03f00e;

Program program(std::initializer_list<uint64_t> words, std::initializer_list<uint32_t> u = {}) {
    Program p;
    p.code = words;
    p.code.insert(p.code.end(), {sw, sw, nop, sw, nop, nop});
    p.uniforms = u;
    return p;
}

std::array<uint32_t, 128> words{};
const Buffer memory[] = {{0x4000, words}};

gemu_timing_stats measure(const Program &p, const gemu_timing_config &cfg = gemu_timing_default()) {
    auto original = words;
    auto expected = gemu::v3d::run(p, memory);
    auto after = words;
    words = original;
    Timing model(cfg);
    auto actual = model.run(p, memory);
    CHECK(actual.last_rf == expected.last_rf && actual.steps == expected.steps);
    CHECK(actual.waves == expected.waves && words == after);
    auto s = model.stats();
    CHECK(s.issue_cycles == expected.steps);
    CHECK(s.cycles == s.issue_cycles + s.stall_dependency + s.stall_memory +
                      s.stall_barrier + s.stall_pipeline + s.stall_drain);
    CHECK(s.transactions == s.l1.hits + s.l1.misses + s.l1.merged);
    CHECK(s.l2_read_bytes == s.l1.misses * cfg.line_bytes);
    CHECK(s.l2_write_bytes == s.l1.writebacks * cfg.line_bytes);
    CHECK(s.dram_write_bytes == s.l2.writebacks * cfg.line_bytes);
    CHECK(s.dram_peak <= cfg.dram_outstanding && s.dram_busy_cycles <= s.cycles);
    return s;
}

void lines() {
    // EIDX @0, SHL @2, TMUA @4. Address @6, L1 @9, L2 @21,
    // DRAM @105, LDTMU @105 and six end words. No hidden startup cost.
    auto p = program({eidx, shift, address, response}, {0x4000});
    auto s = measure(p);
    CHECK(s.cycles == 112 && s.stall_dependency == 2 && s.stall_memory == 100);
    CHECK(s.loads == 16 && s.packets == 1 && s.transactions == 1 && s.dram_read_bytes == 64);
    p.uniforms[0] += 4;
    s = measure(p);
    CHECK(s.loads == 16 && s.transactions == 2 && s.dram_read_bytes == 128);
    // Second miss reaches DRAM one cycle later, waiting three for the bus.
    CHECK(s.cycles == 116 && s.dram_peak == 2 && s.dram_queue_cycles == 3);
    auto cfg = gemu_timing_default();
    cfg.dram_bytes_per_cycle = 8;
    CHECK(measure(p, cfg).cycles == 124);
    cfg.dram_bytes_per_cycle = 16;
    cfg.dram_outstanding = 1;
    s = measure(p, cfg);
    CHECK(s.cycles == 196 && s.dram_peak == 1 && s.dram_queue_cycles == 83);
    p.local_size = 15;
    CHECK(measure(p).transactions == 1);
    p.local_size = 17;
    CHECK(measure(p).loads == 17);
    p = program({eidx, shift, 0x3800318d3803f146, response, 0x38837186bb03f000},
                {0x403c, 0xfffffffa});
    p.local_size = 1;
    s = measure(p);
    CHECK(s.loads == 2 && s.transactions == 2 && s.packets == 1);
    p.local_size = 16;
    p.uniforms[0] = 0x4000;
    s = measure(p);
    CHECK(s.loads == 32 && s.transactions == 2); // overlapping vector components
    p = program({eidx, shift, 0x39e07186b703f100, data, 0x3808318c3803f146}, {0x41fc});
    s = measure(p);
    CHECK(s.stores == 1 && s.transactions == 1 && words.back() == 0);
    p.shared_base = 0x8000;
    p.shared_bytes = 4;
    p.uniforms[0] = p.shared_base;
    s = measure(p);
    CHECK(s.stores == 1 && s.shared_words == 1 && !s.transactions && !s.dram_read_bytes);
    constexpr uint64_t unifa = 0x38003189f903f143, scalar = 0x3b003186bb03f000;
    p = program({eidx, unifa, scalar, scalar}, {0x403c});
    s = measure(p);
    CHECK(s.loads == 2 && s.transactions == 2 && s.dram_read_bytes == 128);
}

void replacement() {
    auto cfg = gemu_timing_default();
    cfg.l1_sets = cfg.l2_sets = 1;
    cfg.l1_ways = 2;
    cfg.l2_ways = 4;
    Program p;
    for (auto n : {0u, 0u, 1u, 0u, 2u, 1u, 2u}) {
        p.uniforms.push_back(0x4000 + n * 64);
        p.code.insert(p.code.end(), {eidx, broadcast, response});
    }
    p.code.insert(p.code.end(), {sw, sw, nop, sw, nop, nop});
    auto s = measure(p, cfg);
    CHECK(s.loads == 112 && s.transactions == 7 && s.l1.hits == 3 && s.l1.misses == 4);
    CHECK(s.l1.evictions == 2 && s.l2.hits == 1 && s.l2.misses == 3);
    cfg.l1_ways = 1;
    cfg.l1_sets = 2;
    p = program({eidx, broadcast, response, eidx, broadcast, response, eidx, broadcast, response},
                {0x4000, 0x4080, 0x4000});
    CHECK(measure(p, cfg).l1.misses == 3); // same index
    p.uniforms[1] = 0x4040;
    CHECK(measure(p, cfg).l1.misses == 2);
    cfg.l1_sets = cfg.l2_ways = 1;
    p = program({eidx, data, broadcast, wait, eidx, data, broadcast, wait}, {0x4000, 0x4040});
    s = measure(p, cfg);
    CHECK(s.stores == 32 && !s.loads && s.transactions == 2);
    CHECK(s.l1.writebacks == 1 && s.l2.writebacks == 1 && s.l2.hits == 1);
    CHECK(s.dram_read_bytes == 128 && s.dram_write_bytes == 64);
}

void pipeline() {
    constexpr uint64_t increment = 0x39e021853803f141; // add rf5, rf5, 1
    constexpr uint64_t other = 0x39e021863803f181; // add rf6, rf6, 1
    const auto dependent = program({increment, increment, increment});
    const auto independent = program({increment, other, increment});
    CHECK(measure(dependent).cycles == 11 && measure(independent).cycles == 9);
    auto cfg = gemu_timing_default();
    cfg.add_interval = 4;
    auto s = measure(dependent, cfg);
    CHECK(s.cycles == 15 && s.stall_dependency == 2 && s.stall_pipeline == 4);
    auto dual = program({0x540002ca05249249}); // fadd rf10 ; fmul rf11
    CHECK(measure(dual).dual_issues == 1 && measure(dual).cycles == 7);
    cfg.mul_latency = 10;
    CHECK(measure(dual, cfg).stall_drain == 3);
    constexpr uint64_t uniform = 0x38403186bb03f000, recip = 0x38002188bc03f020;
    auto separate = program({uniform, recip, 0x38002189bc03f020}, {0x3f800000});
    auto chain = program({uniform, recip, 0x38002189bc03f220}, {0x3f800000});
    CHECK(measure(separate).stall_pipeline == 3 && measure(chain).stall_dependency == 7);
    CHECK(measure(chain).cycles == measure(separate).cycles + 4);
    auto p = program({eidx, shift, nop, nop, nop, nop, nop, address, response}, {0x4000});
    p.local_size = 32;
    s = measure(p);
    CHECK(s.overlap_issues == 8 && s.l1.merged == 1 && s.dram_read_bytes == 64);
    p.reverse = true;
    auto serial = measure(p);
    CHECK(!serial.overlap_issues && serial.l1.hits == 1 && serial.cycles > s.cycles);
    p = program({sync, nop, nop});
    p.local_size = 17;
    s = measure(p);
    CHECK(s.barriers == 1 && s.stall_barrier == 6 && s.cycles == 24);
    p = program({eidx, 0x3800318df903f143, response}, {0x4000, 0xffffffc7});
    const auto old = words.front();
    s = measure(p);
    CHECK(s.atomics == 16 && !s.stores && !s.loads && words.front() == old + 16);
    CHECK(s.transactions == 16 && s.l1.hits == 15 && s.dram_read_bytes == 64);
    cfg = gemu_timing_default();
    cfg.atomic_latency += 2;
    CHECK(measure(p, cfg).cycles == s.cycles + 32);
}

void sessions() {
    auto cfg = gemu_timing_default();
    CHECK(gemu_timing_validate(nullptr) == GEMU_INVALID_ARGUMENT);
    CHECK(gemu_timing_validate(&cfg) == GEMU_OK);
    cfg.l2_sets = 1u << 31;
    CHECK(gemu_timing_validate(&cfg) == GEMU_INVALID_ARGUMENT);
    bool invalid = false;
    try { Timing bad(cfg); } catch (const std::runtime_error &) { invalid = true; }
    CHECK(invalid);
    cfg = gemu_timing_default();
    cfg.keep_cache = 1;
    Timing model(cfg);
    auto p = program({eidx, shift, address, response}, {0x4000});
    model.run(p, memory);
    CHECK(model.stats().cycles == 112);
    ++words.front();
    CHECK(model.run(p, memory).last_rf[12][0] == words.front());
    CHECK(model.stats().cycles == 16 && model.stats().l1.hits == 1 && !model.stats().dram_read_bytes);
    model.reset();
    CHECK(!model.stats().cycles);
    model.run(p, memory);
    CHECK(model.stats().cycles == 112);
    for (auto limit : {3u, 100u}) {
        bool failed = false;
        try {
            if (limit == 100) p.uniforms[0] = 0xfffffffc;
            model.run(p, memory, limit);
        } catch (const std::runtime_error &) { failed = true; }
        CHECK(failed && !model.stats().cycles);
        p.uniforms[0] = 0x4000;
        model.run(p, memory);
        CHECK(model.stats().cycles == 112);
    }
    // Highest aligned address is valid, including the final byte.
    const Buffer high[] = {{0xfffffffc, std::span(words).first(1)}};
    p.local_size = 1;
    p.uniforms[0] = 0xfffffffc;
    CHECK(model.run(p, high).last_rf[12][0] == words.front());
    CHECK(model.stats().transactions == 1);
}

void synchronous() {
    // 10 issues + 2 dependencies + 100 exposed memory cycles, one DRAM line.
    auto p = program({eidx, shift, address, response}, {0x4000});
    std::istringstream input("gemu-p41-sync-v1\ntrain_sha256=" + std::string(64, 'a') +
        "\nreference_ns=40000\nreference_ps=500\nfixed_ns=50000\ncap=4\ndependency=1\n"
        "compute_ps=2000\nmemory_ps=0\ntransaction_ps=3000\nbyte_ps=125\n");
    auto calibration = SyncCalibration::load(input);
    Timing timing;
    const auto result = timing.run(p, memory);
    auto estimate = calibration.estimate(timing.stats(), result.waves);
    CHECK(estimate.reference_us == 40.056 && estimate.fixed_us == 50);
    CHECK(estimate.compute_us == 0.024 && estimate.memory_us == 0.003 && estimate.transfer_us == 0.008);
    CHECK(estimate.total_us > 50.034999 && estimate.total_us < 50.035001);
    CHECK(timing.stats().cycles == 112);
    timing.reset();
    bool failed = false;
    try { calibration.estimate(timing.stats(), 1); } catch (const std::runtime_error &) { failed = true; }
    CHECK(failed);
}

void entry_phase() {
    SyncCalibration c{"482777bb5bcd09d513644f32318954cb09ab5e76a4f0934dcc43a77dec178bfd",
                      17950, 617, 15807, 1, 1, 1770, 197, 0, 0};
    EntryClock clock{54000000, 1, 1000, 54054, 1001500, 978, 54108, 1000, 64800};
    gemu_timing_stats s{};
    s.cycles = s.issue_cycles = 100000;
    CHECK(clock.age_ticks() == 10800);
    CHECK(clock.estimate(c, s, 1) == 778);
    clock.start = 54000 + 900*54;
    CHECK(clock.estimate(c, s, 1) == 1056);
    auto value = [&](uint64_t issues, uint64_t memory_cycles, uint32_t age_ticks) {
        s.issue_cycles = issues;
        s.stall_memory = memory_cycles;
        s.cycles = issues + memory_cycles;
        clock.start = 54000 + age_ticks;
        return clock.estimate(c, s, 1);
    };
    CHECK(value(63451, 111089, 200*54) == 149.999803);
    CHECK(value(63451, 111090, 200*54) == 778);
    CHECK(value(63451, 111091, 200*54) == 778);
    CHECK(value(599932, 620879, 378*54) == 600);
    CHECK(value(599932, 620880, 378*54) == 600);
    CHECK(value(599932, 620881, 378*54) == 1578);
    CHECK(value(599932, 620880, 378*54-1) == 32401.0/54);
    CHECK(value(599932, 620880, 378*54+1) == 85211.0/54);
    const auto max_issues = ((UINT64_MAX - 10800ull*1000000)/27 - 15807000)/1770;
    CHECK(value(max_issues, 0, 10800) > 0);
    for (auto counts : {std::pair<uint64_t, uint64_t>{max_issues+1, 0}, {1, UINT64_MAX-1},
                        {UINT64_MAX, 1}, {0, 1}}) {
        bool rejected = false;
        try { value(counts.first, counts.second, 10800); } catch (const std::runtime_error &) { rejected = true; }
        CHECK(rejected);
    }
    value(1, 1, 10800);
    clock.u2_us++;
    bool failed = false;
    try { clock.estimate(c, s, 1); } catch (const std::runtime_error &) { failed = true; }
    CHECK(failed);
    c.compute_ps++;
    CHECK(!EntryClock::supports(c));
}
} // namespace

int main() {
    lines();
    replacement();
    pipeline();
    sessions();
    synchronous();
    entry_phase();
    std::puts("PASS V3D timing hand calculations, cache, bandwidth, dependencies and reset");
}
