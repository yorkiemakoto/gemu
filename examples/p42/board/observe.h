/* Bounded, passive Pi 5 observer. There is no V3D initialization or submit here. */
#include <ewoksys/sys.h>
#include <ewoksys/syscall.h>
#include <pthread.h>
#include <unistd.h>

struct clock_pair { uint32_t u1, cnt1, ns, tick_us, cnt2, u2; };
/* Each change retains the previous level's final read and this level's first.
   A later read of the same value extends only its last bracket. */
struct level { uint32_t value, first_a, first_b, last_a, last_b; };
struct signal { uint32_t count; struct level levels[10]; };
struct window {
    uint32_t delay, from, to;
    struct clock_pair pre, post;
    uint32_t initial, final, stale, residual, cfg4, identity, same;
    uint32_t polls, max_gap, overflow;
    struct signal status, latch, l2;
} windows[COUNT(samples)];
static unsigned instrument, clock_only;
static uint64_t base_us;
static unsigned common;

/* Serialize both sides of a Device read. CNTVCT is also kernel_tic_fine_cnt's source. */
static inline uint64_t counter(void) {
    uint64_t t;
    __asm__ volatile("dsb sy; isb; mrs %0, cntvct_el0; isb" : "=r"(t) :: "memory");
    return t;
}
static inline uint32_t stamp(void) { return (uint32_t)(counter()-origin); }

/* Keep one fixed-offset leaf per register, so the linked instructions can be audited.
   User VA in this static client, far above its heap and below SHM/stack/DL. */
#define PRIVATE_VA 0x1000000000ull
#define CORE0_PA   0x1002008000ull
#define READ(name, off) static __attribute__((noinline, used)) uint32_t name(void) { \
    return *(const volatile uint32_t *)(uintptr_t)(PRIVATE_VA + (off)); }
READ(read_status, 0x900)
READ(read_int,    0x050)
READ(read_l2,     0x030)
READ(read_cfg4,   0x968)
READ(read_cfg5,   0x96c)
READ(read_cfg6,   0x970)
#undef READ

static unsigned command, ack, page;
static pthread_t worker;
static uint32_t code, uniform;
static struct { uint32_t code, uniform; } keys[CASES];
static unsigned nkeys;

static int record(struct signal *s, uint32_t value, uint32_t a, uint32_t b) {
    if (!s->count || value != s->levels[s->count-1].value) {
        if (s->count >= COUNT(s->levels)) return -1;
        s->levels[s->count++] = (struct level){value,a,b,a,b};
    } else {
        struct level *p = &s->levels[s->count-1];
        p->last_a = a;
        p->last_b = b;
    }
    return 0;
}

static void watch(struct window *w, unsigned ticket) {
    uint32_t last = stamp();
    uint32_t stop = last + 5400000u;
    code = uniform = 0;
    while (__atomic_load_n(&command, __ATOMIC_ACQUIRE) == ticket) {
        uint32_t a = stamp();
        if (a >= stop || w->polls >= 1000000) {
            w->overflow |= 1;
            break;
        }
        ++w->polls;
        uint32_t status = read_status();
        uint32_t b = stamp();
        uint32_t latch = read_int() & 64u;
        uint32_t c = stamp();
        uint32_t l2 = read_l2() & 263u;
        uint32_t d = stamp();
        if (record(&w->status, status, a, b)) w->overflow |= 2;
        if (record(&w->latch, latch, b, c)) w->overflow |= 4;
        if (record(&w->l2, l2, c, d)) w->overflow |= 8;
        if (!code && (status & 0x400u)) {
            code = read_cfg5();
            uniform = read_cfg6();
        }
        if (d-last > w->max_gap) w->max_gap = d-last;
        last = d;
    }
}

static void *observe(void *arg) {
    for (;;) {
        unsigned n = __atomic_load_n(&command, __ATOMIC_ACQUIRE);
        if (n == UINT32_MAX) return NULL;
        n &= 0x7fffffffu;
        if (!n || n == __atomic_load_n(&ack, __ATOMIC_ACQUIRE)) continue;
        watch(&windows[n-1], n);
        while (__atomic_load_n(&command, __ATOMIC_ACQUIRE) == n) {}
        __atomic_store_n(&ack, n, __ATOMIC_RELEASE);
    }
}

static int start_observer(void) {
    sys_info_t si;
    CHECK(sys_get_sys_info(&si));
    REQUIRE(!strcmp(si.machine, "raspberry-pi5-2g") && si.cores >= 2);
    page = si.page_size;
    REQUIRE(page == 4096 || page == 16384);
    REQUIRE(syscall3(SYS_MEM_MAP, PRIVATE_VA, CORE0_PA, page) == PRIVATE_VA);
    CHECK(pthread_create(&worker, NULL, observe, NULL));
    return 0;
}

static int stop_observer(void) {
    __atomic_store_n(&command, UINT32_MAX, __ATOMIC_RELEASE);
    CHECK(pthread_join(worker, NULL));
    CHECK(syscall2(SYS_MEM_UNMAP, PRIVATE_VA, page));
    return 0;
}

static int clocks(struct clock_pair *p) {
    uint64_t u, ns;
    CHECK(kernel_tic(NULL, &u));
    p->u1 = (uint32_t)(u-base_us);
    p->cnt1 = stamp();
    CHECK(kernel_tic_nsec(&ns));
    p->tick_us = kernel_tic_tick_usec();
    p->cnt2 = stamp();
    CHECK(kernel_tic(NULL, &u));
    p->u2 = (uint32_t)(u-base_us);
    /* Store ns relative to u1 to keep ns precise beyond 4 seconds. */
    p->ns = (uint32_t)(ns - (base_us+p->u1)*1000);
    return 0;
}

static int enter(unsigned i) {
    if (!instrument) return 0;
    struct window *w = windows+i;
    if (!clock_only) {
        w->initial = read_status();
        w->stale = read_int() & 64u;
    }
    CHECK(clocks(&w->pre));
    if (!clock_only) __atomic_store_n(&command, i+1, __ATOMIC_RELEASE);
    return 0;
}

static int leave(unsigned i) {
    if (!instrument) return 0;
    struct window *w = windows+i;
    if (!clock_only) __atomic_store_n(&command, (i+1) | 0x80000000u, __ATOMIC_RELEASE);
    CHECK(clocks(&w->post));
    if (clock_only) return 0;
    w->residual = read_int() & 64u;
    w->cfg4 = read_cfg4();
    uint32_t c = read_cfg5(), u = read_cfg6();
    w->final = read_status();
    /* The high stop bit preserves the ticket even for a completely missed call. */
    uint64_t deadline = counter()+5400000;
    while (__atomic_load_n(&ack, __ATOMIC_ACQUIRE) != i+1) {
        if (counter() > deadline) return 1;
    }
    w->same = code == c && uniform == u && c && u;
    unsigned k = 0;
    while (k < nkeys && (keys[k].code != c || keys[k].uniform != u)) ++k;
    if (k == nkeys && nkeys < CASES) {
        keys[k].code = c;
        keys[k].uniform = u;
        ++nkeys;
    }
    if (k < nkeys) w->identity = k+1;
    return 0;
}
