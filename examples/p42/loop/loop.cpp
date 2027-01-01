// Optional host experiment, compiled by run.py with the pinned driver.
#include <gemu/timing.h>
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <vector>
#include "host.h"

#define CHECK(e) do { if (!(e)) { \
    std::fprintf(stderr, "loop:%d: %s (%s)\n", __LINE__, #e, gemu_last_error()); \
    std::exit(1); } } while (0)
#define OK(e) CHECK((e) == GEMU_OK)

constexpr unsigned page = 4096, table = 4 << 20, output = table + 2 * page;
constexpr unsigned core0 = GEMU_V3D_CORE0, latch = core0 + GEMU_INT_STS;
constexpr unsigned status_reg = core0 + GEMU_CSD_STATUS, done_bit = GEMU_INT_CSD_DONE;
uint32_t ram[(output + page) / 4];
struct Access {
    uint64_t time;
    unsigned reg, value;
    bool write;
    bool operator==(const Access &) const = default;
};
struct Trial {
    gemu_mmio *dev{};
    uint64_t now = 1000, next = UINT64_MAX, id{}, submit{}, dma{}, done{}, observed{}, ack{};
    uint64_t attempt{}, previous{};
    unsigned writes{}, polls{}, delay{}, cost{}, reason{};
    bool busy{};
    std::vector<Access> log;
} t;

int load(void *, uint64_t pa, void *dst, size_t n) {
    CHECK(n == 4 && pa % 4 == 0 && pa < sizeof ram);
    std::memcpy(dst, ram + pa / 4, n);
    return 0;
}
int store(void *, uint64_t pa, const void *src, size_t n) {
    CHECK(!t.done && n == 4 && pa % 4 == 0 && pa >= output + 64 && pa < output + 192);
    std::memcpy(ram + pa / 4, src, n);
    ++t.writes;
    t.dma = t.now;
    return 0;
}
unsigned read_reg(unsigned off) {
    uint32_t v;
    OK(gemu_mmio_read(t.dev, off, 4, &v));
    return v;
}

// Only device deadlines drive DMA and DONE, even across a long CPU sleep.
void tick(uint64_t cycles) {
    const auto end = t.now + cycles;
    while (t.next <= end) {
        t.now = t.next;
        uint64_t next;
        OK(gemu_mmio_advance(t.dev, t.id, t.now - t.submit, 19, &next));
        if (next == UINT64_MAX) {
            gemu_timing_stats stats;
            gemu_mmio_info info;
            OK(gemu_mmio_query(t.dev, &info));
            CHECK(info.state == GEMU_MMIO_COMPLETE && info.submission == t.id);
            OK(gemu_mmio_timing(t.dev, &stats));
            CHECK(t.writes == 32 && stats.stores == 32 && t.dma <= t.now);
            CHECK(stats.cycles == t.now - t.submit && read_reg(latch) == done_bit);
            t.done = t.now;
        } else CHECK(!read_reg(latch));
        t.next = next == UINT64_MAX ? next : t.submit + next;
    }
    t.now = end;
}
int kernel_tic_fine_cnt(uint64_t *v) { tick(t.cost); *v = t.now; return 0; }
int kernel_tic_nsec(uint64_t *v) { tick(1); *v = t.now; return 0; }
#include "p42.h"
p42_record *record;
p42_record *p42_current() { return record; }

// Word-indexed register proxies. No shadow registers or synthesized readbacks.
struct Register {
    unsigned off;
    Register &operator=(const Register &) = delete;
    operator uint32_t() const {
        bool poll = t.submit && !t.observed && (off == latch || off == status_reg);
        if (poll && off == latch) {
            t.previous = t.attempt;
            t.attempt = t.now;
        }
        if (poll && !t.polls) tick(t.delay);
        tick(1);
        unsigned value = read_reg(off);
        t.log.push_back({t.now, off, value, false});
        if (poll) {
            ++t.polls;
            if (off == status_reg && (value & CSD_STATUS_BUSY_MASK)) t.busy = true;
            if (off == latch && (value & done_bit)) t.reason = P42_LATCH;
            if (off == status_reg && !(value & CSD_STATUS_BUSY_MASK) && t.busy) t.reason = P42_IDLE;
            if (t.reason) t.observed = t.now;
        }
        tick(1);
        return value;
    }
    void operator=(uint32_t value) const {
        tick(1);
        t.log.push_back({t.now, off, value, true});
        OK(gemu_mmio_write(t.dev, off, 4, value));
        if (off == core0 + GEMU_CSD_QUEUED_CFG0) {
            gemu_mmio_info info;
            OK(gemu_mmio_query(t.dev, &info));
            CHECK(!t.submit && info.state == GEMU_MMIO_QUEUED && !read_reg(latch));
            t.id = info.submission;
            t.submit = t.next = t.now;
        }
        if (t.submit && off == core0 + GEMU_INT_CLR) {
            CHECK(t.observed && !t.ack && value == done_bit && !read_reg(latch));
            t.ack = t.now;
        }
    }
};
struct Registers {
    unsigned off;
    Registers operator+(unsigned i) const { return {off + i * 4}; }
    Register operator[](unsigned i) const { return {off + i * 4}; }
} _v3d{};

// One initialized polling client. No OS interrupt delivery or recovery.
static int _ok = 1, _wedged, _trailing_l2t_quirk;
static uint32_t _mmu_va_width = 36, *_mmu_pt = ram, _unif_p, _scratch_p, *_unif, _kcode_p[18];
static v3d_g2d_stats_t _stats;
static std::mutex job_lock;
void g2d_run_lock() { job_lock.lock(); }
void g2d_run_unlock() { job_lock.unlock(); }
[[noreturn]] int unsupported(const char *path) {
    std::fprintf(stderr, "Unsupported in the polling experiment: %s\n", path);
    std::exit(1);
}
#define P42_DSB() tick(1)
#define g2d_poll_hint() tick(1)
#define usleep(us) tick(1000ull * (us))
#define slog(...) std::fprintf(stderr, __VA_ARGS__)
#define thread_get_id() unsupported("IRQ waiter")
#define proc_block_timeout(...) unsupported("IRQ wait")
#define g2d_csd_irq_off() unsupported("IRQ retirement")
#define v3d_g2d_mark_wedged(...) unsupported("wedged device")
#define v3d_g2d_recover(...) unsupported("recovery")
#include "helpers.inc"
#include "plain.hpp"
#include "staged.hpp"

void setup() {
    // Two EIDX + SHL + TMUD + TMUA + TMUWT sequences, then thread end.
    constexpr uint64_t line[] = {0x39816184bb03f002, 0x39e021867c03f102, 0x3800318bf903f103,
                                 0x3800318c3803f146, 0x38002189bb03f00f};
    constexpr uint64_t sw = 0x38203186bb03f000, nop = 0x38003186bb03f000;
    constexpr uint64_t end[] = {sw, sw, nop, sw, nop, nop};
    for (unsigned i = 1; i <= 3; ++i)
        ram[i] = GEMU_PTE_VALID | (table / page + i - 1) | (i == 3 ? GEMU_PTE_WRITABLE : 0);
    auto code = ram + table / 4;
    std::memcpy(code, line, sizeof line);
    std::memcpy(code + 10, line, sizeof line);
    std::memcpy(code + 20, end, sizeof end);
    ram[(table + page) / 4] = 0x3040;
    ram[(table + page) / 4 + 1] = 0x3080;
    std::memset(ram + output / 4, 0xa5, page);
    gemu_bus bus{nullptr, load, store, [](void *, gemu_irq, int) { unsupported("IRQ"); }, nullptr};
    OK(gemu_mmio_create(&bus, &t.dev));
    auto cfg = gemu_timing_default();
    CHECK(cfg.clock_mhz == 1000);
    OK(gemu_mmio_set_timing(t.dev, &cfg));
    OK(gemu_mmio_write(t.dev, GEMU_MMU_PT_PA_BASE, 4, 0));
    OK(gemu_mmio_write(t.dev, GEMU_MMU_CTL, 4, 0x060d0c01));
    OK(gemu_mmio_write(t.dev, GEMU_MMUC_CONTROL, 4, GEMU_MMUC_ENABLE));
}

int main() {
    v3d_g2d_csd_job_t job{};
    job.code_iova = 0x1000;
    job.unif_iova = 0x2000;
    job.unif_span = 8;
    std::fill_n(job.wg_count, 3, 1);
    job.wg_size = 16;
    job.threads = 4;
    job.dst_phy = 0x3040;
    job.dst_span = 128;
    const char *modes[] = {"plain", "off", "zero", "cost2"};
    for (auto scenario : {"spin", "yield", "late"}) {
        const bool yield = !std::strcmp(scenario, "yield"), late = !std::strcmp(scenario, "late");
        const unsigned flags = V3D_G2D_FAILURE_LOCAL | V3D_G2D_MAINT_ALL | V3D_G2D_MAINT_ARGS |
                               (yield ? V3D_G2D_POLL_YIELD : 0);
        std::vector<Access> reference;
        for (unsigned mode = 0; mode < 4; ++mode) {
            t = Trial{};
            setup();
            t.cost = mode == 3 ? 2 : 0;
            t.delay = late ? 300 : 0;
            p42_record r{};
            record = mode >= 2 ? &r : nullptr;
            CHECK((mode ? staged : plain)(&job, flags) == 0);
            if (!mode) reference = t.log;
            else if (!t.cost) CHECK(reference == t.log);
            CHECK(t.submit < t.dma && t.done <= t.observed && t.observed < t.ack && t.ack < t.now);
            CHECK(t.busy != late && t.done - t.submit == 220 && t.dma - t.submit == 213);
            for (unsigned i = 0; i < page / 4; ++i)
                CHECK(ram[output / 4 + i] == (i >= 16 && i < 48 ? i % 16 : 0xa5a5a5a5));
            if (record) {
                CHECK(!r.clock_error && !r.irq && !r.parks && r.reason == t.reason);
                CHECK(r.cfg_before <= t.submit && t.submit <= r.cfg_after);
                CHECK(r.polls == (t.polls + 1) / 2 && (r.last_before == 0) == late);
                CHECK(r.last_before == t.previous && r.done_after == t.observed + 1 + t.cost);
                CHECK((r.last_before ? r.last_before : r.cfg_before) < t.done);
                CHECK(t.observed < r.done_after && r.done_after < t.ack);
                CHECK(t.ack <= r.post_begin && r.post_begin < r.post_end && r.post_end <= t.now);
                CHECK(r.yields == yield && r.wait_ticks == (yield ? 500000 + t.cost : 0));
                CHECK(r.wait_ticks <= r.done_after - r.cfg_after);
                if (yield) CHECK(t.done + r.wait_ticks > t.now);
            }
            auto rel = [](uint64_t a) { return a ? unsigned(a - t.submit) : 0; };
            std::printf("%s %-5s DMA=%u DONE=%u observed=%u return=%u via=%s busy=%d",
                        modes[mode], scenario, rel(t.dma), rel(t.done), rel(t.observed), rel(t.now),
                        t.reason == P42_LATCH ? "latch" : "idle", int(t.busy));
            if (record) std::printf(" last_before=%u done_after=%u wait=%u",
                                    rel(r.last_before), rel(r.done_after), unsigned(r.wait_ticks));
            std::puts("");
            gemu_mmio_destroy(t.dev);
        }
    }
}
