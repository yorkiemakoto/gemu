#include <gemu/trace.hpp>

#include <bit>
#include <cstring>
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>

namespace q = gemu::v3d;
using Bytes = std::vector<uint8_t>;

#define CHECK(expr) do { if (!(expr)) throw std::runtime_error( \
    "line " + std::to_string(__LINE__) + ": " #expr); } while (false)

template<class F>
void fails(F action, std::string_view message) {
    try { action(); }
    catch (const std::runtime_error &e) {
        if (std::string_view(e.what()).find(message) != std::string_view::npos) return;
        throw;
    }
    throw std::runtime_error("missing error: " + std::string(message));
}

void edit(Bytes &data, size_t pos, uint32_t value) {
    std::memcpy(&data.at(pos), &value, 4);
}

void test(const Bytes &bytes) {
    constexpr size_t image = 64, params = image + 7508, bo = params + 8;
    constexpr size_t bindings = bo + 3 * (12 + 4096), status = bindings + 24;
    CHECK(bytes.size() == status + 8 + 4096);
    auto parsed = q::parse_trace(bytes);
    auto &job = parsed.dispatch;
    CHECK(parsed.hardware && job.entry == "pair_add" && job.code.size() == 33);
    CHECK(job.csd.cfg[3] == 0x7180 && job.csd.cfg[4] == 64 && (job.csd.cfg[5]&7) == 5);
    CHECK(job.uniforms == std::vector<uint32_t>({65535,25,128,1003,12,0x40000004,0x40002000,0x40004000}));
    auto baseline = q::replay(job);
    CHECK(baseline.outputs == parsed.expected && baseline.fence.steps == 2099);
    parsed.expected[0][0] ^= 1;
    CHECK(q::replay(job).outputs == baseline.outputs);
    for (auto cut : {size_t(0), size_t(55), image, params, bo, bindings, status, bytes.size()-1})
        fails([&]{ q::parse_trace(std::span(bytes).first(cut)); }, "truncated");
    auto invalid = [&](size_t pos, uint32_t value, std::string_view reason) {
        auto bad = bytes;
        edit(bad, pos, value);
        fails([&]{ q::parse_trace(bad); }, reason);
    };
    invalid(8, 2, "version");
    invalid(12, 42, "architecture");
    invalid(16, 0, "layer");
    invalid(20, 65536, "shape");
    invalid(24, 2, "shape");
    invalid(32, 64, "incompatible");
    invalid(40, UINT32_MAX, "truncated");
    invalid(44, UINT32_MAX, "section counts");
    invalid(image + 2368 + 16, 1, "GPD3");
    invalid(bo, 0xfffffffc, "BO");
    invalid(bo + 8, 4, "BO");
    invalid(bo + 4108, 0x10004, "overlapping");
    invalid(bindings, 0x10001, "relocation");
    invalid(bindings, 0x11000, "relocation");
    invalid(bindings + 4, 4096, "span");
    invalid(bindings + 4, UINT32_MAX, "span");
    invalid(status, UINT32_MAX, "dispatch=-1");
    invalid(status + 4, 2, "finish=2");
    auto extra = bytes;
    extra.push_back(0);
    fails([&]{ q::parse_trace(extra); }, "trailing");

    // Simulate a different producer reusing the same subrange for x and y.
    auto alias = bytes;
    edit(alias, 16, 2);
    edit(alias, bindings + 8, 0x10004);
    edit(alias, bindings + 12, 4092);
    auto both = q::parse_trace(alias);
    CHECK(!both.hardware && both.dispatch.uniforms[5] == both.dispatch.uniforms[6]);
    auto twice = q::replay(both.dispatch);
    CHECK(std::bit_cast<float>(twice.outputs[0][0]) == -31.5f);
    auto shifted = bytes;
    edit(shifted, bo, 0x40000000);
    edit(shifted, bindings, 0x40000004);
    auto moved = q::parse_trace(shifted);
    CHECK(moved.dispatch.buffers[0].address != 0x40000000);
    CHECK(q::replay(moved.dispatch).outputs == baseline.outputs);

    // Change only the selected instruction. The captured result must not leak in.
    CHECK(job.code[23] == 0x3820218f0503f34e);
    job.code[23] = 0x542013c6bb34e000;
    CHECK(std::bit_cast<float>(q::replay(job).outputs[0][0]) == (-15.75f * -2.25f));
    job.code[23] = 0;
    fails([&]{ q::replay(job); }, "pc=23");
    auto denied = q::parse_trace(bytes).dispatch;
    denied.buffers[0].permissions = GEMU_WRITE;
    fails([&]{ q::replay(denied); }, "read denied");
    for (uint32_t n : {15u, 16u, 17u}) {
        auto short_run = bytes;
        edit(short_run, params, n);
        auto result = q::replay(q::parse_trace(short_run).dispatch);
        for (unsigned i = 0; i < 1024; ++i)
            CHECK(result.outputs[0][i] == (i < n ? baseline.outputs[0][i] : 0xdeadbeefu));
    }
}

int main(int argc, char **argv) {
    try {
        CHECK(argc == 2);
        std::ifstream file(argv[1], std::ios::binary);
        test(Bytes(std::istreambuf_iterator<char>(file), {}));
        return 0;
    } catch (const std::exception &e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
