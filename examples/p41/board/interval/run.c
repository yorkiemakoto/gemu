/* Separate cadence experiment. Reuse the original SHM and CL wrappers unchanged. */
#include <stdio.h>
#include <stdarg.h>
static char messages[4096];
static unsigned used;
static void buffer_log(const char *fmt, ...) {
    va_list args;
    va_start(args, fmt);
    int n = vsnprintf(messages + used, sizeof(messages)-used, fmt, args);
    va_end(args);
    if (n > 0 && (unsigned)n < sizeof(messages)-used) used += (unsigned)n;
}

#define printf buffer_log
#define main original_main
#include "../run.c"
#undef main
#undef printf
#include "delay.h"

struct delay { uint32_t target_us, begin, end; };
static struct delay waits[COUNT(blocks[0])*8];

static int sample(unsigned id, unsigned us, unsigned hz) {
    uint64_t begin, end;
    REQUIRE(completed < COUNT(waits) && completed < COUNT(samples) && us <= 1000);
    uint64_t target = ((uint64_t)us*hz + 999999)/1000000;
    CHECK(kernel_tic_fine_cnt(&begin));
    end = begin;
    /* No changes to scheduling or clocks. Abort if the counter stops. */
    for (unsigned k=0; end-begin < target; ++k) {
        REQUIRE(k < 200000);
        CHECK(kernel_tic_fine_cnt(&end));
        REQUIRE(end >= begin);
    }
    REQUIRE(begin >= previous && end-origin <= UINT32_MAX);
    waits[completed] = (struct delay){us, (uint32_t)(begin-origin), (uint32_t)(end-origin)};
    static unsigned seen[CASES];
    CHECK(run(id, seen[id] ? (int)us : -1));
    seen[id] = 1;
    return 0;
}

static int measure(unsigned index, unsigned hz) {
    CUmodule module;
    CHECK(kuModuleLoad(&module, "p41.v3d"));
    CHECK(kuStreamCreate(&stream, 0));
    for (unsigned i=0; i<NSLOTS; ++i) CHECK(kuMemAlloc(base+i, capacity[i]));
    REQUIRE(segments == NSLOTS+1);
    for (unsigned i=0; i<CASES; ++i) {
        handles[i] = -1;
        CHECK(kuModuleGetFunction(functions+i, module, cases[i].entry));
    }
    CHECK(kernel_tic_fine_cnt(&origin));
    previous = origin;
    buffer_log("timer");
    for (unsigned i=0; i<64; ++i) {
        uint64_t a, b;
        CHECK(kernel_tic_fine_cnt(&a));
        CHECK(kernel_tic_fine_cnt(&b));
        REQUIRE(a >= previous && b >= a && b-a <= UINT32_MAX);
        buffer_log(" %u", (unsigned)(b-a));
        previous = b;
    }
    buffer_log("\n");
    for (unsigned i=0; i<COUNT(blocks[index]); ++i)
        for (unsigned j=0; j<8; ++j)
            CHECK(sample(blocks[index][i][0], blocks[index][i][1], hz));
    REQUIRE(completed == COUNT(waits));
    for (unsigned i=0; i<NSLOTS; ++i) CHECK(kuMemFree(base[i]));
    CHECK(kuStreamDestroy(stream));
    CHECK(kuModuleUnload(module));
    return 0;
}

int main(int argc, char **argv) {
    REQUIRE(argc == 2 && argv[1][0] >= 'A' && argv[1][0] < 'A'+RUNS && !argv[1][1]);
    CHECK(kuInit(0));
    CUdevice dev;
    char name[80];
    CHECK(kuDeviceGet(&dev, 0));
    CHECK(kuDeviceGetName(name, sizeof(name), dev));
    REQUIRE(probes && !strcmp(name, "VideoCore VII (V3D 7.1)"));
    uint32_t hz = kernel_tic_fine_hz(), gpu = 0;
    REQUIRE(kernel_tic_fine_available() && hz == 54000000);
    int clock_rc = g2d_get_clock(&gpu);
    buffer_log("run=%s g2d=71 device=%s hz=%u tick_us=%u clock_rc=%d gpu_hz=%u\n",
               argv[1], name, hz, kernel_tic_tick_usec(), clock_rc, gpu);
    CUcontext ctx;
    CHECK(kuCtxCreate(&ctx, 0, dev));
    FILE *in = fopen("payload", "rb");
    payload = malloc(PAYLOAD);
    REQUIRE(in && payload && fread(payload, 1, PAYLOAD, in) == PAYLOAD);
    CHECK(fclose(in));
    int rc = measure((unsigned)(argv[1][0]-'A'), hz);
    printf("%s", messages);
    FILE *out = fopen("out", "wb");
    REQUIRE(out && fwrite(waits, 1, sizeof(waits), out) == sizeof(waits));
    unsigned bytes = COUNT(waits)*sizeof(samples[0]);
    REQUIRE(fwrite(samples, 1, bytes, out) == bytes);
    for (unsigned i=0; i<CASES; ++i) {
        if (first[i]) REQUIRE(fwrite(first[i], 1, cases[i].out, out) == cases[i].out);
        free(first[i]);
    }
    CHECK(fclose(out));
    free(payload);
    CHECK(kuCtxDestroy(ctx));
    if (!rc) printf("PASS CL=%u sync=0 guards=ok requests=ok base64=aligned fallback=none\n", completed);
    return rc;
}
