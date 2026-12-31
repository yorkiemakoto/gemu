#include <gpuemu/gpuemu.h>
#include <gpuemu/v1.h>
#include <stdio.h>

#define CHECK(expr) do { if (!(expr)) { \
    fprintf(stderr, "line %d: %s: %s\n", __LINE__, #expr, gpuemu_last_error()); \
    gpuemu_destroy_context(ctx); return 1; \
} } while (0)

int main(void) {
    gpuemu_context *ctx = NULL;
    const gpuemu_device *dev = gpuemu_get_device();
    CHECK(dev != NULL && dev->simd_width == 16);
    CHECK(gpuemu_create_context(dev, &ctx) == GPUEMU_OK);

    uint32_t input[17], output[17] = {0};
    for (uint32_t i = 0; i < 17; ++i) input[i] = i * i;
    gpuemu_addr addr = 0;
    CHECK(gpuemu_alloc(ctx, sizeof input, &addr) == GPUEMU_OK && addr > UINT32_MAX);
    CHECK(gpuemu_upload(ctx, addr, input, sizeof input) == GPUEMU_OK);
    CHECK(gpuemu_map(ctx, 0x1000, output, sizeof output) == GPUEMU_OK);

    const uint64_t code[] = {
        gpuemu_v1_word(GPUEMU_TID, 0, 0, 0, 0),
        gpuemu_v1_word(GPUEMU_LD, 1, 0, 0, 0),
        gpuemu_v1_word(GPUEMU_ADD, 1, 1, 1, 0),
        gpuemu_v1_word(GPUEMU_ST, 0, 1, 0, 2),
        gpuemu_v1_word(GPUEMU_END, 0, 0, 0, 0)
    };
    const gpuemu_launch job = {
        .code = code, .code_words = sizeof code / sizeof *code,
        .threads = 17, .buffers = {addr, 0, 0x1000}
    };
    gpuemu_stats stats;
    CHECK(gpuemu_dispatch(ctx, &job, &stats) == GPUEMU_OK);
    CHECK(stats.groups == 2 && stats.steps == 10);
    for (size_t i = 0; i < 17; ++i) CHECK(output[i] == 2 * input[i]);
    uint32_t last = 0;
    CHECK(gpuemu_download(ctx, &last, 0x1000 + 64, 4) == GPUEMU_OK && last == 512);
    CHECK(gpuemu_free(ctx, 0x1000) == GPUEMU_OK);
    CHECK(gpuemu_free(ctx, addr) == GPUEMU_OK);
    gpuemu_destroy_context(ctx);
    return 0;
}
