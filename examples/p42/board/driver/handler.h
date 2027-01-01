/* Included once by the disposable g2dd translation unit. */
#include "p42.h"
static pthread_key_t p42_slot;
static int p42_ready;
static uint64_t p42_id;

struct p42_record *p42_current(void) {
    return p42_ready ? pthread_getspecific(p42_slot) : NULL;
}

static void p42_begin(struct p42_record *r) {
    r->enter = p42_read(r);
    r->request = __atomic_add_fetch(&p42_id, 1, __ATOMIC_RELAXED);
    if (!p42_ready || pthread_setspecific(p42_slot, r)) r->clock_error = 1;
}

static void p42_finish(struct p42_record *r, int rc) {
    r->exit = p42_read(r);
    if (p42_ready && pthread_setspecific(p42_slot, NULL)) r->clock_error = 1;
    /* No formatting, allocation or output inside the CSD wait loop. */
    int complete = !rc && r->reason && r->post_end && !r->clock_error;
    typedef unsigned long long wide;
#define REL(field) ((wide)(r->field ? r->field-r->enter : 0))
    slog("P42 %llu %u %d %d %u %u %u %u %u %u "
         "%llu %llu %llu %llu %llu %llu %llu %llu %llu %llu\n",
         (wide)r->request, kernel_tic_fine_hz(), rc, complete, r->clock_error,
         r->irq, r->reason, r->polls, r->yields, r->parks,
         REL(lock), REL(pre_end), REL(cfg_before), REL(cfg_after),
         REL(last_before), REL(done_after), REL(post_begin), REL(post_end),
         REL(exit), (wide)r->wait_ticks);
#undef REL
}
