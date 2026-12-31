#include <gemu/gemu.h>
#include <gemu/v1.h>
#include <stdio.h>

#define CHECK(expr) do { if (!(expr)) { \
    fprintf(stderr, "line %d: %s: %s\n", __LINE__, #expr, gemu_last_error()); \
    gemu_destroy_context(ctx); return 1; \
} } while (0)

int main(void) {
    gemu_context *ctx = NULL;
    const gemu_device *dev = gemu_get_device();
    CHECK(dev != NULL && dev->simd_width == 16);
    CHECK(gemu_create_context(dev, &ctx) == GEMU_OK);

    uint32_t input[17], output[17] = {0};
    for (uint32_t i = 0; i < 17; ++i) input[i] = i * i;
    gemu_addr addr = 0;
    CHECK(gemu_alloc(ctx, sizeof input, &addr) == GEMU_OK && addr > UINT32_MAX);
    CHECK(gemu_upload(ctx, addr, input, sizeof input) == GEMU_OK);
    CHECK(gemu_map(ctx, 0x1000, output, sizeof output) == GEMU_OK);

    const uint64_t code[] = {
        gemu_v1_word(GEMU_TID, 0, 0, 0, 0),
        gemu_v1_word(GEMU_LD, 1, 0, 0, 0),
        gemu_v1_word(GEMU_ADD, 1, 1, 1, 0),
        gemu_v1_word(GEMU_ST, 0, 1, 0, 2),
        gemu_v1_word(GEMU_END, 0, 0, 0, 0)
    };
    const gemu_launch job = {
        .code = code, .code_words = sizeof code / sizeof *code,
        .threads = 17, .buffers = {addr, 0, 0x1000}
    };
    gemu_stats stats;
    CHECK(gemu_dispatch(ctx, &job, &stats) == GEMU_OK);
    CHECK(stats.groups == 2 && stats.steps == 10);
    for (size_t i = 0; i < 17; ++i) CHECK(output[i] == 2 * input[i]);
    uint32_t last = 0;
    CHECK(gemu_download(ctx, &last, 0x1000 + 64, 4) == GEMU_OK && last == 512);
    CHECK(gemu_free(ctx, 0x1000) == GEMU_OK);
    CHECK(gemu_free(ctx, addr) == GEMU_OK);
    gemu_destroy_context(ctx);
    return 0;
}
