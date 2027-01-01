/* Run the same upstream CSD function twice. Only external dependencies are scripted. */
#include <assert.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "host.h"

enum scenario {
    immediate, delayed, busy, irq, retired, late, timeout, bad_job, prep, fault,
    no_clock, scenarios
};
static enum scenario test;
static uint64_t ticks;
static int kernel_tic_fine_cnt(uint64_t *t) {
    *t = ++ticks;
    return test == no_clock ? -1 : 0;
}
static unsigned kernel_tic_fine_hz(void) { return 54000000; }
static void slog(const char *format, ...) {
    if (strncmp(format, "P42 ", 4)) return;
    va_list args;
    va_start(args, format);
    vprintf(format, args);
    va_end(args);
}
#include "handler.h"

struct state {
    uint32_t regs[(V3D_CORE0_OFF+4096)/4];
    v3d_g2d_stats_t stats;
    uint64_t ns;
    unsigned sleeps, blocks, reads, hints, flushes, invalidations, faults, fences;
    int locked;
};
static struct state s;
#define _v3d s.regs
#define _stats s.stats
#define CORE (s.regs + V3D_CORE0_OFF/4)
#define P42_DSB() (++s.fences)
static unsigned _csd_wgs_per_sg = 16, _csd_irq_seq, _csd_irq_miss_run;
static int _ok = 1, _wedged, _csd_irq_waiter, _csd_irq_on;

static volatile uint32_t *v3d_core(void) { ++s.reads; return CORE; }
static uint64_t g2d_now_ns(void) { return s.ns += 100000; }
static void g2d_run_lock(void) { assert(!s.locked); s.locked=1; }
static void g2d_run_unlock(void) { assert(s.locked); s.locked=0; }
static void g2d_uniform_fresh(void) { ++s.invalidations; }
static void g2d_invalidate_caches(void) { ++s.invalidations; }
static void g2d_invalidate_range(uint32_t a, uint32_t b) { assert(b>a); ++s.invalidations; }
static void g2d_flush_l2(void) { ++s.flushes; }
static void g2d_flush_l2_range(uint32_t a, uint32_t b) { assert(b>a); ++s.flushes; }
static void g2d_poll_hint(void) { ++s.hints; }
static int g2d_csd_prepare_launch(const char *owner) { return test == prep; }
static int g2d_csd_retired(uint32_t *cfg) { return test == retired || test == late; }
static int g2d_mmu_check_fault(int a, int b, int n) { ++s.faults; return test == fault; }
static int thread_get_id(void) { return 1; }
static void g2d_csd_irq_off(void) { _csd_irq_on=0; }
void v3d_g2d_mark_wedged(const char *why) { _wedged=1; }
int v3d_g2d_recover(const char *why) { assert(0); return -1; }
static void proc_block_timeout(ewokos_addr_t token, unsigned us) {
    assert(token == CSD_IRQ_TOKEN && us == CSD_IRQ_WAIT_SLICE_US);
    ++s.blocks;
    ticks += 20;
    if (test == irq) ++_csd_irq_seq;
}
static void sleep_fixture(unsigned us) {
    assert(us == 500 && ++s.sleeps <= 10);
    ticks += 10;
    if (test == delayed && s.sleeps == 2) CORE[INT_STS/4] = INT_CSD_DONE;
    if (test == busy) CORE[CSD_STATUS/4] = 0;
}

#define usleep sleep_fixture
#define v3d_g2d_run_csd plain
#include "plain.inc"
#undef v3d_g2d_run_csd
#include "staged.inc"

static int run(int instrument, unsigned size) {
    memset(&s, 0, sizeof(s));
    if (!instrument) ticks = 0;
    _csd_irq_seq = _csd_irq_miss_run = 0;
    _csd_irq_waiter = -1;
    _csd_irq_on = test == irq || test == retired;
    if (test == immediate || test == fault || test == no_clock) CORE[INT_STS/4] = INT_CSD_DONE;
    if (test == busy || test == timeout) CORE[CSD_STATUS/4] = CSD_STATUS_HAVE_CURRENT;
    v3d_g2d_csd_job_t job = {
        .wg_count={3, 1, 1}, .wg_size=test == bad_job ? 0 : size,
        .code_iova=4096, .unif_iova=8192, .unif_span=16, .budget_ms=1,
        .src_phy=16384, .src_span=32, .dst_phy=32768, .dst_span=64,
        .threads=4, .tag=V3D_G2D_TAG_COMPUTE
    };
    unsigned flags = V3D_G2D_MAINT_ALL | V3D_G2D_MAINT_ARGS | V3D_G2D_POLL_YIELD |
                     V3D_G2D_POLL_IRQ | V3D_G2D_FAILURE_LOCAL;
    return instrument ? v3d_g2d_run_csd(&job, flags) : plain(&job, flags);
}

int main(void) {
    p42_ready = !pthread_key_create(&p42_slot, NULL);
    assert(p42_ready);
    for (unsigned size=15; size<=17; ++size) {
        for (test=immediate; test<scenarios; ++test) {
            int want = run(0, size);
            struct state expected = s;
            unsigned misses = _csd_irq_miss_run;
            struct p42_record r = {0};
            ticks = 0;
            p42_begin(&r);
            int got = run(1, size);
            assert(got == want && !_wedged && _csd_irq_waiter == -1);
            assert(misses == _csd_irq_miss_run && !memcmp(&s, &expected, sizeof(s)));
            if (test == timeout || test == prep) assert(got == 1 && !r.done_after);
            else if (test == fault || test == bad_job) assert(got == -1);
            else assert(got == 0);
            if (test == delayed) assert(r.yields == 2 && r.wait_ticks == 22);
            if (test == busy) assert(r.reason == P42_IDLE);
            if (test == irq) assert(r.parks == 1 && r.reason == P42_SEQ);
            if (test == retired) assert(r.reason == P42_RETIRED);
            if (test == late) assert(r.reason == P42_LATE_RETIRED);
            if (test == no_clock) assert(r.clock_error);
            p42_finish(&r, got);
            assert(!p42_current());
        }
    }
    return 0;
}
