#include <gpuemu/gpuemu.h>

#include "error.hpp"
#include "interpreter.hpp"

#include <new>

struct gpuemu_context {
    gpuemu::AddressSpace memory;
};

namespace {

constexpr gpuemu_device device{"GPUEMU-V1", GPUEMU_V1_WIDTH, 256ull << 20, 10'000'000};
thread_local char last_error[256];

template<class F>
gpuemu_status call(F action) noexcept {
    last_error[0] = '\0';
    try {
        action();
        return GPUEMU_OK;
    } catch (const gpuemu::Fault &f) {
        std::snprintf(last_error, sizeof last_error, "%s", f.message);
        return f.status;
    } catch (const std::bad_alloc &) {
        std::snprintf(last_error, sizeof last_error, "host allocation failed");
        return GPUEMU_OUT_OF_MEMORY;
    } catch (...) {
        std::snprintf(last_error, sizeof last_error, "unexpected internal error");
        return GPUEMU_INTERNAL_ERROR;
    }
}

gpuemu::AddressSpace &space(gpuemu_context *ctx) {
    if (!ctx) gpuemu::fail(GPUEMU_INVALID_ARGUMENT, "null context");
    return ctx->memory;
}

} // namespace

extern "C" {

const gpuemu_device *gpuemu_get_device(void) { return &device; }

const char *gpuemu_last_error(void) { return last_error; }

gpuemu_status gpuemu_create_context(const gpuemu_device *dev, gpuemu_context **out) {
    return call([&] {
        if (dev != &device || !out)
            gpuemu::fail(GPUEMU_INVALID_ARGUMENT, "invalid device or context output");
        *out = new gpuemu_context{gpuemu::AddressSpace(dev->memory_bytes)};
    });
}

void gpuemu_destroy_context(gpuemu_context *ctx) { delete ctx; }

gpuemu_status gpuemu_alloc(gpuemu_context *ctx, size_t bytes, gpuemu_addr *out) {
    return call([&] {
        if (!out) gpuemu::fail(GPUEMU_INVALID_ARGUMENT, "null address output");
        *out = space(ctx).allocate(bytes);
    });
}

gpuemu_status gpuemu_map(gpuemu_context *ctx, gpuemu_addr base, void *host, size_t bytes) {
    return call([&] { space(ctx).map(base, host, bytes); });
}

gpuemu_status gpuemu_free(gpuemu_context *ctx, gpuemu_addr base) {
    return call([&] { space(ctx).release(base); });
}

gpuemu_status gpuemu_upload(gpuemu_context *ctx, gpuemu_addr dst, const void *src, size_t bytes) {
    return call([&] { space(ctx).upload(dst, src, bytes); });
}

gpuemu_status gpuemu_download(gpuemu_context *ctx, void *dst, gpuemu_addr src, size_t bytes) {
    return call([&] { space(ctx).download(dst, src, bytes); });
}

gpuemu_status gpuemu_dispatch(gpuemu_context *ctx, const gpuemu_launch *launch,
                              gpuemu_stats *stats) {
    gpuemu_stats progress{};
    auto result = call([&] {
        auto &memory = space(ctx);
        if (!launch || !launch->code || !launch->threads || !launch->code_words ||
            launch->code_words > GPUEMU_V1_MAX_WORDS)
            gpuemu::fail(GPUEMU_INVALID_ARGUMENT, "invalid launch, thread count or code length");
        auto job = *launch;
        if (!job.max_steps) job.max_steps = device.default_max_steps;
        const auto program = gpuemu::v1::decode({job.code, job.code_words});
        gpuemu::execute(memory, program, job, progress);
    });
    if (stats) *stats = progress;
    return result;
}

} // extern "C"
