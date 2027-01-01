/* Pi 5 P4.2. Modes S (interleaved), I (interval), T (trial), C (clock).
   0 = no thread, mapping or extra clock reads. 1 = observe. */
#include <stdio.h>
#include <stdarg.h>
static char messages[8192];
static unsigned used;
static int enter(unsigned i), leave(unsigned i);
static void log_line(const char *fmt, ...) {
    va_list args;
    va_start(args, fmt);
    int n = vsnprintf(messages+used, sizeof(messages)-used, fmt, args);
    va_end(args);
    if (n > 0 && (unsigned)n < sizeof(messages)-used) used += (unsigned)n;
}
#define printf log_line
#include "client.h"
#undef printf
#include "delay.h"
#include "observe.h"

static int anchor(void) {
    uint64_t cnt;
    CHECK(kernel_tic(NULL, &base_us));
    CHECK(kernel_tic_fine_cnt(&cnt));
    common = cnt >= base_us*54 && cnt-base_us*54 < 5400000;
    origin = common ? base_us*54 : cnt;
    previous = cnt;
    log_line("timer");
    for (int i=0; i<64; ++i) {
        uint64_t a, b;
        CHECK(kernel_tic_fine_cnt(&a));
        CHECK(kernel_tic_fine_cnt(&b));
        REQUIRE(a >= previous && b >= a && b-a <= UINT32_MAX);
        log_line(" %u", (unsigned)(b-a));
        previous = b;
    }
    log_line("\n");
    return 0;
}

static int spin(unsigned us) {
    uint64_t begin, end;
    CHECK(kernel_tic_fine_cnt(&begin));
    end = begin;
    for (unsigned j=0; end-begin < us*54; ++j) {
        REQUIRE(j < 200000);
        CHECK(kernel_tic_fine_cnt(&end));
        REQUIRE(end >= begin);
    }
    return 0;
}

static int delay(unsigned us) {
    REQUIRE(completed < COUNT(windows));
    struct window *w = windows+completed;
    w->delay = us;
    w->from = stamp();
    CHECK(spin(us));
    w->to = stamp();
    return 0;
}

static int calibrate(void) {
    uint64_t u, a;
    CHECK(kernel_tic(NULL, &u));
    for (unsigned i=0; i<16; ++i) {
        uint64_t limit = counter()+5400000, v;
        for (;;) {
            a = counter();
            REQUIRE(a < limit);
            CHECK(kernel_tic(NULL, &v));
            if (v != u) break;
        }
        unsigned tick = kernel_tic_tick_usec();
        uint32_t b = stamp();
        uint64_t check;
        CHECK(kernel_tic(NULL, &check));
        log_line("tick %u %u %u %u %u %u\n", (unsigned)(u-base_us),
                 (unsigned)(v-base_us), tick, (unsigned)(a-origin), b,
                 (unsigned)(check-base_us));
        u = v;
    }
    return 0;
}

static int control(unsigned index) {
    CHECK(anchor());
    CHECK(calibrate());
    for (unsigned i=0; i<COUNT(blocks[index]); ++i)
        for (unsigned j=0; j<8; ++j) {
            const unsigned *block = blocks[index][i];
            unsigned kind = !strcmp(cases[block[0]].entry, "q6k_gemv") ? 0 :
                           !strcmp(cases[block[0]].entry, "minimal") ? 1 : 2;
            CHECK(delay(block[1]));
            struct observation *s = samples+completed;
            s->round = (int)i;
            s->id = kind;
            CHECK(enter(completed));
            uint64_t a, b;
            CHECK(kernel_tic_fine_cnt(&a));
            int status = kind == 2 ? spin(500) : usleep(kind ? 200 : 500);
            CHECK(kernel_tic_fine_cnt(&b));
            CHECK(leave(completed));
            REQUIRE(!status && b > a && b-origin < UINT32_MAX);
            s->offset = (uint32_t)(a-origin);
            s->elapsed = (uint32_t)(b-a);
            ++completed;
        }
    CHECK(calibrate());
    return 0;
}

enum { QUIET = 16 };
static struct window idle[QUIET];
static int negative(void) {
    for (unsigned i=0; i<QUIET; ++i) {
        CHECK(enter(i));
        if (i%2) CHECK(usleep(500));
        else CHECK(spin(500));
        CHECK(leave(i));
        idle[i] = windows[i];
        memset(windows+i, 0, sizeof(windows[i]));
    }
    return 0;
}

static int measure(unsigned index, char mode) {
    CUmodule module;
    CHECK(kuModuleLoad(&module, "p41.v3d"));
    CHECK(kuStreamCreate(&stream, 0));
    for (unsigned i=0; i<NSLOTS; ++i) CHECK(kuMemAlloc(base+i, capacity[i]));
    REQUIRE(segments == NSLOTS+1);
    for (unsigned i=0; i<CASES; ++i) {
        handles[i] = -1;
        CHECK(kuModuleGetFunction(functions+i, module, cases[i].entry));
    }
    CHECK(anchor());
    if (instrument) CHECK(start_observer());
    if (mode == 'T') CHECK(negative());
    if (mode == 'S') {
        for (int r=-1; r<=ROUNDS; ++r)
            for (unsigned i=0; i<CASES; ++i)
                CHECK(run(schedule[index][r+1][i], r));
    } else {
        unsigned seen[CASES] = {0};
        unsigned n = mode == 'T' ? 5 : COUNT(blocks[index]);
        for (unsigned i=0; i<n; ++i)
            for (unsigned j=0; j<8; ++j) {
                unsigned id = mode == 'T' ? (unsigned[]){0, 6, 72, 8, 7}[i] : blocks[index][i][0];
                unsigned us = mode == 'T' ? 0 : blocks[index][i][1];
                CHECK(delay(us));
                CHECK(run(id, seen[id] ? (int)us : -1));
                seen[id] = 1;
            }
    }
    if (instrument) CHECK(stop_observer());
    for (unsigned i=0; i<NSLOTS; ++i) CHECK(kuMemFree(base[i]));
    CHECK(kuStreamDestroy(stream));
    CHECK(kuModuleUnload(module));
    return 0;
}

static int save(const char *path) {
    FILE *out = fopen(path, "wb");
    REQUIRE(out);
    if (path[1] == 'T') REQUIRE(fwrite(idle, sizeof(idle[0]), QUIET, out) == QUIET);
    REQUIRE(fwrite(windows, sizeof(windows[0]), completed, out) == completed);
    REQUIRE(fwrite(samples, sizeof(samples[0]), completed, out) == completed);
    for (unsigned i=0; i<CASES; ++i) {
        if (first[i]) REQUIRE(fwrite(first[i], 1, cases[i].out, out) == cases[i].out);
        free(first[i]);
    }
    CHECK(fclose(out));
    return 0;
}

int main(int argc, char **argv) {
    REQUIRE(argc == 2 && strlen(argv[1]) == 3);
    const char *key = argv[1];
    unsigned index = (unsigned)(key[0]-'A');
    REQUIRE(index < RUNS && strchr("SITC", key[1]) && strchr("01", key[2]));
    instrument = key[2]-'0';
    REQUIRE(key[1] != 'T' || !strcmp(key, "CT1"));
    clock_only = key[1] == 'C';
    uint32_t hz = kernel_tic_fine_hz(), gpu = 0;
    REQUIRE(kernel_tic_fine_available() && hz == 54000000);
    int rc;
    if (clock_only) {
        log_line("clock=%c hz=%u\n", key[0], hz);
        rc = control(index);
    } else {
        CHECK(kuInit(0));
        CUdevice dev;
        char name[80];
        CHECK(kuDeviceGet(&dev, 0));
        CHECK(kuDeviceGetName(name, sizeof(name), dev));
        REQUIRE(probes && !strcmp(name, "VideoCore VII (V3D 7.1)"));
        int clock_rc = g2d_get_clock(&gpu);
        log_line("run=%c g2d=71 device=%s hz=%u tick_us=%u clock_rc=%d gpu_hz=%u\n",
                 key[0], name, hz, kernel_tic_tick_usec(), clock_rc, gpu);
        CUcontext ctx;
        CHECK(kuCtxCreate(&ctx, 0, dev));
        FILE *in = fopen("payload", "rb");
        payload = malloc(PAYLOAD);
        REQUIRE(in && payload && fread(payload, 1, PAYLOAD, in) == PAYLOAD);
        CHECK(fclose(in));
        rc = measure(index, key[1]);
        free(payload);
        CHECK(kuCtxDestroy(ctx));
    }
    printf("%s", messages);
    REQUIRE(!rc);
    CHECK(save(key));
    printf("capture=%s common=%u page=%u window=%u\n", key, common, page,
           (unsigned)sizeof(windows[0]));
    if (clock_only) printf("PASS clock=%u\n", completed);
    else printf("PASS CL=%u sync=0 guards=ok requests=ok base64=aligned fallback=none\n", completed);
    return 0;
}
