/* The host authenticates one of five known inputs before transfer. */
#include "segment.h"

typedef struct {
    const char *entry;
    unsigned blob, n, x, y, z, local, count;
    unsigned words[3], access[3];
} workload;

static const workload cases[] = {
    {"fence_probe", 1172, 259, 3,1,1, 128, 3, {1,384,384}, {1,3,2}},
    {"atomic_hist", 1028, 1003, 8,1,1, 128, 2, {1024,8}, {1,3}},
    {"exchange", 1220, 259, 3,1,1, 128, 3, {384,384,384}, {3,3,2}},
    {"tickets", 1036, 259, 3,1,1, 128, 3, {2,384,384}, {3,2,2}},
    {"coords", 1124, 253, 2,2,2, 32, 1, {256}, {2}}
};

static unsigned char image[2048];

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
    CHECK(file && fread(image, 1, 616, file) == 616);
    const workload *w = NULL;
    for (unsigned i = 0; i < sizeof(cases)/sizeof(*cases); ++i)
        if (!memcmp(image+32, cases[i].entry, strlen(cases[i].entry)+1)) w = &cases[i];
    CHECK(w && u32(0) == 0x3744564b && u32(16) == 1 && u32(160) == 616 &&
          u32(164) == w->blob && u32(12) == 616+w->blob);
    CHECK(fread(image+616, 1, w->blob, file) == w->blob && fgetc(file) == EOF);
    fclose(file);
    file = NULL;
    unsigned scalars[] = {w->n, w->local, 0, 0, 0, 0};
    if (w->z > 1) {
        scalars[1] = w->x;
        scalars[2] = w->y;
        scalars[3] = 8;
        scalars[4] = scalars[5] = 2;
    }
    CHECK(u32(616) == 0x33445047 && u32(616+616)*u32(616+620)*u32(616+624) == w->local &&
          u32(188) == (w->z > 1 ? 6u : 2u));
    CHECK(g2d_get_version(&ver) == G2D_OK && ver == 71);
    CHECK(allocate(&blob, w->blob) == 0);
    memcpy(blob.data, image+616, w->blob);
    g2d_cl_program_req_init(&program, canvas(&blob, w->blob, w->blob/4));
    handle = g2d_cl_program(&program);
    CHECK(handle >= 0);
    printf("g2d_version=%u CL_PROGRAM=success blob_bytes=%u entry=%s n=%u grid=%ux%ux%u\n",
           ver, w->blob, w->entry, w->n, w->x, w->y, w->z);
    g2d_cl_dispatch_req_init(&req, handle, w->x, w->y, w->z, w->local);
    req.num_args = w->count;
    for (unsigned i = 0; i < w->count; ++i) {
        unsigned size = 4*(w->words[i]+2);
        CHECK(allocate(&data[i], size) == 0);
        req.args[i] = g2d_canvas_shm_subrange(data[i].id, size, 4, size-4);
        req.args[i].phy = data[i].phy;
        views[i] = (trace_bo){data[i].id, data[i].data, 0x10000u*(1+i), size, w->access[i]};
        for (unsigned j = 0; j < size/4; ++j) data[i].data[j] = 0xdeadbeef;
    }
    if (!strcmp(w->entry, "atomic_hist")) {
        for (unsigned j = 0; j < w->words[0]; ++j)
            data[0].data[j+1] = j%4 ? 0 : (j/4)%8;
        for (unsigned j = 0; j < 8; ++j) data[1].data[j+1] = 0;
    }
    if (!strcmp(w->entry, "tickets")) {
        data[0].data[1] = 11;
        data[0].data[2] = 17;
    }
    CHECK(allocate(&params, 256) == 0);
    req.num_uniforms = u32(188);
    memcpy(params.data, scalars, req.num_uniforms*4);
    req.unif = canvas(&params, 256, req.num_uniforms);
    file = fopen("pi.gemutrace", "wb");
    CHECK(trace_dispatch(file, image, u32(12), w->entry, &req, params.data, views, w->count) == 0);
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
