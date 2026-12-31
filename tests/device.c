#include <gemu/device.h>

#include <stdio.h>
#include <string.h>

#define REQUIRE(expr) do { if (!(expr)) { \
    fprintf(stderr, "line %d: %s (%s)\n", __LINE__, #expr, gemu_last_error()); return 1; \
} } while (0)
#define OK(expr) REQUIRE((expr) == GEMU_OK)

static int expect_failure(gemu_v3d_context *ctx, gemu_csd job, gemu_status status, const char *why) {
    gemu_fence f;
    gemu_fence_info info;
    OK(gemu_submit_csd(ctx, &job, &f));
    REQUIRE(gemu_fence_wait(ctx, f) == status);
    REQUIRE(strstr(gemu_last_error(), why));
    OK(gemu_fence_query(ctx, f, &info));
    REQUIRE(info.state == GEMU_FAILED && info.status == status && strstr(info.error, why));
    REQUIRE(gemu_fence_wait(ctx, f) == status);
    OK(gemu_fence_free(ctx, f));
    return 0;
}

int main(int argc, char **argv) {
    gemu_v3d_context *ctx, *other;
    gemu_bo code, uniforms, output, replacement;
    gemu_fence a, b, c;
    gemu_fence_info info;
    void *p;
    REQUIRE(argc == 2);
    REQUIRE(gemu_v3d_create(gemu_get_device(), &ctx) == GEMU_INVALID_ARGUMENT);
    OK(gemu_v3d_create(gemu_v3d_device(), &ctx));
    OK(gemu_v3d_create(gemu_v3d_device(), &other));
    OK(gemu_bo_alloc(ctx, 0x1000, 96, GEMU_EXEC, &code));
    REQUIRE(gemu_bo_alloc(ctx, 0xffc, 8, GEMU_READ, &replacement) == GEMU_INVALID_ARGUMENT);
    REQUIRE(gemu_bo_alloc(ctx, 0x1004, 8, GEMU_READ, &replacement) == GEMU_INVALID_ARGUMENT);
    REQUIRE(gemu_bo_alloc(ctx, 0xfffffffc, 8, GEMU_READ, &replacement) == GEMU_INVALID_ARGUMENT);
    REQUIRE(gemu_bo_alloc(ctx, 0x2000, 4, 8, &replacement) == GEMU_INVALID_ARGUMENT);
    REQUIRE(gemu_bo_alloc(ctx, 0x2000, 256u<<20, GEMU_READ, &replacement) == GEMU_OUT_OF_MEMORY);
    OK(gemu_bo_alloc(ctx, 0x2000, 8, GEMU_READ, &uniforms));
    OK(gemu_bo_alloc(ctx, 0x3000, 68, GEMU_WRITE, &output));
    REQUIRE(gemu_bo_map(other, code, &p) == GEMU_INVALID_ARGUMENT);
    OK(gemu_bo_map(ctx, code, &p));
    FILE *file = fopen(argv[1], "rb");
    REQUIRE(file && fread((char *)p+8, 1, 88, file) == 88);
    fclose(file);
    OK(gemu_bo_unmap(ctx, code));
    REQUIRE(gemu_bo_unmap(ctx, code) == GEMU_INVALID_ARGUMENT);
    OK(gemu_bo_map(ctx, uniforms, &p));
    ((uint32_t *)p)[0] = 0x3000;
    ((uint32_t *)p)[1] = 0x3004;
    gemu_csd job = {
        .cfg = {65536, 65536, 65536, 0x110, 1, 0x100d, 0x2000, 0},
        .code_bytes = 88, .uniform_bytes = 4
    };
    REQUIRE(gemu_bo_free(ctx, uniforms) == GEMU_INVALID_ARGUMENT);
    REQUIRE(gemu_submit_csd(ctx, &job, &a) == GEMU_INVALID_ARGUMENT);
    OK(gemu_bo_unmap(ctx, uniforms));

    /* Wait on the second overlapping write. The first fence also signals. */
    OK(gemu_submit_csd(ctx, &job, &a));
    job.cfg[6] += 4;
    OK(gemu_submit_csd(ctx, &job, &b));
    REQUIRE(gemu_fence_query(other, a, &info) == GEMU_INVALID_ARGUMENT);
    OK(gemu_fence_query(ctx, a, &info));
    REQUIRE(info.state == GEMU_PENDING);
    REQUIRE(gemu_fence_free(ctx, a) == GEMU_INVALID_ARGUMENT);
    REQUIRE(gemu_bo_map(ctx, output, &p) == GEMU_INVALID_ARGUMENT);

    /* Free and reuse an input VA. Only later work can see the new value. */
    OK(gemu_bo_free(ctx, uniforms));
    REQUIRE(gemu_bo_free(ctx, uniforms) == GEMU_INVALID_ARGUMENT);
    OK(gemu_bo_alloc(ctx, 0x2000, 8, GEMU_READ, &replacement));
    REQUIRE(gemu_bo_map(ctx, uniforms, &p) == GEMU_INVALID_ARGUMENT);
    OK(gemu_bo_map(ctx, replacement, &p));
    ((uint32_t *)p)[1] = 0x2000; /* GPU store to read-only BO */
    OK(gemu_bo_unmap(ctx, replacement));
    OK(gemu_submit_csd(ctx, &job, &c));
    job.cfg[6] = 0;
    OK(gemu_fence_wait(ctx, b));
    OK(gemu_fence_query(ctx, a, &info));
    REQUIRE(info.state == GEMU_COMPLETE && info.waves == 1 && info.steps == 11);
    OK(gemu_fence_query(ctx, c, &info));
    REQUIRE(info.state == GEMU_PENDING);
    REQUIRE(gemu_fence_wait(ctx, c) == GEMU_MEMORY_FAULT);
    REQUIRE(strstr(gemu_last_error(), "pc=2") && strstr(gemu_last_error(), "write denied"));
    OK(gemu_fence_wait(ctx, b));
    OK(gemu_bo_map(ctx, output, &p));
    for (unsigned i = 0; i < 16; ++i) REQUIRE(((uint32_t *)p)[i+1] == i);
    OK(gemu_bo_unmap(ctx, output));
    OK(gemu_fence_free(ctx, a));
    REQUIRE(gemu_fence_query(ctx, a, &info) == GEMU_INVALID_ARGUMENT);

    /* Descriptor faults, late interpreter faults and recovery. */
    job.cfg[6] = 0x2000;
    job.cfg[0] |= 1;
    REQUIRE(!expect_failure(ctx, job, GEMU_INVALID_ARGUMENT, "offsets"));
    job.cfg[0] = 65536;
    job.cfg[4] = 2;
    REQUIRE(!expect_failure(ctx, job, GEMU_INVALID_ARGUMENT, "batch"));
    job.cfg[4] = 1;
    job.cfg[2] = 65537;
    REQUIRE(!expect_failure(ctx, job, GEMU_INVALID_ARGUMENT, "offsets"));
    job.cfg[2] = 65536;
    job.cfg[5] = 0x2005;
    REQUIRE(!expect_failure(ctx, job, GEMU_MEMORY_FAULT, "permission"));
    job.cfg[5] = 0x100d;
    job.cfg[6] = 0x3000;
    REQUIRE(!expect_failure(ctx, job, GEMU_MEMORY_FAULT, "permission"));
    job.cfg[6] = 0x2000;
    job.max_steps = 1;
    REQUIRE(!expect_failure(ctx, job, GEMU_STEP_LIMIT, "pc=1"));
    job.max_steps = 0;
    OK(gemu_bo_map(ctx, replacement, &p));
    ((uint32_t *)p)[0] = 0x3000;
    OK(gemu_bo_unmap(ctx, replacement));
    OK(gemu_submit_csd(ctx, &job, &a));
    OK(gemu_fence_wait(ctx, a));
    OK(gemu_bo_map(ctx, output, &p));
    REQUIRE(((uint32_t *)p)[15] == 15);
    OK(gemu_bo_unmap(ctx, output));
    /* Local size 15 with one inactive lane. A copied private window
       shadows no BO and supports every workgroup of a 2D CSD job. */
    OK(gemu_bo_map(ctx, replacement, &p));
    ((uint32_t *)p)[0] = 0x4000;
    OK(gemu_bo_unmap(ctx, replacement));
    job.cfg[1] = 2u<<16;
    job.cfg[3] = 0x10f;
    job.cfg[4] = 2;
    gemu_csd_options opts = {0x4000, 60, 1};
    OK(gemu_submit_csd_ex(ctx, &job, &opts, &a));
    opts.shared_bytes = 56;
    OK(gemu_fence_wait(ctx, a));
    OK(gemu_fence_query(ctx, a, &info));
    REQUIRE(info.waves == 2);
    OK(gemu_submit_csd_ex(ctx, &job, &opts, &b));
    REQUIRE(gemu_fence_wait(ctx, b) == GEMU_MEMORY_FAULT);
    REQUIRE(strstr(gemu_last_error(), "group=1 wave=0") && strstr(gemu_last_error(), "lane=14"));
    OK(gemu_submit_csd(ctx, &job, &a));
    gemu_v3d_destroy(ctx); /* cancellation with pending pins */
    gemu_v3d_destroy(other);
    return 0;
}
