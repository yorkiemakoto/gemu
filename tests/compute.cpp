#include <gemu/backend.hpp>
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <fstream>
#include <iostream>
#include <random>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
using namespace gemu::compute;
using Bytes = std::vector<uint8_t>;
using Words = std::vector<uint32_t>;

void require(bool ok, const std::string &what) {
    if (!ok) throw std::runtime_error(what);
}
template<class F> void fails(std::string_view reason, F fn) {
    try { fn(); }
    catch (const std::runtime_error &e) {
        if (std::string_view(e.what()).find(reason) != reason.npos) return;
        throw std::runtime_error("expected " + std::string(reason) + ", got " + e.what());
    }
    throw std::runtime_error("unexpected success: " + std::string(reason));
}

Bytes read(const std::string &path) {
    std::ifstream f(path, std::ios::binary);
    require(bool(f), "cannot open " + path);
    return {std::istreambuf_iterator<char>(f), {}};
}

constexpr uint32_t sentinel = 0x88888888;
uint32_t bits(float x) { return std::bit_cast<uint32_t>(x); }
float fp(uint32_t x) { return std::bit_cast<float>(x); }

struct Check {
    std::string_view entry;
    bool floating;
};

uint32_t reference(std::string_view name, const Words &a, const Words &b, unsigned i) {
    if (name == "pair_add") return bits(fp(a[i]) + fp(b[i]));
    if (name == "pair_mul") return bits(fp(a[i]) * fp(b[i]));
    if (name == "saxpy") return bits(std::fma(fp(a[i]), fp(0x3f800001), fp(b[i])));
    if (name == "dot4") {
        const auto prod = [&](unsigned j) { return fp(a[i * 4 + j]) * fp(b[i * 4 + j]); };
        const float p0 = prod(0), p1 = prod(1), p2 = prod(2), p3 = prod(3);
        return bits((p0 + p1) + (p2 + p3));
    }
    if (name == "pair_uadd") return a[i] + b[i];
    if (name == "pair_umul") return a[i] * b[i];
    if (name == "pair_sub") return a[i] - b[i];
    if (name == "pair_xor") return a[i] ^ b[i];
    if (name == "choose") return i % 2 ? b[i] : a[i];
    if (name == "accumulate") {
        // Independently evaluate a * (1 + b + ... + b^k) modulo 2^32.
        uint32_t coeff = 1, power = 1;
        for (unsigned j = 0; j < b[i] % 16; ++j) {
            power *= b[i];
            coeff += power;
        }
        return a[i] * coeff;
    }
    throw std::runtime_error("missing reference");
}

void verify(Backend target, const Bytes &image) {
    const auto lanes = backend(target).lanes;
    std::mt19937 rng(46719);
    static constexpr Check cases[] = {
        {"pair_add", true}, {"pair_mul", true}, {"saxpy", true}, {"dot4", true},
        {"pair_uadd", false}, {"pair_umul", false}, {"pair_sub", false},
        {"pair_xor", false}, {"choose", false}, {"accumulate", false}};
    for (auto [name, floating] : cases) {
        for (uint32_t n : {1u, 2u, 7u, 15u, 16u, 17u, 31u, 32u, 33u, 63u, 64u, 65u,
                           127u, 128u, 129u, 255u, 256u, 257u, 1003u}) {
            const auto inputs = name == "dot4" ? n * 4 : n;
            Words a(inputs), b(inputs), c(n + 21, sentinel);
            for (uint32_t i = 0; i < inputs; ++i) {
                a[i] = uint32_t(rng());
                b[i] = uint32_t(rng());
                if (floating) {
                    a[i] = bits(float(int(a[i] % 201) - 100) / 8);
                    b[i] = bits(float(int(b[i] % 131) - 65) / 4);
                }
            }
            if (name == "saxpy") {
                // Cancellation distinguishes a fused operation from MUL then ADD.
                a[0] = 0x3f7ffffe;
                b[0] = bits(-1);
            }
            // The high half changes at a different lane in each buffer.
            std::vector<uint64_t> args{0x1fffffff0, 0x3fffffff8, 0x5fffffffc, n};
            if (name == "saxpy") args.push_back(0x3f800001);
            const Buffer maps[] = {{args[0], a, Access::read}, {args[1], b, Access::read},
                                   {args[2] - 12, c, Access::write}};
            Dispatch job{target, image, name, n, args, 64};
            auto check = [&](const Result &result) {
                const std::string label = std::string(backend(target).name) + "/" + std::string(name)
                                          + "/" + std::to_string(n);
                require(result.target == target && result.groups == (n + 63) / 64 &&
                        result.waves == 64 / lanes * result.groups && result.local_size == 64 &&
                        result.loads == (name == "choose" ? n : 2 * inputs) &&
                        result.stores == n && result.steps > result.waves, "counts " + label);
                for (unsigned i = 0; i < c.size(); ++i) {
                    const auto want = i < 3 || i >= n + 3 ? sentinel : reference(name, a, b, i - 3);
                    if (c[i] != want) throw std::runtime_error("mismatch " + label + " word=" +
                                                               std::to_string(i));
                }
            };
            const auto plain = run(job, maps);
            check(plain);
            require(!plain.sectors && !plain.model_cycles, "default model must be off");
            Costs costs{2, 3, 5, 7, 11, 4};
            job.costs = &costs;
            job.max_steps = plain.steps;
            std::fill(c.begin(), c.end(), sentinel);
            auto model = run(job, maps);
            check(model);
            require(model.steps == plain.steps && model.sectors == model.loads + model.stores &&
                    model.model_cycles == 2 * plain.steps + 3 * plain.branches +
                        5 * plain.load_packets + 7 * plain.store_packets + 11 * model.sectors,
                    "instrumentation altered execution or accounting");
        }
    }
}

void packed(Backend target, const Bytes &image) {
    const auto lanes = backend(target).lanes;
    constexpr uint64_t src = 0x1fffff800, dst = 0x5fffff000, factor = 0x300000000;
    Words scale{bits(-0.5f)};
    const Costs costs;
    for (auto n : {1u, 32u, 65u, 127u, 128u, 129u, 257u, 1003u}) {
        Words a(n * 4), b(n * 4 + 21);
        for (unsigned i = 0; i < a.size(); ++i) a[i] = bits(float(i) - 7);
        Buffer buffers[] = {{src, a, Access::read}, {dst - 32, b, Access::write},
                            {factor, scale, Access::read}};
        // A non-null address with low word zero exercises the 64-bit comparison.
        for (const auto gain : {uint64_t(0), factor}) {
            uint64_t args[] = {src, dst, gain, n};
            for (uint32_t grid : {128u, 256u}) {
                Dispatch job{target, image, "rotate4", grid, args, 128};
                job.costs = &costs;
                std::fill(b.begin(), b.end(), sentinel);
                const auto result = run(job, buffers);
                const auto packets = (n + lanes - 1) / lanes;
                auto factor_loads = gain ? (target == Backend::ptx ? grid : grid / lanes) : 0;
                require(result.stores == n * 4 && result.loads == n * 4 + factor_loads &&
                        result.store_packets == packets &&
                        result.load_packets == packets + (gain ? grid / lanes : 0) &&
                        result.sectors == 2 * ((n + 1) / 2) + (gain ? grid / lanes : 0),
                        "packed transfer accounting");
                for (unsigned i = 0; i < b.size(); ++i) {
                    uint32_t expected = sentinel;
                    if (i >= 8 && i < 8 + n * 4) {
                        const auto j = i - 8;
                        expected = bits(fp(a[(j & ~3u) + ((j + 1) & 3u)]) * (gain ? -0.5f : 1.f));
                    }
                    require(b[i] == expected, "packed grid stride or guard mismatch");
                }
            }
        }
        uint64_t args[] = {src, dst, factor, n};
        const Dispatch job{target, image, "rotate4", 128, args, 128};
        buffers[2].access = Access::write;
        fails("read denied", [&] { run(job, buffers); });
        if (target == Backend::ptx) {
            args[0] += 4;
            args[2] = 0;
            fails("unaligned PTX vector", [&] { run(job, buffers); });
        }
    }
}

void faults(Backend target, const Bytes &image) {
    constexpr unsigned n = 65;
    Words a(n, 25), b(n, 50), c(n, sentinel);
    uint64_t args[] = {0x1000, 0x2000, 0x3000, n};
    Buffer maps[] = {{args[0], a, Access::read}, {args[1], b, Access::read},
                     {args[2], c, Access::write}};
    Dispatch job{target, image, "pair_uadd", n, args, 64};
    auto launch = [&] { return run(job, maps); };
    auto invalid = [&](std::string_view reason, Dispatch bad) {
        fails(reason, [&] { run(bad, maps); });
    };
    auto bad = job;
    bad.max_steps = 0; invalid("invalid compute", bad);
    bad = job; bad.entry = ""; invalid("invalid compute", bad);
    bad = job; bad.local_size = 32; invalid("size", bad);
    bad = job; bad.invocations = UINT32_MAX; invalid("overflow", bad);
    bad = job; bad.args = job.args.first(3); invalid("argument", bad);
    args[3] = 1ull << 32; fails("overflow", launch); args[3] = n;
    bad = job; bad.max_steps = 2; invalid("step limit", bad);
    Costs costs{};
    costs.sector_bytes = 5;
    bad = job; bad.costs = &costs; invalid("cost", bad);
    maps[0].access = Access::write; fails("read denied", launch); maps[0].access = Access::read;
    maps[2].access = Access::read; fails("write denied", launch); maps[2].access = Access::write;
    args[0] += 2; fails("unaligned", launch); args[0] -= 2;
    maps[2].address = args[1]; fails("overlap", launch); maps[2].address = args[2];
    require(std::all_of(c.begin(), c.end(), [](auto v) { return v == sentinel; }), "premature store");
    maps[2].words = std::span(c).first(64);
    fails("group=1 wave=0", launch);
    require(std::all_of(c.begin(), c.begin() + 64, [](auto v) { return v == 75; }) &&
            c[64] == sentinel, "fault lost committed stores");
    maps[2].words = c;
    args[3] = 0; // All physical work items reach a real program guard.
    auto none = launch();
    require(none.steps && !none.stores && !none.loads, "kernel argument overridden by launch size");
    args[3] = 3;
    job.invocations = 1; // The physical group still contains 64 work items.
    auto three = launch();
    require(three.stores == 3 && three.loads == 6, "implicitly masked padding");
    job.max_steps = three.steps - 1;
    fails("step limit", launch);
}

void ptx_flow() {
    const std::string header = ".version 7.0\n.target sm_80\n.address_size 64\n";
    const auto text = header + R"(
.visible .entry paths(.param .u64 out)
.reqntid 17,1,1 {
    .reg .pred %p;
    .reg .b32 %r<5>;
    .reg .b64 %rd<2>;
    mov.u32 %r0, %tid.x;
    ld.param.u64 %rd0, [out];
    mul.wide.u32 %rd1, %r0, 4;
    add.u64 %rd0, %rd0, %rd1;
    and.b32 %r1, %r0, 1;
    setp.eq.u32 %p, %r1, 0;
    @!%p bra odd;
    @%p st.global.u32 [%rd0+4], %r0;
    ret;
odd:
    sub.u32 %r2, 0, %r0;
    shr.s32 %r3, %r2, 44;
    @!%p st.global.u32 [%rd0+4], %r3;
    exit;
})";
    auto view = [](const std::string &s) {
        return std::span(reinterpret_cast<const uint8_t *>(s.data()), s.size());
    };
    uint64_t args[]{0x1000};
    Words c(19, sentinel);
    Buffer maps[] = {{args[0], c}};
    std::ostringstream trace;
    Dispatch job{Backend::ptx, view(text), "paths", 17, args};
    job.trace = &trace;
    auto r = run(job, maps);
    require(c.front() == sentinel && c.back() == sentinel && r.stores == 17 &&
            trace.str().find("mask=0xaaaa") != std::string::npos &&
            trace.str().find("mask=0x15555") != std::string::npos, "PTX split");
    for (uint32_t i = 0; i < 17; ++i)
        require(c[i + 1] == (i % 2 ? UINT32_MAX : i), "PTX divergent return");
    const auto loop = header + ".entry spin() { L: bra L; }";
    fails("step limit", [&] { run({Backend::ptx, view(loop), "spin", 1, {}, 1, 17}); });
    const auto fault = header + ".entry fail() { .reg .u32 r; add.u32 r, r, 1; ret; }";
    fails("uninitialized", [&] { run({Backend::ptx, view(fault), "fail", 1}); });
    const auto arithmetic = header + R"(
.entry arithmetic(.param .u64 .ptr .global .align 16 output) .maxntid 1 {
    .reg .s32 %r<5>;
    .reg .b64 %p<2>;
    ld.param.u64 %p0, [output];
    add.u64 %p1, %p0, 8;
    div.s32 %r0, -9, 4;
    rem.s32 %r1, -9, 4;
    min.s32 %r2, %r0, %r1;
    max.u32 %r3, %r0, %r1;
    cvt.u32.u64 %r4, %p1;
    st.global.u32 [%p1+-8], %r2;
    st.global.u32 [%p1-4], %r3;
    st.global.u32 [%p1], %r4;
    ret;
})";
    job = {Backend::ptx, view(arithmetic), "arithmetic", 1, args};
    run(job, maps);
    require(c[0] == 0xfffffffe && c[1] == UINT32_MAX && c[2] == 0x1008, "PTX integer operations");
    args[0] = 0x1004;
    fails("violates .align", [&] { run(job, maps); });
    const auto swap = header + R"(
.entry swap(.param .u64 address) .reqntid 1 {
    .reg .b32 r<2>;
    .reg .b64 p;
    ld.param.u64 p, [address];
    ld.global.v2.u32 {r0,r1}, [p];
    st.global.v2.u32 [p], {r1,r0};
    bra.uni done;
done:
    ret;
})";
    args[0] = 0x1000;
    job = {Backend::ptx, view(swap), "swap", 1, args};
    r = run(job, maps);
    require(c[0] == UINT32_MAX && c[1] == 0xfffffffe && r.loads == 2 && r.stores == 2 &&
            r.branches == 1 && r.load_packets == 1 && r.store_packets == 1, "PTX v2 swap");
    std::string duplicate(swap);
    duplicate.replace(duplicate.find("{r0,r1}"), 7, "{r1,r1}");
    job.image = view(duplicate);
    fails("duplicate vector", [&] { run(job, maps); });
    const auto overflow = header + ".entry fail() { .reg .s64 r; div.s64 r, 0x8000000000000000, -1; ret; }";
    fails("division overflow", [&] { run({Backend::ptx, view(overflow), "fail", 1}); });
    const auto zero = header + ".entry fail() { .reg .u32 r; rem.u32 r, 7, 0; ret; }";
    fails("division by zero", [&] { run({Backend::ptx, view(zero), "fail", 1}); });
    const auto wrap = header + ".entry fail() { .reg .u64 p; mov.u64 p, -4; st.global.u32 [p+4], 42; ret; }";
    fails("address overflow", [&] { run({Backend::ptx, view(wrap), "fail", 1}); });
}

void legacy(const std::string &path) {
    static constexpr uint64_t code[] = {3, 0x120, 0x100000220, 0x2010310, 0x200030021, 1};
    auto raw = std::span(reinterpret_cast<const uint8_t *>(code), sizeof(code));
    Words a(17, 1), b(17, 2), c(17);
    uint64_t args[] = {0x1000, 0x2000, 0x3000, 17};
    Buffer maps[] = {{args[0], a}, {args[1], b}, {args[2], c}};
    Dispatch v1{Backend::v1, raw, {}, 17, std::span(args).first(3)};
    auto r = run(v1, maps);
    require(r.steps == 12 && r.waves == 2 && r.stores == 17 && r.loads == 34 &&
            std::all_of(c.begin(), c.end(), [](auto v) { return v == 3; }), "V1 adapter");
    Costs costs{};
    v1.costs = &costs;
    fails("unsupported", [&] { run(v1, maps); });
    auto data = read(path);
    Dispatch v3d{Backend::v3d, data, "pair_add", 17, args};
    a.assign(17, bits(3.0f)); b.assign(17, bits(1.5f));
    maps[0].words = a; maps[1].words = b;
    r = run(v3d, maps);
    require(r.waves == 8 && r.groups == 1 && r.local_size == 128 && r.stores == 17 &&
            r.loads == 34 && std::all_of(c.begin(), c.end(), [](auto v) { return v == bits(4.5f); }),
            "V3D adapter");
    args[0] += 1ull << 32;
    fails("32-bit", [&] { run(v3d, maps); });
    args[0] = 0x1000; maps[2].address = 0xfffffffc;
    fails("invalid buffer", [&] { run(v3d, maps); });
}

} // namespace

int main(int argc, char **argv) {
    try {
        require(argc == 3 || argc == 4, "expected a target and fixtures");
        require(backends().size() == 5, "registry");
        for (const auto &info : backends()) require(backend(info.name).id == info.id, "lookup");
        fails("unknown", [] { backend("unknown"); });
        fails("unknown", [] { run({}); });
        auto id = backend(argv[1]).id;
        if (id == Backend::v3d) legacy(argv[2]);
        else {
            require(argc == 4, "missing packed fixture");
            auto image = read(argv[2]);
            packed(id, read(argv[3]));
            verify(id, image);
            faults(id, image);
            if (id == Backend::ptx) ptx_flow();
        }
        std::cout << "PASS " << argv[1] << '\n';
    } catch (const std::exception &e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
