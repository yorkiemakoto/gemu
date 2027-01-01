#ifndef GEMU_P42_RECORD_H
#define GEMU_P42_RECORD_H

#include <stdint.h>
#include <stddef.h>

struct p42_record {
    uint64_t request, enter, lock, pre_end, cfg_before, cfg_after;
    uint64_t last_before, done_after, post_begin, post_end, exit, wait_ticks;
    unsigned irq, reason, polls, yields, parks, clock_error;
};

enum { P42_SEQ=1, P42_LATCH, P42_IDLE, P42_RETIRED, P42_LATE_IDLE, P42_LATE_RETIRED };
extern struct p42_record *p42_current(void);

static inline uint64_t p42_now(void) {
    uint64_t t;
    return kernel_tic_fine_cnt(&t) ? 0 : t;
}
static inline uint64_t p42_read(struct p42_record *r) {
    if (!r) return 0;
    uint64_t t = p42_now();
    if (!t) r->clock_error = 1;
    return t;
}
static inline void p42_done(struct p42_record *r, unsigned reason) {
    if (!r) return;
    r->done_after = p42_read(r);
    r->reason = reason;
}
static inline void p42_wait(struct p42_record *r, uint64_t a, int park) {
    if (!r) return;
    uint64_t b = p42_read(r);
    if (park) ++r->parks;
    else ++r->yields;
    if (b >= a) r->wait_ticks += b-a;
    else r->clock_error = 1;
}
#endif
