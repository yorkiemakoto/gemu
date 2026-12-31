/* EwokOS only. Never loads the CPU oracle. Link against the SHM KUDA BSP. */
#include <kuda.h>
#include <ewoksys/kernel_tic.h>
#include <g2dclient/g2dclient.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct binding { unsigned slot, start, offset; };
struct config {
    const char *entry;
    unsigned groups, local, bytes, hash, count;
    struct binding buffers[3];
    unsigned nargs, nunif, params[5], out;
};
#include "plan.h"

#define COUNT(a) (sizeof(a) / sizeof((a)[0]))
#define CHECK(call) do { int rc_ = (call); if (rc_) { \
    printf("FAIL line=%d rc=%d\n", __LINE__, rc_); return 1; } } while (0)
#define REQUIRE(test) CHECK(!(test))

typedef unsigned char byte;
static struct { byte *ptr; int id; ewokos_addr_t phy; } shm[NSLOTS+1];
static unsigned segments, probes, current, completed;
static int handles[CASES];
static byte *payload, *first[CASES];
static CUdeviceptr base[NSLOTS];
static CUfunction functions[CASES];
static CUstream stream;
static uint64_t origin, previous;
static struct observation {
    int round, id, handle, dispatch, launch, wait, sync, verify;
    uint32_t offset, elapsed;
} samples[(ROUNDS+2)*CASES + COUNT(bursts)*(ROUNDS+1)];

int __real_g2d_get_version(uint32_t *);
int __real_v3d_upload_program(const void *, uint32_t);
int __real_g2d_cl_dispatch(const g2d_cl_dispatch_req_t *);
int __real_g2d_shm_alloc_phy(uint32_t, int *, uint32_t **, ewokos_addr_t *);

int __wrap_g2d_get_version(uint32_t *v) {
    int rc = __real_g2d_get_version(v);
    if (!rc && *v == 71) ++probes;
    return rc;
}

int __wrap_g2d_shm_alloc_phy(uint32_t n, int *id, uint32_t **ptr, ewokos_addr_t *phy) {
    int rc = __real_g2d_shm_alloc_phy(n, id, ptr, phy);
    /* After the uniform and data canvases, the BSP also allocates a
       transient canvas per lazy program upload. Leave those untouched. */
    if (rc || segments > NSLOTS) return rc;
    if (n != (segments ? capacity[segments-1] : 256) || !*phy || *phy % 64) {
        g2d_shm_free(*ptr);
        return G2D_ERR_FAILED;
    }
    shm[segments].ptr = (byte *)*ptr;
    shm[segments].id = *id;
    shm[segments++].phy = *phy;
    return 0;
}

int __wrap_v3d_upload_program(const void *data, uint32_t n) {
    uint32_t hash = 2166136261u;
    for (unsigned i=0; i<n; ++i) hash = (hash ^ ((const byte *)data)[i]) * 16777619u;
    if (cases[current].bytes != n || cases[current].hash != hash) return G2D_ERR_FAILED;
    int h = __real_v3d_upload_program(data, n);
    printf("upload %s %d %u %08x\n", cases[current].entry, h, n, hash);
    for (unsigned i=0; i<CASES; ++i)
        if (!strcmp(cases[i].entry, cases[current].entry)) handles[i] = h;
    return h;
}

int __wrap_g2d_cl_dispatch(const g2d_cl_dispatch_req_t *r) {
    const struct config *c = &cases[current];
    struct observation *s = samples + completed;
    if (r->prog_handle < 0 || r->prog_handle != handles[current] || s->handle != -1 ||
        r->wg_count[0] != c->groups || r->wg_count[1] != 1 || r->wg_count[2] != 1 ||
        r->wg_size != c->local || r->num_args != c->count || r->num_uniforms != c->nunif ||
        r->unif.shm_id != shm[0].id || r->unif.w != c->nunif || r->unif.size != 256 ||
        memcmp(shm[0].ptr, c->params, c->nunif * 4)) return G2D_ERR_FAILED;
    for (unsigned i=0; i<c->count; ++i) {
        const g2d_canvas_t *a = r->args + i;
        struct binding b = c->buffers[i];
        if (a->dma != 2 || a->h != 1 ||
            a->shm_id != shm[b.slot+1].id || a->phy != shm[b.slot+1].phy ||
            a->addr != b.offset || a->size != capacity[b.slot] ||
            a->w != (a->size - b.offset) / 4 ||
            memcmp(shm[b.slot+1].ptr, payload+b.start, a->size)) return G2D_ERR_FAILED;
    }
    s->handle = r->prog_handle;
    uint64_t start, end;
    if (kernel_tic_fine_cnt(&start)) return G2D_ERR_FAILED;
    int rc = __real_g2d_cl_dispatch(r);
    int fail = kernel_tic_fine_cnt(&end);
    s->dispatch = rc;
    if (fail || start < previous || end <= start || end-origin > UINT32_MAX)
        return G2D_ERR_FAILED;
    s->offset = (uint32_t)(start-origin);
    s->elapsed = (uint32_t)(end-start);
    previous = end;
    return rc;
}

static int verify(unsigned id, int round) {
    const struct config *c = &cases[id];
    for (unsigned i=0; i<c->count; ++i) {
        struct binding b = c->buffers[i];
        const byte *src = payload + b.start;
        const byte *dst = shm[b.slot+1].ptr;
        unsigned n = capacity[b.slot];
        if (i+1 != c->count || !c->out) {
            REQUIRE(!memcmp(src, dst, n));
            continue;
        }
        unsigned end = b.offset + c->out;
        REQUIRE(end < n && !memcmp(src, dst, b.offset) && !memcmp(src+end, dst+end, n-end));
        if (round == -1) {
            first[id] = malloc(c->out);
            REQUIRE(first[id]);
            memcpy(first[id], dst+b.offset, c->out);
        } else REQUIRE(!memcmp(first[id], dst+b.offset, c->out));
    }
    return 0;
}

static int run(unsigned id, int round) {
    current = id;
    const struct config *c = &cases[id];
    struct observation *s = samples + completed;
    *s = (struct observation){round, (int)id, -1, -99, -99, -99, -99, -99, 0, 0};
    CUdeviceptr ptr[3];
    void *args[6];
    for (unsigned i=0; i<c->count; ++i) {
        struct binding b = c->buffers[i];
        CHECK(kuMemcpyHtoD(base[b.slot], payload+b.start, capacity[b.slot]));
        ptr[i] = base[b.slot] + b.offset;
        args[i] = &ptr[i];
    }
    for (unsigned i=0; i<c->nargs; ++i) args[c->count+i] = (void *)&c->params[i];
    s->launch = kuLaunchKernel(functions[id], c->groups, 1, 1, c->local, 1, 1, 0, stream, args, NULL);
    CHECK(s->launch);
    CHECK(s->dispatch);
    REQUIRE(s->handle >= 0 && s->elapsed);
    s->wait = kuStreamSynchronize(stream);
    CHECK(s->wait);
    s->sync = kuCtxSynchronize();
    CHECK(s->sync);
    s->verify = verify(id, round);
    CHECK(s->verify);
    ++completed;
    return 0;
}

static int exercise(unsigned run_id) {
    CUmodule module;
    CHECK(kuModuleLoad(&module, "p41.v3d"));
    CHECK(kuStreamCreate(&stream, 0));
    for (unsigned i=0; i<NSLOTS; ++i) CHECK(kuMemAlloc(base+i, capacity[i]));
    REQUIRE(segments == NSLOTS+1);
    for (unsigned i=0; i<CASES; ++i) {
        handles[i] = -1;
        CHECK(kuModuleGetFunction(functions+i, module, cases[i].entry));
    }
    uint64_t a, b;
    CHECK(kernel_tic_fine_cnt(&origin));
    previous = origin;
    printf("timer");
    for (int i=0; i<64; ++i) {
        CHECK(kernel_tic_fine_cnt(&a));
        CHECK(kernel_tic_fine_cnt(&b));
        REQUIRE(a >= previous && b >= a && b-a <= UINT32_MAX);
        printf(" %u", (unsigned)(b-a));
        previous = b;
    }
    printf("\n");
    for (int round=-1; round<=ROUNDS; ++round)
        for (unsigned i=0; i<CASES; ++i)
            CHECK(run(schedule[run_id][round+1][i], round));
    for (unsigned i=0; i<COUNT(bursts); ++i)
        for (int j=0; j<=ROUNDS; ++j) CHECK(run(bursts[i], ROUNDS+1+j));
    REQUIRE(completed == COUNT(samples));
    for (unsigned i=0; i<NSLOTS; ++i) CHECK(kuMemFree(base[i]));
    CHECK(kuStreamDestroy(stream));
    CHECK(kuModuleUnload(module));
    return 0;
}

static int save(void) {
    FILE *out = fopen("out", "wb");
    REQUIRE(out);
    REQUIRE(fwrite(samples, 1, sizeof(samples), out) == sizeof(samples));
    for (unsigned i=0; i<CASES; ++i) {
        if (first[i]) REQUIRE(fwrite(first[i], 1, cases[i].out, out) == cases[i].out);
        free(first[i]);
    }
    CHECK(fclose(out));
    return 0;
}

int main(int argc, char **argv) {
    setvbuf(stdout, NULL, _IONBF, 0);
    REQUIRE(argc == 2 && argv[1][0] >= 'A' && argv[1][0] < 'A'+RUNS && !argv[1][1]);
    CHECK(kuInit(0));
    CUdevice dev;
    char name[80];
    CHECK(kuDeviceGet(&dev, 0));
    CHECK(kuDeviceGetName(name, sizeof(name), dev));
    REQUIRE(probes && !strcmp(name, "VideoCore VII (V3D 7.1)"));
    uint32_t hz = kernel_tic_fine_hz(), gpu = 0;
    REQUIRE(kernel_tic_fine_available() && hz);
    int clock_rc = g2d_get_clock(&gpu);
    printf("run=%s g2d=71 device=%s hz=%u tick_us=%u clock_rc=%d gpu_hz=%u\n",
           argv[1], name, hz, kernel_tic_tick_usec(), clock_rc, gpu);
    CUcontext ctx;
    CHECK(kuCtxCreate(&ctx, 0, dev));
    FILE *input = fopen("payload", "rb");
    payload = malloc(PAYLOAD);
    REQUIRE(input && payload);
    REQUIRE(fread(payload, 1, PAYLOAD, input) == PAYLOAD);
    CHECK(fclose(input));
    int rc = exercise((unsigned)(argv[1][0]-'A'));
    if (rc) printf("incomplete count=%u id=%u\n", completed, current);
    CHECK(save());
    free(payload);
    CHECK(kuCtxDestroy(ctx));
    if (!rc) printf("PASS CL=%u sync=0 guards=ok requests=ok base64=aligned fallback=none\n", completed);
    return rc;
}
