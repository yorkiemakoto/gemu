#include <gemu/gemu.h>

// Export real C symbols for new clients while keeping the original ABI intact.
extern "C" {

const gemu_device *gemu_get_device(void) {
    return gpuemu_get_device();
}

gemu_status gemu_create_context(const gemu_device *device, gemu_context **out) {
    return gpuemu_create_context(device, out);
}

void gemu_destroy_context(gemu_context *ctx) {
    gpuemu_destroy_context(ctx);
}

gemu_status gemu_alloc(gemu_context *ctx, size_t bytes, gemu_addr *out) {
    return gpuemu_alloc(ctx, bytes, out);
}

gemu_status gemu_map(gemu_context *ctx, gemu_addr base, void *host, size_t bytes) {
    return gpuemu_map(ctx, base, host, bytes);
}

gemu_status gemu_free(gemu_context *ctx, gemu_addr base) {
    return gpuemu_free(ctx, base);
}

gemu_status gemu_upload(gemu_context *ctx, gemu_addr dst, const void *src, size_t bytes) {
    return gpuemu_upload(ctx, dst, src, bytes);
}

gemu_status gemu_download(gemu_context *ctx, void *dst, gemu_addr src, size_t bytes) {
    return gpuemu_download(ctx, dst, src, bytes);
}

gemu_status gemu_dispatch(gemu_context *ctx, const gemu_launch *launch, gemu_stats *stats) {
    return gpuemu_dispatch(ctx, launch, stats);
}

const char *gemu_last_error(void) {
    return gpuemu_last_error();
}

} // extern "C"
