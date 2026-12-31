#include <gpuemu/v3d.hpp>

#include <algorithm>
#include <bit>
#include <cstring>
#include <fstream>
#include <iostream>
#include <iterator>
#include <sstream>
#include <stdexcept>

namespace {
namespace q = gpuemu::v3d;
#define CHECK(expr) do { if (!(expr)) throw std::runtime_error( \
    "line " + std::to_string(__LINE__) + ": " #expr); } while (false)

// Independently encoded native words, cross-checked with Mesa's V3D 7.1
// disassembler. No assembler or decoder from the implementation under test.
constexpr uint64_t nop = 0x38003186bb03f000, sw = 0x38203186bb03f000;
constexpr uint64_t uniform = 0x38403186bb03f000, eidx = 0x39816184bb03f002;
constexpr uint64_t increment = 0x39e021853803f141, address = 0x3800318c3803f146;
constexpr uint64_t response = 0x38833186bb03f000, shift = 0x39e021867c03f102;
constexpr uint64_t write_data = 0x3800318bf903f103, push = 0x39e07186b703f100;

q::Program program(std::initializer_list<uint64_t> code, std::initializer_list<uint32_t> u = {}) {
    q::Program p;
    p.code = code;
    p.code.insert(p.code.end(), {sw, sw, nop, sw, nop, nop});
    p.uniforms = u;
    return p;
}

template<class F>
void expect(F action, std::string_view reason, std::string_view where = {}) {
    try { action(); }
    catch (const std::runtime_error &e) {
        std::string_view text(e.what());
        if (text.find(reason) == text.npos || text.find(where) == text.npos) throw;
        return;
    }
    throw std::runtime_error("missing error: " + std::string(reason));
}

void alu() {
    CHECK(q::disassemble(eidx).find("eidx rf4 ; nop ; ldunifrf.rf5") != std::string::npos);
    const auto p = program({
        uniform, 0x39e0004038003001, // add rf0,rf0,1 ; mov rf1,rf0
        0x384021843803f000,         // add rf4,rf0,rf0 ; nop ; ldunif
        0x39c02188f903f7c3,         // mov rf8,-1
        0x39c02189f903fa03,         // mov rf9,1.0f
        0x540002ca05249249,         // fadd rf10,rf9,rf9 ; fmul rf11,rf9,rf9
        0x2800218638208208,         // add rf6,rf8,rf8 ; multop -,rf8,rf8
        0x0c0011c6bb208000          // umul24 rf7,rf8,rf8
    }, {41, 101});
    const auto r = q::run(p);
    CHECK(r.steps == 14 && r.waves == 1);
    for (size_t l = 0; l < 16; ++l) {
        const auto &rf = r.last_rf;
        CHECK(rf[0][l] == 101 && rf[1][l] == 41 && rf[4][l] == 84);
        CHECK(rf[6][l] == UINT32_MAX - 1 && rf[7][l] == 1);
        CHECK(rf[10][l] == 0x40000000 && rf[11][l] == 0x3f800000);
    }
    // FADD and FMUL both unpack rf0.l and rf0.h. 1.5 + (-2), 1.5 * (-2).
    constexpr uint64_t halves = 0x6c0002ca0b000000;
    CHECK(q::disassemble(halves).find("rf0.l, rf0.h") != std::string::npos);
    auto half = program({uniform, halves}, {0xc0003e00});
    for (unsigned n : {15u, 16u, 17u}) {
        half.local_size = n;
        auto last = q::run(half).last_rf;
        CHECK(last[10][0] == 0xbf000000 && last[11][0] == 0xc0400000);
    }
    half.uniforms[0] = 0x3c000001;
    CHECK(q::run(half).last_rf[11][0] == 0x33800000); // 2^-24 * 1
    half.uniforms[0] = 0x3c008000;
    CHECK(q::run(half).last_rf[11][0] == 0x80000000);
    expect([&] { q::disassemble(halves | (1ull << 28)); }, "packed floating output");

    auto cvt = program({uniform, 0x38002184f603f024, 0x38002185f503f127}, {123456});
    CHECK(q::run(cvt).last_rf[5][0] == 123456);
    cvt.uniforms[0] = UINT32_MAX;
    expect([&] { q::run(cvt); }, "FTOUZ out of range", "pc=2 word=0x38002185f503f127");
}

void predicates() {
    auto p = program({eidx, push, 0x39d80248f9103083, // mov.ifa rf8,2 ; mov.ifna rf9,rf4
                      0x39c82187f903f043, push, 0x39c92188f903f1c3}, {0});
    const auto rf = q::run(p).last_rf;
    for (unsigned l = 0; l < 16; ++l) {
        CHECK(rf[7][l] == (l == 0 ? 1u : 0u));
        CHECK(rf[8][l] == (l == 0 ? 7u : 0u));
        CHECK(rf[9][l] == l);
    }
    p.groups = 7;
    p.local_size = 128;
    auto state = q::run(p);
    CHECK(state.waves == 56 && state.last_rf[3][0] == 6);
    CHECK(state.last_rf[2][15] == (127u << 25));
    CHECK(q::run(p).last_rf == state.last_rf);
}

void control() {
    // BU +8 consumes its own uniform and skips one more word on a taken branch.
    auto p = program({0x020000080000d000, increment, increment, increment, increment,
                      uniform}, {4, 1111, 2222});
    auto r = q::run(p);
    CHECK(r.last_rf[5][0] == 3 && r.last_rf[0][0] == 2222 && r.steps == 11);
    p.code[0] = 0x0200000e0000d000; // any A, all lanes initially false
    r = q::run(p);
    CHECK(r.last_rf[5][0] == 4 && r.last_rf[0][0] == 1111 && r.steps == 12);
    p = program({0x39c02185f903f0c3, 0x39e061853c03f141, // 3, then sub.pushz
                 0x02ffffddff001000, nop, nop, nop});    // any !A, -40 bytes
    r = q::run(p);
    CHECK(r.last_rf[5][0] == 0 && r.steps == 22);
    auto single = program({});
    single.single_segment = true;
    single.code = {sw, increment, increment};
    CHECK(q::run(single).last_rf[5][0] == 2);
}

void memory() {
    std::array<uint32_t, 32> mem{};
    for (uint32_t i = 0; i < mem.size(); ++i) mem[i] = i + 47;
    const q::Buffer map[] = {{0x4000, mem}};
    auto p = program({eidx, shift, address, 0x39817186bb03f000, address,
                      response, 0x38837186bb03f000}, {0x4000, 0x4040});
    auto r = q::run(p, map);
    for (uint32_t l = 0; l < 16; ++l) {
        CHECK(r.last_rf[12][l] == l + 47 && r.last_rf[13][l] == l + 63);
    }
    // TMUAU explicitly requests two consecutive words per lane.
    p = program({eidx, shift, 0x3800318d3803f146, response, 0x38837186bb03f000},
                {0x4000, 0xfffffffa});
    r = q::run(p, map);
    CHECK(r.last_rf[12][15] == 62 && r.last_rf[13][15] == 63);
    p.uniforms[1] = 0x1234;
    expect([&] { q::run(p, map); }, "configuration", "pc=2 word=");
    // Only lane zero is allowed to store. Unmasked addresses beyond the mapping would fault.
    p = program({eidx, shift, push, write_data, 0x3808318c3803f146}, {0x407c});
    q::run(p, map);
    CHECK(mem.back() == 0 && mem[30] == 77);
    p.code[4] = address;
    expect([&] { q::run(p, map); }, "lane=1", "pc=4 word=0x3800318c3803f146");
    const q::Buffer bad[] = {{0xfffffffc, mem}};
    expect([&] { q::run(p, bad); }, "overflowing");
}

void barriers() {
    constexpr uint64_t sync = 0x38203192bb03f00e; // barrierid syncb ; thrsw
    constexpr uint64_t wait = 0x38002189bb03f00f;
    CHECK(q::disassemble(sync).find("barrierid syncb") != std::string::npos);
    // Two independent waves take different paths. Wave 1 skips the rendezvous.
    auto p = program({0x38007186f903f083, 0x0200001b00001000, nop, nop, nop,
                      sync, nop, nop});
    p.local_size = 32;
    expect([&]{ q::run(p); }, "no progress", "wave=0 pc=5 barrier round=0");
    p.code.insert(p.code.begin()+8, {sync, nop, nop});
    expect([&]{ q::run(p); }, "differs", "wave=1 pc=8");
    p.code[5] = p.code[8] = wait; // a TMU wait never requires a peer
    CHECK(q::run(p).waves == 2);
    // Repeat the same PC three times. The last physical wave has one lane.
    p = program({0x39c02185f903f0c3, sync, nop, nop, 0x39e061853c03f141,
                 0x02ffffc5ff001000, nop, nop, nop});
    p.local_size = 17;
    std::ostringstream log;
    CHECK(q::run(p, {}, 200, &log).waves == 2);
    CHECK(log.str().find("wave=1 pc=1 barrier-release round=2") != std::string::npos);
    expect([&]{ q::run(p, {}, 4); }, "step limit", "wave=1 pc=0");
    expect([]{ q::run(program({0x38003192bb03f00e})); }, "non-terminal THRSW");
    expect([]{ q::run(program({0x38283192bb03f00e})); }, "unconditional BARRIERID");
    expect([]{ q::run(program({0x38003192f903f103})); }, "unconditional BARRIERID");
    expect([&]{ q::run(program({write_data, sync, nop, nop})); }, "outstanding TMU");
    expect([&]{ q::run(program({sync, sw, nop})); }, "barrier delay slot");
}

void atomics() {
    constexpr uint64_t atomic = 0x3800318df903f143; // mov tmuau,rf5
    constexpr uint64_t sync = 0x38203192bb03f00e;
    uint32_t count = 0;
    const q::Buffer global[] = {{0x1000, {&count, 1}}};
    for (uint32_t n : {1u, 15u, 16u, 17u, 255u, 256u}) {
        auto p = program({eidx, atomic, response, sync, nop, nop,
                          0x3800318cf903f143, response}, {0x1000, 0xffffffc7});
        p.groups = 3;
        p.local_size = n;
        for (bool reverse : {false, true}) {
            p.reverse = reverse;
            count = 0;
            const auto r = q::run(p, global);
            CHECK(r.waves == 3*((n+15)/16) && count == 3*n);
            CHECK(r.last_rf[12][0] == count);
            // Same native addresses, now in a separate window for each group.
            p.shared_base = 0x1000;
            p.shared_bytes = 4;
            CHECK(q::run(p).last_rf[12][0] == n);
            expect([&]{ q::run(p, global); }, "overlap");
            p.shared_base = p.shared_bytes = 0;
        }
    }
    auto p = program({eidx, atomic, response}, {0x1000, 0xffffffc7});
    count = UINT32_MAX;
    const auto r = q::run(p, global);
    CHECK(count == 15 && r.last_rf[12][0] == UINT32_MAX && r.last_rf[12][15] == 14);
    p.uniforms[1] = 0xffffffcf;
    CHECK(q::run(p, global).last_rf[12][15] == 0 && count == UINT32_MAX);
    p.uniforms[1] = 0xffffff87; // no data would mean prefetch
    expect([&]{ q::run(p, global); }, "cache request");
    p.code.insert(p.code.begin()+1, write_data);
    count = 7;
    CHECK(q::run(p, global).last_rf[12][2] == 8 && count == 127);
    p.uniforms[1] = 0xffffffc7; // AND with TMUD
    CHECK(q::run(p, global).last_rf[12][0] == 127 && count == 0);
    p.uniforms[1] = 0xffffffcf; // OR with TMUD
    CHECK(q::run(p, global).last_rf[12][0] == 0 && count == 15);
    p.code.insert(p.code.begin()+1, write_data);
    expect([&]{ q::run(p, global); }, "atomic TMUD count");
    p = program({eidx, push, 0x3808318df903f143, response}, {0x1000, 0xffffffc7});
    CHECK(q::run(p, global).last_rf[12][0] == 15 && count == 16);
    p.uniforms[0] += 2;
    expect([&]{ q::run(p, global); }, "atomic lane=0", "unaligned");
    p.uniforms[0] = 0x2000;
    expect([&]{ q::run(p, global); }, "atomic lane=0", "out of bounds");
    p.shared_base = 0xfffffffc;
    p.shared_bytes = 8;
    expect([&]{ q::run(p, global); }, "shared memory window");
    p = program({});
    p.groups = p.groups_y = p.groups_z = 65535;
    expect([&]{ q::run(p); }, "dispatch shape");
}

void faults() {
    for (uint64_t word : {0ULL, 0x39c02189f903fc03ULL, 0x38203192bb03f00dULL,
                          0x3b803186bb03f000ULL, 0x38043186bb03f000ULL,
                          0x0200000800000000ULL, 0x38003186ff03f000ULL}) {
        expect([&] { q::run(program({nop, word})); }, "pc=1", "word=0x");
    }
    expect([] { q::run(program({response})); }, "empty response", "pc=0 word=");
    expect([] { q::run(program({uniform})); }, "uniform stream exhausted", "pc=0 word=");
    expect([] { q::run(program({write_data})); }, "unconsumed", "pc=6 word=");
    expect([] { q::run(program({0x020000080000d000, nop, nop, nop}, {6})); },
           "uniform target", "pc=0 word=");
    expect([] { q::run(program({0x0200100000001000})); }, "branch target", "pc=0 word=");
    expect([] { q::run(program({0x02ffffe0ff001000, nop, nop, nop}), {}, 31); },
           "step limit", "pc=3 word=");
    expect([] { q::run(program({sw})); }, "consecutive", "pc=2 word=");
    expect([] { q::run(program({0x0200000800001000, uniform, nop, nop, nop}, {10})); },
           "uniform operation in branch delay slot", "pc=1 word=");
    expect([] { q::run(program({0x39e0000038003001})); }, "overlapping ADD", "pc=0 word=");
    auto p = program({});
    p.code.pop_back();
    expect([&] { q::run(p); }, "missing thread end", "pc=4 word=");
    p.local_size = 257;
    expect([&] { q::run(p); }, "dispatch shape");
}

using Bytes = std::vector<uint8_t>;

Bytes read_image(const char *path) {
    std::ifstream file(path, std::ios::binary);
    CHECK(file.good());
    return Bytes(std::istreambuf_iterator<char>(file), {});
}

void put(Bytes &data, size_t pos, uint32_t value) {
    CHECK(pos + 4 <= data.size());
    std::memcpy(data.data() + pos, &value, 4);
}

void image(const Bytes &data) {
    const uint32_t args[] = {4, 8, 12, 1};
    auto code = q::extract(data, "pair_add");
    CHECK(code.size() == 33 && code.front() == uniform);
    uint32_t first_blob = 0;
    std::memcpy(&first_blob, data.data() + 32 + 128, 4);
    CHECK(first_blob == 32 + 584 * 4 && first_blob + 684 + code.size() * 8 <= data.size());
    auto p = q::bind(data, "pair_add", args, 129);
    CHECK(p.groups == 2 && p.local_size == 128 && p.code == code);
    // Keep the same name and metadata. Changing only PC 23 changes the result.
    Bytes edited = data;
    const uint64_t mul = 0x542013c6bb34e000;
    CHECK(code.at(23) == 0x3820218f0503f34e);
    std::memcpy(edited.data() + first_blob + 684 + 23 * 8, &mul, 8);
    uint32_t x = std::bit_cast<uint32_t>(3.0f), y = std::bit_cast<uint32_t>(5.0f), z = 0;
    const q::Buffer maps[] = {{4, {&x, 1}}, {8, {&y, 1}}, {12, {&z, 1}}};
    q::run(q::bind(data, "pair_add", args, 1), maps);
    CHECK(std::bit_cast<float>(z) == 8.0f);
    q::run(q::bind(edited, "pair_add", args, 1), maps);
    CHECK(std::bit_cast<float>(z) == 15.0f);
    expect([&] { q::extract(data, "missing"); }, "kernel not found");
    expect([&] { q::bind(data, "pair_add", {}, 1); }, "argument count");

    Bytes fat(40, 0);
    fat.insert(fat.end(), data.begin(), data.end());
    put(fat, 0, 0x5441464b); put(fat, 4, 0x10001); put(fat, 8, uint32_t(fat.size()));
    put(fat, 12, 71); put(fat, 16, 4); put(fat, 20, 40); put(fat, 24, uint32_t(data.size()));
    CHECK(q::extract(fat, "pair_add") == code);
    put(fat, 12, 42);
    expect([&] { q::extract(fat, "pair_add"); }, "arch=71");
    put(fat, 12, 71); put(fat, 20, 0xfffffff8);
    expect([&] { q::extract(fat, "pair_add"); }, "out-of-range");
    for (auto len : {0u, 4u, 31u, 32u, 80u, 5000u}) {
        expect([&] { q::extract(std::span(data).first(len), "pair_add"); }, "");
    }
    for (auto pos : {16u, 160u, 164u, 192u, 478u, 486u, first_blob, first_blob + 608u,
                     first_blob + 612u, first_blob + 616u}) {
        Bytes corrupt = data;
        put(corrupt, pos, UINT32_MAX);
        expect([&] { q::extract(corrupt, "pair_add"); }, "invalid");
    }
    Bytes corrupt = data;
    put(corrupt, first_blob + 684 + 33 * 8, 33);
    expect([&] { q::bind(corrupt, "pair_add", args, 129); }, "QUNIFORM");
}

void probes(const Bytes &image) {
    for (uint32_t n : {1u, 15u, 16u, 17u, 127u, 128u, 129u, 1003u}) {
        std::vector<uint32_t> x(n), p(n+1), qout(n+1);
        const q::Buffer maps[] = {{0x1000, x}, {0x2000, p}, {0x3000, qout}};
        const uint32_t args[] = {0x1000, 0x2000, 0x3000, n};
        const uint32_t hist_args[] = {0x1000, 0x2000, n};
        auto fence = q::bind(image, "fence_probe", args, n);
        auto hist = q::bind(image, "atomic_hist", hist_args, n);
        for (bool reverse : {false, true}) {
            fence.reverse = hist.reverse = reverse;
            std::fill(p.begin(), p.end(), 0xdeadbeef);
            std::fill(qout.begin(), qout.end(), 0xdeadbeef);
            q::run(fence, maps);
            for (uint32_t i = 0; i < n; ++i) {
                CHECK(p[i] == i*3+1);
                CHECK(qout[i] == ((i^1) < n ? (i^1) : i)*3+1);
            }
            CHECK(p[n] == 0xdeadbeef && qout[n] == 0xdeadbeef);
            p[0] = 9;
            q::run(hist, maps);
            CHECK(p[0] == n+9 && p[1] == (n == 1 ? 0xdeadbeefu : 4u));
        }
    }
}

// Reproduce the input values and dispatch geometry of the EwokOS vec_add
// board check, including both interior pointers. Check guard words too.
void offset(const Bytes &data, std::string_view entry) {
    constexpr unsigned n = 1027;
    std::array<uint32_t, n + 1> x{}, y{}, out{};
    for (unsigned i = 0; i <= n; ++i) {
        x[i] = std::bit_cast<uint32_t>(float(i) / 4);
        y[i] = std::bit_cast<uint32_t>(float(n - i) / 2);
    }
    const q::Buffer buffers[] = {{0x10000, x}, {0x20000, y}, {0x30000, out}};
    for (unsigned skip : {0u, 1u}) {
        out.fill(0xa5a5a5a5);
        const auto delta = 4 * skip;
        const uint32_t args[] = {0x10000 + delta, 0x20000 + delta, 0x30000 + delta, n};
        auto p = q::bind(data, entry, args, 5 * 256);
        CHECK(q::run(p, buffers).waves == 80);
        for (unsigned i = skip; i < n + skip; ++i)
            CHECK(std::bit_cast<float>(out[i]) == 513.5f - float(i) / 4);
        CHECK(out[skip ? 0 : n] == 0xa5a5a5a5);
    }
}
} // namespace

int main(int argc, char **argv) {
    try {
        CHECK(argc >= 2);
        std::string_view name = argv[1];
        if (name == "alu") alu();
        else if (name == "predicates") predicates();
        else if (name == "control") control();
        else if (name == "memory") memory();
        else if (name == "barriers") barriers();
        else if (name == "atomics") atomics();
        else if (name == "faults") faults();
        else if (name == "image" && argc == 3) image(read_image(argv[2]));
        else if (name == "probes" && argc == 3) probes(read_image(argv[2]));
        else if (name == "offset" && argc == 4) offset(read_image(argv[2]), argv[3]);
        else throw std::runtime_error("invalid test");
        return 0;
    } catch (const std::exception &e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
