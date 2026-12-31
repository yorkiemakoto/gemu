/* Standalone EwokOS AArch64 client for the pinned kernels.v3d fixture.
 * Uses only synchronous G2D IPC. No KUDA simulator or CPU kernel is linked. */
#include "g2d_trace.h"

enum { N = 1003, WORDS = 1024, LOCAL = 128, IMAGE = 7508 };
static unsigned char image[IMAGE];
static const char entry[] = "pair_add";

typedef struct {
    int id;
    uint32_t *data;
    ewokos_addr_t phy;
} segment;

static int allocate(segment *s, unsigned bytes) {
    return g2d_shm_alloc_phy(bytes, &s->id, &s->data, &s->phy);
}

static g2d_canvas_t canvas(segment *s, unsigned bytes, unsigned words) {
    g2d_canvas_t c = g2d_canvas(s->id, bytes, words, 1);
    c.phy = s->phy;
    return c;
}

static uint32_t bits(float f) {
    uint32_t u;
    memcpy(&u, &f, 4);
    return u;
}

static uint32_t u32(unsigned offset) {
    uint32_t value;
    memcpy(&value, image + offset, 4);
    return value;
}

#define CHECK(cond) do { if (!(cond)) { printf("FAIL line=%d\n", __LINE__); goto cleanup; } } while (0)

int main(void) {
    int result = 1, handle = -1;
    segment data[3] = {0}, params = {0}, blob = {0};
    trace_bo views[3];
    g2d_cl_dispatch_req_t req;
    g2d_cl_program_req_t program;
    uint32_t ver = 0;
    FILE *file = fopen("kernels.v3d", "rb");
    CHECK(file && fread(image, 1, IMAGE, file) == IMAGE && fgetc(file) == EOF);
    fclose(file);
    file = NULL;
    /* KVD7 record 0, GPD3 compute header. Host checks the complete digest. */
    unsigned offset = u32(160), bytes = u32(164);
    CHECK(u32(0) == 0x3744564b && u32(12) == IMAGE && !memcmp(image+32, entry, sizeof(entry)));
    CHECK(offset == 2368 && bytes == 1012 && u32(offset) == 0x33445047 &&
          u32(offset+616) == LOCAL && u32(188) == 2);
    CHECK(g2d_get_version(&ver) == G2D_OK && ver == 71);
    CHECK(allocate(&blob, bytes) == 0);
    memcpy(blob.data, image+offset, bytes);
    g2d_cl_program_req_init(&program, canvas(&blob, bytes, bytes/4));
    handle = g2d_cl_program(&program);
    CHECK(handle >= 0);
    printf("g2d_version=%u CL_PROGRAM=success blob_bytes=%u\n", ver, bytes);
    g2d_cl_dispatch_req_init(&req, handle, (N+LOCAL-1)/LOCAL, 1, 1, LOCAL);
    req.num_args = 3;
    for (unsigned i = 0; i < 3; ++i) {
        unsigned off = i == 0 ? 4 : 0;
        CHECK(allocate(&data[i], WORDS*4) == 0);
        req.args[i] = g2d_canvas_shm_subrange(data[i].id, WORDS*4, off, WORDS*4-off);
        req.args[i].phy = data[i].phy;
        views[i] = (trace_bo){data[i].id, data[i].data, 0x10000u*(1+i), WORDS*4,
                              i == 2 ? 2 : 1};
        for (unsigned j = 0; j < WORDS; ++j) data[i].data[j] = 0xdeadbeef;
    }
    for (int i = 0; i < N; ++i) {
        data[0].data[i+1] = bits((i%127-63) * 0.25f);
        data[1].data[i] = bits((i%37-18) * 0.125f);
    }
    CHECK(allocate(&params, 256) == 0);
    params.data[0] = N;
    params.data[1] = LOCAL;
    req.num_uniforms = 2;
    req.unif = canvas(&params, 256, 2);
    file = fopen("pi.gemutrace", "wb");
    CHECK(trace_dispatch(file, image, IMAGE, entry, &req, params.data, views, 3) == 0);
    result = 0;
cleanup:
    if (file && fclose(file) != 0) result = 1;
    if (handle >= 0) {
        g2d_cl_program_free_req_t release = {handle};
        if (g2d_cl_program_free(&release) != G2D_OK) result = 1;
    }
    if (blob.data) g2d_shm_free(blob.data);
    if (params.data) g2d_shm_free(params.data);
    for (unsigned i = 0; i < 3; ++i)
        if (data[i].data) g2d_shm_free(data[i].data);
    if (!result) printf("PASS synchronous_dispatch=1 fallback=none\n");
    return result;
}
