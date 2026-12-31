#include <gemu/trace.hpp>

#include <algorithm>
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
    invalid(24, 0, "shape");
    invalid(28, 65536, "shape");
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

Bytes load(const char *path) {
    std::ifstream file(path, std::ios::binary);
    CHECK(file.good());
    return Bytes(std::istreambuf_iterator<char>(file), {});
}

void workgroups(const Bytes &exchange, const Bytes &tickets, const Bytes &coords) {
    auto capture = q::parse_trace(exchange);
    auto job = capture.dispatch;
    std::vector<gemu_event> events;
    job.csd.user = &events;
    job.csd.observe = [](void *p, const gemu_event *e) {
        static_cast<std::vector<gemu_event> *>(p)->push_back(*e);
    };
    CHECK(q::replay(job).outputs == capture.expected);
    unsigned arrived[3][2]{}, released[3][2]{};
    for (auto &e : events) {
        if (e.kind != GEMU_BARRIER_WAIT && e.kind != GEMU_BARRIER_RELEASE) continue;
        CHECK(e.group < 3 && e.wave < 8 && e.lane == UINT32_MAX && e.value < 2);
        CHECK(e.pc == (e.value ? 31 : 19) && e.instruction == job.code.at(e.pc));
        unsigned &mask = arrived[e.group][e.value];
        if (e.kind == GEMU_BARRIER_WAIT) {
            CHECK(!(mask & (1u << e.wave)));
            mask |= 1u << e.wave;
        } else {
            CHECK(mask == 255);
            released[e.group][e.value] |= 1u << e.wave;
        }
    }
    for (auto &group : released) CHECK(group[0] == 255 && group[1] == 255);
    job.options.reverse = 1;
    CHECK(q::replay(job).outputs == capture.expected);
    // Keep TMUWT, replace only the first SYNCB with NOP. A wave can now
    // read an adjacent wave's untouched data before it gets to run.
    job.code[19] = 0x38003186bb03f000;
    CHECK(q::replay(job).outputs != capture.expected);
    job.options.reverse = 2;
    fails([&]{ q::replay(job); }, "schedule");

    job = q::parse_trace(tickets).dispatch;
    for (unsigned access : {GEMU_WRITE, GEMU_READ}) {
        job.buffers[0].permissions = access;
        fails([&]{ q::replay(job); }, access == GEMU_WRITE ? "read denied" : "write denied");
    }
    job.buffers[0].permissions = 3;
    job.uniforms[6] = 0xffffffdf;
    fails([&]{ q::replay(job); }, "unsupported TMU configuration");

    auto grid = q::parse_trace(coords);
    auto &cfg = grid.dispatch.csd.cfg;
    CHECK(cfg[0] == 2u<<16 && cfg[1] == 2u<<16 && cfg[2] == 2u<<16 && cfg[4] == 16);
    CHECK(q::replay(grid.dispatch).outputs == grid.expected);
    cfg[4] = 4;
    fails([&]{ q::replay(grid.dispatch); }, "batch");
    auto overflow = coords;
    for (size_t pos : {20u, 24u, 28u}) edit(overflow, pos, 65535);
    fails([&]{ q::parse_trace(overflow); }, "shape");

    // Exercise the invocation API with the same 8x2x2 native local shape.
    auto image = std::span(coords).subspan(56 + grid.dispatch.entry.size(), 616 + 1124);
    std::vector<uint32_t> out(258);
    const q::Buffer map[] = {{0x1000, out}};
    for (uint32_t depth : {1u, 2u}) {
        std::fill(out.begin(), out.end(), 0xdeadbeef);
        uint32_t n = depth * 128 - 3;
        const uint32_t args[] = {0x1004, n};
        auto p = q::bind_nd(image, "coords", args, {15, 3, 2*depth-1});
        CHECK(p.groups == 2 && p.groups_y == 2 && p.groups_z == depth && p.local_size == 32);
        p.reverse = true;
        CHECK(q::run(p, map).waves == 8*depth);
        CHECK(out.front() == 0xdeadbeef);
        for (unsigned i = 0; i < out.size()-1; ++i) {
            unsigned xyz = i%16 + 256*((i/16)%4) + 65536*(i/64);
            CHECK(out[i+1] == (i < n ? xyz : 0xdeadbeef));
        }
        fails([&]{ q::bind_nd(image, "coords", args, {15, 0, 1}); }, "invocation count");
        fails([&]{ q::bind_nd(image, "coords", args, {15, UINT32_MAX, 1}); }, "shape");
    }
}

int main(int argc, char **argv) {
    try {
        CHECK(argc == 2 || argc == 4);
        if (argc == 2) test(load(argv[1]));
        else workgroups(load(argv[1]), load(argv[2]), load(argv[3]));
        return 0;
    } catch (const std::exception &e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
