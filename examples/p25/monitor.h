/* This client owns one uniform segment and four non-pooled allocations. */
#include "../../ports/kuda/request.h"
#include <ewoksys/kernel_tic.h>
#include <string.h>

enum { BYTES = 2112 * 4 };
static struct { int id; uint32_t *ptr; uint32_t size; } segments[5];
static unsigned allocated;
int time_q6;

int __real_g2d_shm_alloc_phy(uint32_t, int *, uint32_t **, ewokos_addr_t *);

int __wrap_g2d_shm_alloc_phy(uint32_t n, int *id, uint32_t **p, ewokos_addr_t *phy) {
    int rc = __real_g2d_shm_alloc_phy(n, id, p, phy);
    if (!rc && allocated < 5 && n == (allocated ? BYTES : 256)) {
        printf("segment=%d bytes=%u\n", *id, n);
        segments[allocated].id = *id;
        segments[allocated].ptr = *p;
        segments[allocated++].size = n;
    }
    return rc;
}

static int record_request(const g2d_cl_dispatch_req_t *req) {
    uint32_t hashes[4];
    if (allocated != 5 || req->num_args > 4 || req->num_uniforms > 64 ||
        req->unif.shm_id != segments[0].id || req->unif.size != 256 ||
        req->unif.w != req->num_uniforms) return 1;
    for (unsigned i = 0; i < req->num_args; ++i) {
        const g2d_canvas_t *a = &req->args[i];
        unsigned j = 0;
        while (j < allocated && segments[j].id != a->shm_id) ++j;
        if (j == allocated || a->size != segments[j].size) return 1;
        hashes[i] = j ? request_hash(segments[j].ptr, a->size) : 0;
    }
    print_request(req, segments[0].ptr, hashes);
    return 0;
}

/* The just-completed idempotent Q6_K dispatch is the warm-up. */
static int benchmark(const g2d_cl_dispatch_req_t *req) {
    static uint32_t expected[4][BYTES / 4];
    for (unsigned i = 0; i < 4; ++i) memcpy(expected[i], segments[i+1].ptr, BYTES);
    printf("timer_hz=%u warmup=1\n", kernel_tic_fine_hz());
    for (unsigned sample = 1; sample <= 15; ++sample) {
        uint64_t start, end;
        if (kernel_tic_fine_cnt(&start)) return G2D_ERR_FAILED;
        int rc = __real_g2d_cl_dispatch(req);
        if (kernel_tic_fine_cnt(&end) || end <= start || end - start > UINT32_MAX)
            return G2D_ERR_FAILED;
        printf("repeat=%u CL_DISPATCH=%d handle=%d ticks=%u\n", sample, rc,
               req->prog_handle, (uint32_t)(end - start));
        if (rc) return rc;
        for (unsigned i = 0; i < 4; ++i)
            if (memcmp(expected[i], segments[i+1].ptr, BYTES)) return G2D_ERR_FAILED;
    }
    return 0;
}
