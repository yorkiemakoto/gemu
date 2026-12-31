#include <gpuemu/gpuemu.h>
#include <gpuemu/v1.h>

#include <array>
#include <iostream>
#include <memory>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>

namespace {

#define CHECK(expr) do { if (!(expr)) throw std::runtime_error( \
    "line " + std::to_string(__LINE__) + ": " #expr ": " + gpuemu_last_error()); } while (false)

auto context() {
    gpuemu_context *ctx = nullptr;
    CHECK(gpuemu_create_context(gpuemu_get_device(), &ctx) == GPUEMU_OK);
    return std::unique_ptr<gpuemu_context, decltype(&gpuemu_destroy_context)>(
        ctx, gpuemu_destroy_context);
}

bool error_has(std::string_view part) {
    return std::string_view(gpuemu_last_error()).find(part) != std::string_view::npos;
}

uint64_t op(uint8_t code, uint8_t d = 0, uint8_t a = 0, uint8_t b = 0, uint32_t imm = 0) {
    return gpuemu_v1_word(code, d, a, b, imm);
}

gpuemu_status run(gpuemu_context *ctx, std::span<const uint64_t> code,
                  uint32_t threads = 1, gpuemu_addr addr = 0, uint64_t budget = 0,
                  gpuemu_stats *stats = nullptr) {
    const gpuemu_launch job{code.data(), code.size(), threads, {addr, 0, 0}, budget};
    return gpuemu_dispatch(ctx, &job, stats);
}

void arguments(gpuemu_context *ctx) {
    gpuemu_context *out = nullptr;
    CHECK(gpuemu_create_context(nullptr, &out) == GPUEMU_INVALID_ARGUMENT);
    CHECK(gpuemu_create_context(gpuemu_get_device(), nullptr) == GPUEMU_INVALID_ARGUMENT);
    gpuemu_destroy_context(nullptr);
    gpuemu_addr addr = 0;
    CHECK(gpuemu_alloc(nullptr, 1, &addr) == GPUEMU_INVALID_ARGUMENT);
    CHECK(gpuemu_alloc(ctx, 1, nullptr) == GPUEMU_INVALID_ARGUMENT);
    CHECK(gpuemu_alloc(ctx, 0, &addr) == GPUEMU_INVALID_ARGUMENT);
    CHECK(gpuemu_alloc(ctx, SIZE_MAX, &addr) == GPUEMU_OUT_OF_MEMORY);
    CHECK(gpuemu_map(ctx, 0, &addr, 4) == GPUEMU_INVALID_ARGUMENT);
    CHECK(gpuemu_map(ctx, 8, nullptr, 4) == GPUEMU_INVALID_ARGUMENT);
    CHECK(gpuemu_upload(ctx, 1, nullptr, 1) == GPUEMU_INVALID_ARGUMENT);
    CHECK(gpuemu_download(ctx, nullptr, 1, 1) == GPUEMU_INVALID_ARGUMENT);
    CHECK(gpuemu_download(ctx, &addr, 1, 0) == GPUEMU_INVALID_ARGUMENT);
    CHECK(gpuemu_dispatch(ctx, nullptr, nullptr) == GPUEMU_INVALID_ARGUMENT);
    const uint64_t end = GPUEMU_END;
    gpuemu_launch job{&end, 1, 0, {}, 0};
    CHECK(gpuemu_dispatch(ctx, &job, nullptr) == GPUEMU_INVALID_ARGUMENT);
    job.threads = 1;
    job.code_words = GPUEMU_V1_MAX_WORDS + 1;
    CHECK(gpuemu_dispatch(ctx, &job, nullptr) == GPUEMU_INVALID_ARGUMENT);
    job.code_words = 0;
    CHECK(gpuemu_dispatch(ctx, &job, nullptr) == GPUEMU_INVALID_ARGUMENT);
    job.code_words = 1;
    job.code = nullptr;
    CHECK(gpuemu_dispatch(ctx, &job, nullptr) == GPUEMU_INVALID_ARGUMENT);
    CHECK(run(ctx, {&end, 1}) == GPUEMU_OK);
    CHECK(std::string_view(gpuemu_last_error()).empty());
}

void memory(gpuemu_context *ctx) {
    auto other = context();
    gpuemu_addr addr = 0;
    uint32_t value = 123;
    CHECK(gpuemu_alloc(ctx, 9, &addr) == GPUEMU_OK);
    CHECK(addr > UINT32_MAX && addr % 256 == 0);
    CHECK(gpuemu_download(ctx, &value, addr + 5, 4) == GPUEMU_OK && value == 0);
    value = 987;
    CHECK(gpuemu_upload(ctx, addr + 5, &value, 4) == GPUEMU_OK);
    CHECK(gpuemu_upload(ctx, addr + 6, &value, 4) == GPUEMU_MEMORY_FAULT);
    CHECK(gpuemu_download(ctx, &value, addr + 9, 1) == GPUEMU_MEMORY_FAULT);
    CHECK(gpuemu_download(other.get(), &value, addr, 4) == GPUEMU_MEMORY_FAULT);
    gpuemu_addr addr2 = 0;
    CHECK(gpuemu_alloc(other.get(), 9, &addr2) == GPUEMU_OK && addr2 == addr);
    CHECK(gpuemu_download(other.get(), &value, addr2 + 5, 4) == GPUEMU_OK && value == 0);
    CHECK(gpuemu_download(ctx, &value, addr + 5, 4) == GPUEMU_OK && value == 987);
    CHECK(gpuemu_free(ctx, addr + 1) == GPUEMU_MEMORY_FAULT);
    CHECK(gpuemu_free(ctx, addr) == GPUEMU_OK);
    CHECK(gpuemu_free(ctx, addr) == GPUEMU_MEMORY_FAULT);
    CHECK(gpuemu_download(ctx, &value, addr, 1) == GPUEMU_MEMORY_FAULT);
}

void mappings(gpuemu_context *ctx) {
    uint32_t host[4] = {1, 2, 3, 4};
    constexpr gpuemu_addr base = UINT64_C(1) << 32;
    CHECK(gpuemu_map(ctx, base, host, sizeof host) == GPUEMU_OK);
    CHECK(gpuemu_map(ctx, base, host, 1) == GPUEMU_INVALID_ARGUMENT);
    CHECK(gpuemu_map(ctx, base - 1, host, 2) == GPUEMU_INVALID_ARGUMENT);
    CHECK(gpuemu_map(ctx, base + 15, host, 2) == GPUEMU_INVALID_ARGUMENT);
    CHECK(gpuemu_map(ctx, base + 16, host, 4) == GPUEMU_OK);
    CHECK(gpuemu_upload(ctx, base + 4, host, 12) == GPUEMU_OK);
    CHECK(host[1] == 1 && host[2] == 2 && host[3] == 3);
    CHECK(gpuemu_download(ctx, host, base + 15, 2) == GPUEMU_MEMORY_FAULT);
    gpuemu_addr addr = 0;
    CHECK(gpuemu_alloc(ctx, 256, &addr) == GPUEMU_OK && addr == base + 256);
    const uint64_t jump[] = {op(GPUEMU_MOVI, 1, 0, 0, 4), op(GPUEMU_LD, 2, 1), GPUEMU_END};
    CHECK(run(ctx, jump, 1, base) == GPUEMU_MEMORY_FAULT);
    CHECK(error_has("pc=1") && error_has("out of bounds"));
    CHECK(gpuemu_free(ctx, base) == GPUEMU_OK && host[3] == 3);
    CHECK(gpuemu_free(ctx, base + 16) == GPUEMU_OK);
}

void overflow(gpuemu_context *ctx) {
    uint32_t host = 91;
    CHECK(gpuemu_map(ctx, UINT64_MAX - 2, &host, 4) == GPUEMU_INVALID_ARGUMENT);
    CHECK(gpuemu_map(ctx, UINT64_MAX - 3, &host, 4) == GPUEMU_OK);
    CHECK(gpuemu_upload(ctx, UINT64_MAX - 3, &host, 4) == GPUEMU_OK);
    CHECK(gpuemu_download(ctx, &host, UINT64_MAX, 2) == GPUEMU_MEMORY_FAULT);
    CHECK(error_has("overflow"));
    CHECK(gpuemu_upload(ctx, 2, &host, SIZE_MAX) == GPUEMU_MEMORY_FAULT);
    const uint64_t code[] = {op(GPUEMU_TID), op(GPUEMU_LD, 1), GPUEMU_END};
    CHECK(run(ctx, code, 2, UINT64_MAX - 3) == GPUEMU_MEMORY_FAULT);
    CHECK(error_has("lane=1") && error_has("overflow"));
    CHECK(gpuemu_free(ctx, UINT64_MAX - 3) == GPUEMU_OK);
    const uint64_t end[] = {GPUEMU_END};
    gpuemu_stats stats{};
    CHECK(run(ctx, end, UINT32_MAX, 0, 1, &stats) == GPUEMU_STEP_LIMIT);
    CHECK(stats.steps == 1 && stats.groups == 1 && error_has("group=1 pc=0"));
}

void bad_code(gpuemu_context *ctx) {
    CHECK(op(GPUEMU_MUL, 3, 1, 2) == 0x02010311);
    const auto bad = [&](uint64_t word, std::string_view message) {
        const uint64_t code[] = {GPUEMU_END, word}; // Even unreachable words are checked.
        CHECK(run(ctx, code) == GPUEMU_INVALID_INSTRUCTION);
        CHECK(error_has("pc=1") && error_has(message));
    };
    bad(0xff, "opcode");
    bad(op(GPUEMU_ADD, 16, 1, 2), "register");
    bad(op(GPUEMU_LD, 1, 255), "register");
    bad(op(GPUEMU_ST, 0, 1, 16), "register");
    bad(op(GPUEMU_TID, 1, 1), "reserved");
    bad(op(GPUEMU_LD, 1, 0, 0, 3), "slot");
    bad(op(GPUEMU_ST, 0, 0, 0, UINT32_MAX), "slot");
    bad(op(GPUEMU_JMP, 0, 0, 0, 2), "target");
    bad(op(GPUEMU_BANY, 0, 5, 0, UINT32_MAX), "target");
    const uint64_t code[] = {op(GPUEMU_LANE)};
    CHECK(run(ctx, code) == GPUEMU_INVALID_INSTRUCTION);
    CHECK(error_has("group=0 pc=1") && error_has("without END"));
}

void faults(gpuemu_context *ctx) {
    gpuemu_addr addr = 0;
    CHECK(gpuemu_alloc(ctx, 17 * 4, &addr) == GPUEMU_OK);
    const uint64_t read[] = {GPUEMU_TID, op(GPUEMU_LD, 1), GPUEMU_END};
    CHECK(run(ctx, read, 18, addr) == GPUEMU_MEMORY_FAULT);
    CHECK(error_has("group=1 pc=1 lane=1 LD slot=0") && error_has("address=0x"));
    CHECK(run(ctx, read, 1, addr + 1) == GPUEMU_MEMORY_FAULT && error_has("unaligned"));
    CHECK(run(ctx, read) == GPUEMU_MEMORY_FAULT && error_has("lane=0"));
    const uint64_t write[] = {GPUEMU_TID, op(GPUEMU_ST), GPUEMU_END};
    gpuemu_stats stats{};
    CHECK(run(ctx, write, 32, addr, 0, &stats) == GPUEMU_MEMORY_FAULT);
    CHECK(error_has("group=1 pc=1 lane=1 ST slot=0") && stats.groups == 1 && stats.steps == 4);
    uint32_t last = 0;
    CHECK(gpuemu_download(ctx, &last, addr + 64, 4) == GPUEMU_OK && last == 16);
}

void control(gpuemu_context *ctx) {
    const uint64_t spin[] = {GPUEMU_JMP};
    gpuemu_stats stats{};
    CHECK(run(ctx, spin, 1, 0, 37, &stats) == GPUEMU_STEP_LIMIT);
    CHECK(stats.steps == 37 && stats.groups == 0 && error_has("group=0 pc=0"));
    uint32_t result = 0;
    CHECK(gpuemu_map(ctx, 4, &result, 4) == GPUEMU_OK);
    const uint64_t loop[] = {
        op(GPUEMU_MOVI, 1, 0, 0, 3), op(GPUEMU_MOVI, 2, 0, 0, 1),
        op(GPUEMU_ADD, 3, 3, 1), op(GPUEMU_SUB, 1, 1, 2), op(GPUEMU_BANY, 0, 1, 0, 2),
        op(GPUEMU_JMP, 0, 0, 0, 7), op(GPUEMU_MOVI, 3),
        op(GPUEMU_ST, 0, 3, 0), GPUEMU_END
    };
    CHECK(run(ctx, loop, 1, 4, 14, &stats) == GPUEMU_OK);
    CHECK(stats.steps == 14 && stats.groups == 1 && result == 6);
    CHECK(run(ctx, loop, 1, 4, 13) == GPUEMU_STEP_LIMIT && error_has("pc=8"));
    // Only the second lane requests the jump. The branch changes the common PC.
    const uint64_t any[] = {
        op(GPUEMU_LANE, 1), op(GPUEMU_BANY, 0, 1, 0, 3),
        op(GPUEMU_LD, 1, 0, 0, 2), GPUEMU_END
    };
    CHECK(run(ctx, any, 2) == GPUEMU_OK);
    CHECK(run(ctx, any, 1) == GPUEMU_MEMORY_FAULT && error_has("pc=2"));
    CHECK(gpuemu_free(ctx, 4) == GPUEMU_OK);
}

void mask(gpuemu_context *ctx) {
    std::array<uint32_t, 18> result;
    result.fill(UINT32_MAX);
    CHECK(gpuemu_map(ctx, 4, result.data(), sizeof result) == GPUEMU_OK);
    const uint64_t code[] = {
        GPUEMU_TID, op(GPUEMU_LANE, 1), op(GPUEMU_MOVI, 2, 0, 0, 4),
        op(GPUEMU_LT, 3, 1, 2), op(GPUEMU_MASK, 0, 3),
        op(GPUEMU_REDUCE_ADD, 0, 0), op(GPUEMU_GROUP, 4), op(GPUEMU_ST, 0, 0, 4),
        op(GPUEMU_MASK, 0, 5), op(GPUEMU_BANY, 0, 3, 0, 9),
        op(GPUEMU_LD, 0, 0, 0, 2), GPUEMU_END
    };
    CHECK(run(ctx, code, 17, 4, 24) == GPUEMU_OK);
    CHECK(result[0] == 6 && result[1] == 16 && result[2] == UINT32_MAX);
    // All active lanes see the same reduction, not a running prefix sum.
    const uint64_t broadcast[] = {
        GPUEMU_TID, op(GPUEMU_REDUCE_ADD, 1, 0), op(GPUEMU_ST, 0, 1, 0), GPUEMU_END
    };
    CHECK(run(ctx, broadcast, 17, 4) == GPUEMU_OK);
    for (unsigned i = 0; i < 16; ++i) CHECK(result[i] == 120);
    CHECK(result[16] == 16 && result[17] == UINT32_MAX);
    CHECK(gpuemu_free(ctx, 4) == GPUEMU_OK);
}

void repeat(gpuemu_context *ctx) {
    std::array<uint32_t, 33> result;
    CHECK(gpuemu_map(ctx, 4, result.data(), sizeof result) == GPUEMU_OK);
    const uint64_t code[] = {
        GPUEMU_TID, op(GPUEMU_MOVI, 1, 0, 0, UINT32_MAX),
        op(GPUEMU_MUL, 2, 0, 1), op(GPUEMU_ADD, 3, 2, 1),
        op(GPUEMU_ST, 0, 3, 0), GPUEMU_END
    };
    for (int rep = 0; rep < 32; ++rep) {
        result.fill(0);
        gpuemu_stats stats{};
        CHECK(run(ctx, code, 33, 4, 0, &stats) == GPUEMU_OK);
        CHECK(stats.groups == 3 && stats.steps == 18);
        for (uint32_t i = 0; i < result.size(); ++i) CHECK(result[i] == UINT32_MAX - i);
    }
    const uint64_t collision[] = {op(GPUEMU_TID, 1), op(GPUEMU_ST, 0, 1, 0), GPUEMU_END};
    CHECK(run(ctx, collision, 31, 4) == GPUEMU_OK && result[0] == 30);
    CHECK(gpuemu_free(ctx, 4) == GPUEMU_OK);
}

} // namespace

int main(int argc, char **argv) {
    try {
        CHECK(argc == 2);
        const std::string_view name(argv[1]);
        auto ctx = context();
        if (name == "arguments") arguments(ctx.get());
        else if (name == "memory") memory(ctx.get());
        else if (name == "mappings") mappings(ctx.get());
        else if (name == "overflow") overflow(ctx.get());
        else if (name == "bad_code") bad_code(ctx.get());
        else if (name == "faults") faults(ctx.get());
        else if (name == "control") control(ctx.get());
        else if (name == "mask") mask(ctx.get());
        else if (name == "repeat") repeat(ctx.get());
        else throw std::runtime_error("unknown test");
        return 0;
    } catch (const std::exception &e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
