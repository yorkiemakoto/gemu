#include <gemu/mmio.h>
#include <gemu/timing.h>
#include <gemu/trace.hpp>

#include <algorithm>
#include <bit>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>

namespace {
using namespace gpuemu::v3d;

#define CHECK(expr) do { if (!(expr)) { \
    std::fprintf(stderr, "line %d: %s (%s)\n", __LINE__, #expr, gemu_last_error()); \
    std::exit(1); \
} } while (0)
#define OK(expr) CHECK((expr) == GEMU_OK)

// Independent offsets/fields from the EwokOS 122943194 driver. The RAM
// callbacks see only physical addresses. No GEMU mappings or expected bytes.
constexpr uint64_t ram_base = 0x2a0000000ull;
constexpr unsigned page = 4096, table = 4 << 20;
constexpr uint32_t ctl = 0x060d0c01, done = 1 << 6;
constexpr unsigned core = 0x8000, cfg0 = core + 0x930;
constexpr uint32_t code = 0x17000fe0, uniforms = 0x24100ff0;
constexpr uint32_t a = 0x32102000, b = 0x42204000, output = 0x50306800;
constexpr unsigned count = 1003, words = 1024, guard = 0xdeadbeef;
using Words = std::vector<uint32_t>;

constexpr unsigned frame(unsigned n) { return table + n * page; }
constexpr uint32_t pfn(unsigned n) { return uint32_t((ram_base + frame(n)) >> 12); }
constexpr uint32_t valid = 1 << 28, writable = 1 << 29;

struct Event {
    gemu_irq line;
    int level;
    unsigned sequence, stores;
};

struct Ram {
    Words data = Words(frame(32) / 4, 0);
    std::array<unsigned, 32> reads{}, writes{};
    unsigned sequence = 0, last_write = 0, stores = 0, walks = 0;
    uint64_t fail_read = 0, fail_write = 0;
    unsigned failed = 0;
    std::vector<Event> events;
    std::vector<uint64_t> transfers;
    std::string error;
    gemu_mmio *dev = nullptr;

    Ram() {
        gemu_bus bus = {this, read_dma, write_dma, irq, report};
        OK(gemu_mmio_create(&bus, &dev));
    }
    ~Ram() { gemu_mmio_destroy(dev); }
    Ram(const Ram &) = delete;
    Ram &operator=(const Ram &) = delete;

    static int read_dma(void *user, uint64_t pa, void *dst, size_t bytes) {
        auto &r = *static_cast<Ram *>(user);
        const auto offset = pa - ram_base;
        r.transfers.push_back(pa);
        ++r.sequence;
        if (pa == r.fail_read) { ++r.failed; return -1; }
        if (bytes != 4 || offset % 4 || offset >= r.data.size() * 4) return -1;
        if (offset < table) ++r.walks;
        else ++r.reads[(offset - table) / page];
        std::memcpy(dst, &r.data[offset / 4], bytes);
        return 0;
    }

    static int write_dma(void *user, uint64_t pa, const void *src, size_t bytes) {
        auto &r = *static_cast<Ram *>(user);
        const auto offset = pa - ram_base;
        r.transfers.push_back(pa | (1ull << 63));
        ++r.sequence;
        if (pa == r.fail_write) { ++r.failed; return -1; }
        if (bytes != 4 || offset % 4 || offset < table || offset >= r.data.size() * 4) return -1;
        ++r.writes[(offset - table) / page];
        std::memcpy(&r.data[offset / 4], src, bytes);
        r.last_write = r.sequence;
        ++r.stores;
        return 0;
    }

    static void irq(void *user, gemu_irq line, int level) {
        auto &r = *static_cast<Ram *>(user);
        r.events.push_back({line, level, ++r.sequence, r.stores});
    }

    static void report(void *user, gemu_status, const char *message) {
        static_cast<Ram *>(user)->error = message;
    }

    void expect_event(size_t index, gemu_irq line, int level, unsigned expected_stores) const {
        CHECK(events.size() == index + 1);
        const auto &e = events[index];
        CHECK(e.line == line && e.level == level && e.stores == expected_stores);
        CHECK(e.sequence > last_write);
    }

    uint32_t read(unsigned offset) const {
        uint32_t value;
        OK(gemu_mmio_read(dev, offset, 4, &value));
        return value;
    }
    void write(unsigned offset, uint32_t value) { OK(gemu_mmio_write(dev, offset, 4, value)); }
    gemu_mmio_info info() const {
        gemu_mmio_info result;
        OK(gemu_mmio_query(dev, &result));
        return result;
    }
    uint32_t &pte(uint32_t va) { return data[va >> 12]; }
    uint32_t *at(unsigned offset) { return data.data() + offset / 4; }

    void invalidate() {
        write(0x1000, 3);
        CHECK(read(0x1000) == 1);
        write(0x1200, read(0x1200) | 4);
        CHECK(read(0x1200) == ctl);
    }

    void init() {
        CHECK(read(8) == 0x42554856);
        write(0x30c00, 1 << 29);
        CHECK(!(read(0x30c00) & 15));
        write(0x30800, 4);
        CHECK(!(read(0x30800) & 15));
        write(0, 15);
        // PM_GRAFX belongs to the host platform. Simulate block reset here.
        OK(gemu_mmio_reset(dev));
        CHECK((read(0x14) >> 8 & 255) == 10);
        CHECK((read(core + 4) >> 4 & 15) * (read(core + 4) >> 8 & 15) == 12);
        CHECK((read(0x1238) >> 4 & 15) >= 2);
        write(0x1204, uint32_t(ram_base >> 12));
        write(0x1230, 0x80000000u | pfn(31));
        write(0x1200, ctl);
        write(0x1000, 1);
        invalidate();
        write(core + 0x20, 5);
        write(core + 0x60, UINT32_MAX);
        write(core + 0x58, UINT32_MAX);
        CHECK(read(core + 0x5c) & done);
    }

    void range(uint32_t lo, uint32_t hi, bool clean) {
        if (clean) {
            write(core + 0x30, 256);
            CHECK(!(read(core + 0x30) & 256));
        }
        write(core + 0x34, lo & ~63u);
        write(core + 0x38, (hi + 63) & ~63u);
        write(core + 0x30, clean ? 5 : 1);
        CHECK(!(read(core + 0x30) & 1));
        if (!clean) write(core + 0x24, 0x0f0f0f0f);
    }

    void setup(const Dispatch &d) {
        CHECK(d.entry == "pair_add" && d.buffers.size() == 3 && d.uniforms.size() == 8);
        CHECK(d.csd.cfg[0] == 0x80000 && d.csd.cfg[3] == 0x7180 && d.csd.cfg[4] == 64);
        CHECK((d.csd.cfg[5] & 7) == 5 && d.uniforms[3] == count);
        for (auto &bo : d.buffers) CHECK(bo.before.size() == words);
        CHECK(d.uniforms[5] == d.buffers[0].address + 4 &&
              d.uniforms[6] == d.buffers[1].address && d.uniforms[7] == d.buffers[2].address);
        // Code, uniforms and stores all cross discontiguous physical frames.
        // Manually scatter the fixture, independent of the device walker.
        pte(code) = valid | pfn(17);
        pte(code + page) = valid | pfn(3);
        pte(uniforms) = valid | pfn(5);
        pte(uniforms + page) = valid | pfn(20);
        pte(a) = valid | pfn(11);
        pte(b) = valid | pfn(23);
        pte(output) = valid | writable | pfn(14);
        pte(output + page) = valid | writable | pfn(7);
        CHECK(d.code.size() > 4 && d.code.size() <= 512);
        std::memcpy(at(frame(18) - 32), d.code.data(), 32);
        std::memcpy(at(frame(3)), d.code.data() + 4, d.code.size() * 8 - 32);
        std::copy_n(d.uniforms.data(), 4, at(frame(6) - 16));
        at(frame(20))[0] = d.uniforms[4];
        at(frame(20))[1] = a + 4;
        at(frame(20))[2] = b;
        at(frame(20))[3] = output;
        std::copy_n(d.buffers[0].before.data(), words, at(frame(11)));
        std::copy_n(d.buffers[1].before.data(), words, at(frame(23)));
        auto initial = d.buffers[2].before.data();
        CHECK(std::all_of(initial, initial + words, [](auto x) { return x == guard; }));
        std::copy_n(initial, 512, at(frame(14) + 2048));
        std::copy_n(initial + 512, 512, at(frame(7)));
        pte(0x60000000) = valid | pfn(9);
        at(frame(9))[0] = d.uniforms[3];
        at(frame(9))[1] = d.uniforms[2];
    }

    uint64_t submit(const Dispatch &d, bool unmask = true, uint32_t batches = 64,
                    uint32_t uniform_va = uniforms) {
        range(uniforms, uniforms + 32, false);
        range(0x60000000, 0x60000008, false); // original scalar argument staging
        range(a, output + page, false);
        CHECK(!(read(core + 0x900) & 15));
        write(core + 0x58, done);
        if (unmask) write(core + 0x64, done);
        const uint32_t cfg[] = {d.csd.cfg[0], d.csd.cfg[1], d.csd.cfg[2],
            d.csd.cfg[3] | (7u << 20), batches, code | (d.csd.cfg[5] & 7), uniform_va, 0};
        const auto before = sequence;
        for (unsigned i = 1; i <= 7; ++i) write(cfg0 + 4 * i, cfg[i]);
        CHECK(!(read(core + 0x900) & 15));
        write(cfg0, cfg[0]);
        CHECK((read(core + 0x900) & 15) == 1 && info().state == GEMU_MMIO_QUEUED);
        CHECK(sequence == before && !info().steps);
        return info().submission;
    }

    void acknowledge() {
        CHECK(read(core + 0x50) == done);
        write(core + 0x58, done);
        CHECK(!read(core + 0x50));
        write(core + 0x60, done);
        range(a, output + page, true);
        CHECK(!(read(0x1200) & 0x08101000));
    }

    unsigned result_offset(unsigned i, unsigned second = 7) const {
        return i < 512 ? frame(14) + 2048 + 4 * i : frame(second) + 4 * (i - 512);
    }

    Words actual(unsigned second = 7) const {
        Words result(words);
        for (unsigned i = 0; i < words; ++i) result[i] = data[result_offset(i, second) / 4];
        return result;
    }
};

Words reference(const Words &before) {
    Words result(words, guard);
    for (unsigned i = 0; i < count; ++i) {
        const double x = std::bit_cast<float>(before[frame(11) / 4 + i + 1]);
        const double y = std::bit_cast<float>(before[frame(23) / 4 + i]);
        result[i] = std::bit_cast<uint32_t>(float(x + y));
    }
    return result;
}

// Only the pre-dispatch half of the capture reaches the machine.
Words run_pair(const Dispatch &d) {
    Ram r;
    r.init();
    r.setup(d);
    Words before = r.data;
    const auto id = r.submit(d);
    r.write(cfg0 + 24, 0); // staging is independent of the accepted snapshot
    CHECK(r.read(core + 0x970) == uniforms && !r.read(cfg0 + 24));
    CHECK(gemu_mmio_write(r.dev, cfg0, 4, 0) == GEMU_INVALID_ARGUMENT);
    OK(gemu_mmio_step(r.dev, id, 1));
    CHECK(r.info().steps == 1 && (r.read(core + 0x900) & 15) == 6);
    CHECK(!r.stores && r.events.empty());
    // Drive bounded slices from the host. No completion register polling.
    for (unsigned i = 0; i < 34; ++i) OK(gemu_mmio_step(r.dev, id, 61));
    CHECK(r.events.empty() && r.info().steps == 2075);
    OK(gemu_mmio_step(r.dev, id, 24));
    r.expect_event(0, GEMU_IRQ_CORE0, 1, count);
    CHECK(r.info().waves == 64 && r.info().steps == 2099 && r.info().state == GEMU_MMIO_COMPLETE);
    CHECK(r.read(core + 0x900) == 16 && !r.read(core + 0x968));
    CHECK(r.walks >= 8 && r.reads[17] && r.reads[3] && r.reads[5] && r.reads[20]);
    CHECK(r.reads[11] == count && r.reads[23] == count);
    CHECK(r.writes[14] == 512 && r.writes[7] == count - 512);
    r.acknowledge();
    r.expect_event(1, GEMU_IRQ_CORE0, 0, count);
    auto first = r.actual();
    CHECK(first == reference(before));
    for (unsigned i = 0; i < count; ++i) before[r.result_offset(i) / 4] = first[i];
    CHECK(before == r.data); // includes guards, holes, table, inputs and code

    // Same CFG0..7 and same uniform VA. Only the input words change.
    for (unsigned i = 0; i < count; ++i)
        r.at(frame(23))[i] = std::bit_cast<uint32_t>(float(i + 11) / 16);
    const auto second = r.submit(d);
    CHECK(second != id && r.read(core + 0x96c) == (code | 5) && r.read(core + 0x970) == uniforms);
    OK(gemu_mmio_step(r.dev, id, 4096));
    CHECK(!r.info().steps && r.events.size() == 2);
    OK(gemu_mmio_step(r.dev, second, 2098));
    CHECK(r.events.size() == 2 && !r.read(core + 0x50));
    OK(gemu_mmio_step(r.dev, second, 1));
    r.expect_event(2, GEMU_IRQ_CORE0, 1, 2 * count);
    CHECK(r.reads[23] == 2 * count && r.read(core + 0x900) == 32);
    CHECK(r.actual() == reference(r.data) && r.actual() != first);
    r.acknowledge();
    r.expect_event(3, GEMU_IRQ_CORE0, 0, 2 * count);
    return first;
}

void interrupts(const Dispatch &d) {
    Ram r;
    r.init();
    r.setup(d);
    const auto id = r.submit(d, false);
    OK(gemu_mmio_step(r.dev, id, 5000));
    CHECK(r.events.empty() && r.stores == count && r.read(core + 0x50) == done);
    CHECK(r.actual() == reference(r.data));
    r.write(0x64, done); // wrong bank
    CHECK(r.events.empty());
    r.write(core + 0x64, done);
    r.expect_event(0, GEMU_IRQ_CORE0, 1, count);
    r.write(core + 0x64, done);
    r.write(core + 0x58, 1);
    CHECK(r.read(core + 0x50) == done && r.events.size() == 1);
    r.write(core + 0x60, done);
    r.expect_event(1, GEMU_IRQ_CORE0, 0, count);
    r.write(core + 0x64, done);
    r.expect_event(2, GEMU_IRQ_CORE0, 1, count);
    r.acknowledge();
    r.expect_event(3, GEMU_IRQ_CORE0, 0, count);
    r.write(core + 0x58, done);
    r.write(core + 0x64, done);
    OK(gemu_mmio_step(r.dev, id, 10000));
    CHECK(r.events.size() == 4 && r.stores == count);

    // Pending completions coalesce until the guest acknowledges the line.
    OK(gemu_mmio_step(r.dev, r.submit(d), 4096));
    r.expect_event(4, GEMU_IRQ_CORE0, 1, 2 * count);
    r.write(cfg0, d.csd.cfg[0]);
    OK(gemu_mmio_step(r.dev, r.info().submission, 4096));
    CHECK(r.events.size() == 5 && r.stores == 3 * count && r.read(core + 0x900) == 48);
    r.acknowledge();
    r.expect_event(5, GEMU_IRQ_CORE0, 0, 3 * count);

    // A disabled MMU interrupt records the fault in CTL alone.
    r.pte(a) = 0;
    r.invalidate();
    r.write(0x64, 16);
    r.write(0x1200, ctl & ~(1u << 18));
    CHECK(gemu_mmio_step(r.dev, r.submit(d), 4096) == GEMU_MEMORY_FAULT);
    CHECK((r.read(0x1200) & (1u << 20)) && !r.read(0x50) && r.events.size() == 6);
}

void reset(const Dispatch &d) {
    Ram r;
    r.init();
    r.setup(d);
    auto id = r.submit(d);
    OK(gemu_mmio_step(r.dev, id, 500));
    CHECK(r.stores && r.stores < count && r.events.empty());
    const auto partial = r.data;
    const auto sequence = r.sequence;
    OK(gemu_mmio_reset(r.dev));
    OK(gemu_mmio_step(r.dev, id, 4096));
    CHECK(r.info().state == GEMU_MMIO_IDLE && !r.read(core + 0x900));
    CHECK(!r.read(0x1200) && !r.read(0x1204) && !r.read(core + 0x50));
    CHECK(r.data == partial && r.sequence == sequence);
    r.init();
    auto fresh = r.submit(d);
    CHECK(id != fresh);
    OK(gemu_mmio_step(r.dev, id, 4096));
    CHECK(r.data == partial && r.sequence == sequence);
    OK(gemu_mmio_step(r.dev, fresh, 4096));
    CHECK(r.actual() == reference(r.data) && r.events.size() == 1);
    OK(gemu_mmio_reset(r.dev));
    r.expect_event(1, GEMU_IRQ_CORE0, 0, r.stores);
    CHECK(!r.read(core + 0x50) && (r.read(core + 0x5c) & done));
}

void page_fault(const Dispatch &d, bool readonly) {
    Ram r;
    r.init();
    r.setup(d);
    // Warm translations first. Then revoke the second page and invalidate.
    OK(gemu_mmio_step(r.dev, r.submit(d), 4096));
    r.acknowledge();
    r.setup(d);
    r.pte(output + page) = readonly ? valid | pfn(7) : 0;
    r.invalidate();
    const auto mask = readonly ? 32u : 16u;
    const auto fault = readonly ? 0x1000u : 0x100000u;
    r.write(0x64, mask);
    auto before = r.data;
    auto id = r.submit(d);
    CHECK(gemu_mmio_step(r.dev, id, 4096) == GEMU_MEMORY_FAULT);
    CHECK(r.info().state == GEMU_MMIO_FAULT && r.info().status == GEMU_MEMORY_FAULT);
    CHECK(r.error == r.info().error && r.error.find("VA=0x50307000") != std::string::npos);
    CHECK(r.error.find(readonly ? "read-only" : "invalid PTE") != std::string::npos);
    CHECK(r.error.find("pc=25") != std::string::npos);
    CHECK(r.read(0x1200) == (ctl | fault) && r.read(0x50) == mask);
    CHECK(r.read(0x1234) == 0x5030700 && r.read(0x122c) < 0x30);
    CHECK(!r.read(core + 0x50) && r.read(core + 0x900) == 16);
    r.expect_event(2, GEMU_IRQ_HUB, 1, count + 512);
    auto expected = reference(before);
    for (unsigned i = 0; i < 512; ++i) before[r.result_offset(i) / 4] = expected[i];
    CHECK(before == r.data);
    std::printf("PASS contained %s\n", r.error.c_str());

    r.write(0x1200, r.read(0x1200));
    CHECK(r.read(0x1200) == ctl && r.read(0x50) == mask);
    r.write(0x58, mask);
    r.expect_event(3, GEMU_IRQ_HUB, 0, count + 512);
    CHECK(!r.read(0x50));

    // Redirect the same VA to a fresh frame. The abandoned frame stays intact.
    r.pte(output + page) = valid | writable | pfn(26);
    std::fill_n(r.at(frame(26)), 512, guard);
    r.invalidate();
    OK(gemu_mmio_step(r.dev, r.submit(d), 4096));
    CHECK(r.actual(26) == expected && r.writes[26] == count - 512);
    CHECK(std::equal(r.at(frame(7)), r.at(frame(8)), before.data() + frame(7) / 4));
    r.expect_event(4, GEMU_IRQ_CORE0, 1, 2 * count + 512);
}

void dma_faults(const Dispatch &d) {
    Ram r;
    for (auto offset : {4 * (code >> 12), frame(18) - 32, frame(20), frame(11) + 4,
                        frame(14) + 2048}) {
        r.init();
        r.setup(d);
        r.fail_read = r.fail_write = ram_base + offset;
        r.failed = 0;
        const auto before = r.data;
        const auto id = r.submit(d);
        CHECK(gemu_mmio_step(r.dev, id, 4096) == GEMU_MEMORY_FAULT);
        CHECK(r.error.find("DMA") != std::string::npos && r.error.find("PA=0x2") != std::string::npos);
        CHECK(r.info().state == GEMU_MMIO_FAULT && !r.read(core + 0x50));
        OK(gemu_mmio_step(r.dev, id, 4096));
        CHECK(r.failed == 1 && r.events.empty() && !r.stores && before == r.data);
    }
    r.fail_read = r.fail_write = 0;
    r.init();
    r.pte(code) |= 1 << 24;
    CHECK(gemu_mmio_step(r.dev, r.submit(d), 4096) == GEMU_MEMORY_FAULT);
    CHECK(r.error.find("PFN") != std::string::npos && !r.stores);
    r.setup(d);
    r.pte(code) |= 1 << 30;
    CHECK(gemu_mmio_step(r.dev, r.submit(d), 4096) == GEMU_MEMORY_FAULT);
    CHECK(r.error.find("PTE flags") != std::string::npos && !r.stores);
    r.setup(d);
    // Put only the first uniform at the last word of 32-bit VA space.
    // The next pop must not wrap to VA 0, even with a valid page zero.
    r.pte(0xfffffffc) = valid | pfn(18);
    r.pte(0) = valid | pfn(30);
    r.at(frame(19) - 4)[0] = d.uniforms[0];
    CHECK(gemu_mmio_step(r.dev, r.submit(d, true, 64, 0xfffffffc), 2) == GEMU_MEMORY_FAULT);
    CHECK(r.error.find("overflowing GPU VA") != std::string::npos && !r.reads[30]);
    r.init();
    r.setup(d);
    std::fill_n(r.at(frame(18) - 32), 2, 0xffffffffu);
    CHECK(gemu_mmio_step(r.dev, r.submit(d), 4096) == GEMU_INVALID_INSTRUCTION);
    CHECK(!r.stores && r.events.empty());
}

// A polling client sees the latch only at its scheduled reads. The device
// still advances at its own deadlines, including during the final wait.
void completion_window(const Dispatch &d, uint64_t finish) {
    const auto cfg = gemu_timing_default();
    for (uint64_t period : {uint64_t{1}, uint64_t{1000}, finish + 1}) {
        Ram r;
        OK(gemu_mmio_set_timing(r.dev, &cfg));
        r.init();
        r.setup(d);
        const auto id = r.submit(d);
        uint64_t next = 0, last = 0, observed = 0;
        for (uint64_t now = 0; now <= finish + period; ++now) {
            while (next <= now)
                OK(gemu_mmio_advance(r.dev, id, now, 19, &next));
            if (now + 1 == finish)
                CHECK(next == finish && r.events.empty() && !r.read(core + 0x50));
            if (now == finish) r.expect_event(0, GEMU_IRQ_CORE0, 1, count);
            if (!now || now % period) continue;
            if (r.read(core + 0x50) & done) {
                observed = now;
                break;
            }
            last = now;
        }
        gemu_timing_stats stats;
        OK(gemu_mmio_timing(r.dev, &stats));
        CHECK(r.info().state == GEMU_MMIO_COMPLETE && stats.cycles == finish);
        CHECK(observed == last + period && (last == 0) == (period >= finish));
        // With no earlier poll, CFG0 supplies the lower bound. Adding the
        // entire last wait to the device time would exceed the positive read.
        auto inside = [&](uint64_t t) { return last < t && t <= observed; };
        CHECK(inside(stats.cycles) && !inside(stats.cycles + period));
        CHECK(observed - stats.cycles < period);
        std::printf("PASS poll period=%llu DONE=%llu observed=%llu\n",
                    static_cast<unsigned long long>(period), static_cast<unsigned long long>(finish),
                    static_cast<unsigned long long>(observed));
    }
}

void timing(const Dispatch &d) {
    auto cfg = gemu_timing_default();
    Ram plain;
    plain.init();
    plain.setup(d);
    OK(gemu_mmio_step(plain.dev, plain.submit(d), UINT32_MAX));
    uint64_t finish = 0;
    gemu_timing_stats expected{};
    for (auto budget : {1u, 19u, UINT32_MAX}) {
        Ram r;
        OK(gemu_mmio_set_timing(r.dev, &cfg));
        r.init(); // resets preserve timing
        r.setup(d);
        auto id = r.submit(d);
        CHECK(gemu_mmio_set_timing(r.dev, nullptr) == GEMU_INVALID_ARGUMENT);
        CHECK(gemu_mmio_step(r.dev, id, 100) == GEMU_INVALID_ARGUMENT);
        uint64_t next = 0;
        CHECK(gemu_mmio_advance(r.dev, id, 0, 0, &next) == GEMU_INVALID_ARGUMENT);
        CHECK(gemu_mmio_advance(r.dev, id, 0, 1, nullptr) == GEMU_INVALID_ARGUMENT);
        OK(gemu_mmio_advance(r.dev, id + 1, UINT64_MAX, budget, &next));
        CHECK(next == UINT64_MAX && !r.sequence);
        uint64_t now = 0;
        for (;;) {
            const auto issued = r.info().steps;
            OK(gemu_mmio_advance(r.dev, id, now, budget, &next));
            CHECK(r.info().steps - issued <= budget);
            if (next == UINT64_MAX) break;
            CHECK(r.events.empty() && r.info().state == GEMU_MMIO_RUNNING && !r.read(core + 0x50));
            CHECK(!finish || next <= finish);
            if (budget == 1) {
                CHECK(next > now);
                const auto sequence = r.sequence;
                uint64_t same;
                OK(gemu_mmio_advance(r.dev, id, next - 1, budget, &same));
                CHECK(next == same && r.sequence == sequence && r.events.empty());
                now = next;
            } else if (now < finish - 1) {
                now = finish - 1;
            } else if (next > now) {
                CHECK(now + 1 == next && r.info().steps == 2099);
                now = next;
            }
        }
        gemu_timing_stats s;
        OK(gemu_mmio_timing(r.dev, &s));
        CHECK(s.cycles == now && s.issue_cycles == 2099 && s.stores == count && s.loads == count * 2);
        if (!finish) { expected = s; finish = now; }
        CHECK(finish == now && !std::memcmp(&s, &expected, sizeof s));
        CHECK(r.info().state == GEMU_MMIO_COMPLETE && r.read(core + 0x900) == 16);
        CHECK(r.transfers == plain.transfers && r.data == plain.data);
        OK(gemu_mmio_advance(r.dev, id, 0, budget, &next));
        CHECK(next == UINT64_MAX && r.transfers == plain.transfers);
        r.expect_event(0, GEMU_IRQ_CORE0, 1, count);
    }
    completion_window(d, finish);
    Ram r;
    r.init();
    r.setup(d);
    cfg.line_bytes = 6;
    CHECK(gemu_mmio_set_timing(r.dev, &cfg) == GEMU_INVALID_ARGUMENT);
    cfg = gemu_timing_default();
    OK(gemu_mmio_set_timing(r.dev, &cfg));
    const auto id = r.submit(d);
    uint64_t next;
    OK(gemu_mmio_advance(r.dev, id, finish / 2, UINT32_MAX, &next));
    CHECK(next > finish / 2 && next <= finish && r.stores && r.stores < count);
    CHECK(gemu_mmio_advance(r.dev, id, 1, 2, &next) == GEMU_INVALID_ARGUMENT);
    const auto before = r.data;
    OK(gemu_mmio_reset(r.dev));
    gemu_timing_stats cleared;
    OK(gemu_mmio_timing(r.dev, &cleared));
    CHECK(!cleared.cycles && !cleared.transactions);
    OK(gemu_mmio_advance(r.dev, id, UINT64_MAX, 1, &next));
    CHECK(next == UINT64_MAX && before == r.data && r.events.empty());
    r.init();
    r.setup(d);
    r.fail_write = ram_base + frame(14) + 2048;
    auto fresh = r.submit(d);
    OK(gemu_mmio_advance(r.dev, id, UINT64_MAX, UINT32_MAX, &next));
    CHECK(next == UINT64_MAX && !r.info().steps);
    CHECK(gemu_mmio_advance(r.dev, fresh, finish, UINT32_MAX, &next) == GEMU_MEMORY_FAULT);
    CHECK(next == UINT64_MAX && r.failed == 1 && r.info().state == GEMU_MMIO_FAULT);
    OK(gemu_mmio_advance(r.dev, fresh, UINT64_MAX, UINT32_MAX, &next));
    CHECK(next == UINT64_MAX && r.failed == 1 && r.events.empty());
    OK(gemu_mmio_set_timing(r.dev, nullptr));
    CHECK(gemu_mmio_timing(r.dev, &cleared) == GEMU_INVALID_ARGUMENT);
    CHECK(gemu_mmio_advance(r.dev, fresh, 0, 1, &next) == GEMU_INVALID_ARGUMENT);
    std::printf("PASS timed MMIO cycles=%llu DMA identical at three budgets\n",
                static_cast<unsigned long long>(finish));
}

void timed_packets(const Dispatch &d) {
    constexpr uint64_t nop = 0x38003186bb03f000, sw = 0x38203186bb03f000;
    constexpr uint64_t eidx = 0x39816184bb03f002, rmw = 0x3800318df903f143;
    constexpr uint64_t response = 0x38833186bb03f000;
    auto cfg = gemu_timing_default();
    for (bool atomic : {true, false}) {
        Ram r;
        OK(gemu_mmio_set_timing(r.dev, &cfg));
        for (bool cancel : {true, false}) {
            r.init();
            r.setup(d);
            // RMW all lanes to one word, or issue a store on the last delay slot.
            const uint64_t increment[] = {eidx, rmw, response, sw, sw, nop, sw, nop, nop};
            const uint64_t store[] = {eidx, sw, sw, nop, sw, 0x3800318bf903f103, 0x3800318cf903f143};
            const auto *program = atomic ? increment : store;
            std::memcpy(r.at(frame(18) - 32), program, 32);
            std::memcpy(r.at(frame(3)), program + 4, (atomic ? sizeof increment : sizeof store) - 32);
            r.at(frame(6) - 16)[0] = output;
            r.at(frame(6) - 16)[1] = 0xffffffc7;
            r.write(core + 0x64, done);
            uint32_t regs[] = {1 << 16, 1 << 16, 1 << 16, 0x110, 1, code | 5, uniforms, 0};
            for (unsigned i = 1; i < 8; ++i) r.write(cfg0 + i * 4, regs[i]);
            r.write(cfg0, regs[0]);
            const auto id = r.info().submission;
            uint64_t next;
            OK(gemu_mmio_advance(r.dev, id, 50, 64, &next));
            CHECK(next > 100 && next < 300 && r.stores == 0 && r.events.empty());
            if (cancel) {
                r.write(GEMU_V3D_SMS, 4);
                OK(gemu_mmio_advance(r.dev, id, 1000, 64, &next));
                CHECK(next == UINT64_MAX && !r.stores && r.events.empty());
            } else {
                const auto drain = next;
                OK(gemu_mmio_advance(r.dev, id, drain - 1, 1, &next));
                CHECK(next == drain && !r.stores);
                OK(gemu_mmio_advance(r.dev, id, drain, 1, &next));
                CHECK(r.stores == 16 && r.actual()[0] == (atomic ? guard + 16 : 15u));
                if (atomic) CHECK(r.events.empty() && next == drain);
                OK(gemu_mmio_advance(r.dev, id, 1000, 64, &next));
                CHECK(next == UINT64_MAX && r.info().steps == (atomic ? 9u : 7u));
                r.expect_event(0, GEMU_IRQ_CORE0, 1, 16);
            }
        }
    }
}

void registers(const Dispatch &d) {
    Ram r;
    CHECK(gemu_mmio_create(nullptr, &r.dev) == GEMU_INVALID_ARGUMENT);
    CHECK(gemu_mmio_reset(nullptr) == GEMU_INVALID_ARGUMENT);
    CHECK(gemu_mmio_query(r.dev, nullptr) == GEMU_INVALID_ARGUMENT);
    CHECK(gemu_mmio_read(r.dev, 8, 4, nullptr) == GEMU_INVALID_ARGUMENT);
    CHECK(gemu_mmio_step(r.dev, 1, 0) == GEMU_INVALID_ARGUMENT);
    CHECK((r.read(0xc) & 0xfff) == 0x117 && (r.read(0x10) & 256));
    CHECK(r.read(core) >> 24 == 7 && (r.read(core + 4) & 15) == 1);
    CHECK(!r.read(0x50) && !r.read(core + 0x50));
    uint32_t out = 0xdeadbeef;
    for (auto offset : {UINT64_C(1), UINT64_C(0x904), UINT64_C(0x8904), UINT64_C(0x40000),
                        UINT64_C(0x100000008), UINT64_MAX}) {
        CHECK(gemu_mmio_write(r.dev, offset, 4, 1) == GEMU_INVALID_ARGUMENT);
        CHECK(gemu_mmio_read(r.dev, offset, 4, &out) == GEMU_INVALID_ARGUMENT);
    }
    for (unsigned width : {0u, 1u, 2u, 8u}) {
        CHECK(gemu_mmio_read(r.dev, 8, width, &out) == GEMU_INVALID_ARGUMENT);
        CHECK(gemu_mmio_write(r.dev, cfg0, width, 1) == GEMU_INVALID_ARGUMENT);
    }
    CHECK(out == guard && r.info().state == GEMU_MMIO_IDLE);
    for (unsigned offset : {8u, 0x8050u, 0x8900u, 0x8958u, 0x1238u, 0x1234u})
        CHECK(gemu_mmio_write(r.dev, offset, 4, 1) == GEMU_INVALID_ARGUMENT);
    CHECK(gemu_mmio_write(r.dev, 0x1204, 4, 0xfffc01) == GEMU_INVALID_ARGUMENT);
    CHECK(gemu_mmio_write(r.dev, 0x1200, 4, 0xffffffffu) == GEMU_INVALID_ARGUMENT);
    CHECK(gemu_mmio_write(r.dev, 0x8030, 4, 7) == GEMU_INVALID_ARGUMENT);
    CHECK(gemu_mmio_read(r.dev, 0x8058, 4, &out) == GEMU_INVALID_ARGUMENT);
    r.setup(d);
    CHECK(gemu_mmio_step(r.dev, r.submit(d), 100) == GEMU_MEMORY_FAULT); // MMU disabled
    r.init();
    CHECK(gemu_mmio_step(r.dev, r.submit(d, true, 63), 100) == GEMU_INVALID_ARGUMENT);
    CHECK(r.error.find("batch count") != std::string::npos);
    CHECK(!r.walks && r.events.empty());
}
} // namespace

int main(int argc, char **argv) {
    CHECK(argc == 3);
    std::ifstream file(argv[2], std::ios::binary);
    std::vector<uint8_t> bytes(std::istreambuf_iterator<char>(file), {});
    auto capture = parse_trace(bytes);
    CHECK(capture.hardware && capture.expected.size() == 1);
    const auto &d = capture.dispatch;
    const std::string test = argv[1];
    if (test == "pair_add") {
        auto result = run_pair(d);
        CHECK(capture.expected[0] == result);
        bytes[bytes.size() - 4 * (words - 997)] ^= 1;
        auto changed = parse_trace(bytes);
        CHECK(changed.expected[0] != result && run_pair(changed.dispatch) == result);
        std::puts("PASS MMIO pair_add Pi=CPU=GEMU bitwise=1003 guards=21 waves=64 steps=2099 "
                  "repeat=changed CORE0_IRQ=1,0,1,0");
    } else if (test == "registers") registers(d);
    else if (test == "irq") interrupts(d);
    else if (test == "reset") reset(d);
    else if (test == "pages") { page_fault(d, false); page_fault(d, true); }
    else if (test == "dma") dma_faults(d);
    else if (test == "timing") timing(d);
    else if (test == "packets") timed_packets(d);
    else return 1;
}
