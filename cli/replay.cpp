#include <gemu/trace.hpp>
#include "profile.hpp"
#include "timing.hpp"

#include <cstdio>
#include <fstream>
#include <iostream>
#include <stdexcept>

namespace {
namespace qpu = gemu::v3d;

void print_event(void *, const gemu_event *e) {
    std::cerr << "group=" << e->group << " wave=" << e->wave;
    if (e->lane != UINT32_MAX) std::cerr << " lane=" << e->lane;
    if (e->kind == GEMU_INSTRUCTION)
        std::cerr << ' ' << qpu::disassemble(e->instruction, e->pc);
    else if (e->kind == GEMU_BARRIER_WAIT || e->kind == GEMU_BARRIER_RELEASE)
        std::cerr << " pc=" << e->pc
                  << (e->kind == GEMU_BARRIER_WAIT ? " barrier-wait" : " barrier-release")
                  << " round=" << e->value;
    else if (e->kind == GEMU_TMU_WAIT)
        std::cerr << " pc=" << e->pc << " tmuwt";
    else
        std::cerr << " pc=" << e->pc << " word=0x" << std::hex << e->instruction << std::dec
                  << (e->kind == GEMU_STORE ? " store" : e->kind == GEMU_LOAD ? " load" : " atomic-old")
                  << " address=0x"
                  << std::hex << e->address << " value=0x" << e->value << std::dec;
    std::cerr << '\n';
}

void dump(const char *path, const qpu::Replay &result) {
    auto file = std::fopen(path, "wbx");
    if (!file) throw std::runtime_error("cannot create new dump file");
    bool ok = true;
    for (const auto &words : result.outputs)
        ok &= std::fwrite(words.data(), 4, words.size(), file) == words.size();
    if (std::fclose(file) || !ok) throw std::runtime_error("dump write failed");
}

// A diagnostic second run only on mismatch keeps normal replay memory bounded.
void last_writer(qpu::Dispatch &dispatch, uint32_t address) {
    gemu_event hit{};
    hit.address = address;
    dispatch.csd.user = &hit;
    dispatch.csd.observe = [](void *user, const gemu_event *e) {
        auto &last = *static_cast<gemu_event *>(user);
        if (e->kind == GEMU_STORE && e->address == last.address) last = *e;
    };
    qpu::replay(dispatch);
    if (hit.kind == GEMU_STORE) {
        const auto size = dispatch.csd.cfg[3] & 255;
        auto thread = uint64_t(hit.group) * (size ? size : 256) + hit.wave * 16 + hit.lane;
        std::cerr << "last GEMU writer thread=" << thread << ' ';
        print_event(nullptr, &hit);
    } else {
        std::cerr << "no GEMU store at address=0x" << std::hex << address << std::dec << '\n';
    }
}

} // namespace

int replay_main(int argc, char **argv, bool diff) {
    if (!argc) throw std::runtime_error("expected a .gemutrace path");
    bool trace = false, reverse = false;
    const char *output = nullptr;
    ProfileOptions opts;
    TimingOptions timing;
    for (int i = 1; i < argc; ++i) {
        std::string_view arg = argv[i];
        if (arg == "--trace") trace = true;
        else if (arg == "--reverse") reverse = true;
        else if (arg == "--dump" && !output && i + 1 < argc) output = argv[++i];
        else if (i + 1 < argc && opts.parse(arg, argv[i+1])) ++i;
        else if (i + 1 < argc && timing.parse(arg, argv[i+1])) ++i;
        else throw std::runtime_error("invalid replay option or missing value: " + std::string(arg));
    }
    std::ifstream file(argv[0], std::ios::binary | std::ios::ate);
    if (!file) throw std::runtime_error("cannot open gemutrace");
    auto size = file.tellg();
    if (size <= 0 || size > (64 << 20)) throw std::runtime_error("invalid gemutrace size");
    std::vector<uint8_t> bytes(static_cast<size_t>(size));
    if (!file.seekg(0).read(reinterpret_cast<char *>(bytes.data()), size))
        throw std::runtime_error("cannot read gemutrace");
    auto capture = qpu::parse_trace(bytes);
    auto &d = capture.dispatch;
    d.options.reverse = reverse;
    if (trace) {
        d.csd.observe = print_event;
        for (const auto &bo : d.buffers)
            std::cerr << "BO logical=0x" << std::hex << bo.original << " replay=0x" << bo.address
                      << std::dec << " bytes=" << bo.before.size() * 4 << '\n';
        std::cerr << "reconstructed CFG";
        for (auto n : d.csd.cfg) std::cerr << " 0x" << std::hex << n;
        std::cerr << "\nexpanded uniforms";
        for (auto n : d.uniforms) std::cerr << " 0x" << n;
        std::cerr << std::dec << '\n';
    }
    auto profiler = opts.open();
    TimingReport report(timing);
    if (profiler) d.csd = profiler->begin(d.csd, d.entry, reverse);
    auto result = report.replay(d);
    if (profiler) profiler->finish();
    if (output) dump(output, result);
    size_t count = 0, writable = 0;
    for (size_t i = 0; i < d.buffers.size(); ++i) {
        auto &bo = d.buffers[i];
        if (!(bo.permissions & GEMU_WRITE)) continue;
        const auto &words = result.outputs[writable];
        if (diff) {
            const auto &expected = capture.expected[writable];
            for (size_t j = 0; j < words.size(); ++j) {
                if (words[j] == expected[j]) continue;
                std::cerr << "mismatch bo=" << i << " index=" << j << " expected=0x" << std::hex
                          << expected[j] << " actual=0x" << words[j] << std::dec << '\n';
                last_writer(d, bo.address + uint32_t(j * 4));
                return 2;
            }
        }
        count += words.size();
        ++writable;
    }
    std::cout << (diff ? "PASS diff" : "OK replay") << " arch=71 entry=" << d.entry
              << " source=" << (capture.hardware ? "ewokos-g2d" : "host-fixture")
              << " relocated=" << d.buffers.size() << " groups=" << (d.csd.cfg[0] >> 16) * (d.csd.cfg[1] >> 16) * (d.csd.cfg[2] >> 16)
              << " waves=" << result.fence.waves << " steps=" << result.fence.steps
              << " output_words=" << count << (diff ? " bitwise=yes" : "") << '\n';
    return 0;
}
