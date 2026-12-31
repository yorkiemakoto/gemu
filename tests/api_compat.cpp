#include <gemu/gemu.h>
#include <gemu/v1.h>
#include <gemu/v3d.hpp>
#include <gpuemu/gpuemu.h>
#include <gpuemu/v1.h>
#include <gpuemu/v3d.hpp>

#include <iostream>
#include <memory>
#include <string_view>
#include <type_traits>

static_assert(std::is_same_v<gemu_context, gpuemu_context>);
static_assert(std::is_same_v<gemu_launch, gpuemu_launch>);
static_assert(std::is_same_v<gemu::v3d::Program, gpuemu::v3d::Program>);
static_assert(std::is_same_v<gemu::v3d::Buffer, gpuemu::v3d::Buffer>);

#define CHECK(expr) do { if (!(expr)) { \
    std::cerr << "line " << __LINE__ << ": " #expr ": " << gemu_last_error() << '\n'; \
    return 1; \
} } while (false)

int main() {
    const auto *dev = gemu_get_device();
    CHECK(dev == gpuemu_get_device());
    CHECK(std::string_view(dev->name) == "GPUEMU-V1");
    CHECK(gemu_v1_word(GEMU_ADD, 3, 1, 2, 0) == gpuemu_v1_word(GPUEMU_ADD, 3, 1, 2, 0));

    gemu_context *raw = nullptr;
    CHECK(gemu_create_context(dev, &raw) == GPUEMU_OK);
    std::unique_ptr<gpuemu_context, decltype(&gpuemu_destroy_context)> ctx(raw, gpuemu_destroy_context);
    gpuemu_addr addr = 0;
    CHECK(gpuemu_alloc(ctx.get(), sizeof(uint32_t), &addr) == GEMU_OK);
    const uint64_t code[] = {
        gemu_v1_word(GEMU_MOVI, 1, 0, 0, 42),
        gpuemu_v1_word(GPUEMU_ST, 0, 1, 0, 0),
        GEMU_END
    };
    const gpuemu_launch job{code, 3, 1, {addr, 0, 0}, 0};
    gemu_stats stats{};
    CHECK(gemu_dispatch(ctx.get(), &job, &stats) == GPUEMU_OK);
    CHECK(stats.steps == 3 && stats.groups == 1);
    uint32_t value = 0;
    CHECK(gpuemu_download(ctx.get(), &value, addr, sizeof(value)) == GEMU_OK && value == 42);
    CHECK(gemu_free(ctx.get(), addr) == GPUEMU_OK);
    CHECK(gpuemu_free(ctx.get(), addr) == GEMU_MEMORY_FAULT);
    CHECK(*gemu_last_error() && gemu_last_error() == gpuemu_last_error());

    gpuemu::v3d::Program program;
    program.single_segment = true;
    program.code = {0x38203186bb03f000, 0x38003186bb03f000, 0x38003186bb03f000};
    const gpuemu::v3d::Result result = gemu::v3d::run(program);
    CHECK(result.waves == 1 && result.steps == 3);
    return 0;
}
