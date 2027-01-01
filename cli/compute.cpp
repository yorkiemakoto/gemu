#include <gemu/backend.hpp>
#include "compute.hpp"

#include <bit>
#include <charconv>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iostream>
#include <numeric>
#include <set>
#include <stdexcept>
#include <string>

namespace {
using namespace gemu::compute;
using Text = std::string_view;
using Words = std::vector<uint32_t>;

constexpr char usage[] =
    "usage: gemu backends [--json]\n"
    "       gemu run FILE --backend NAME [--entry NAME] [OPTIONS]\n"
    "  --backend NAME   v1, v3d, ptx, gfx900 or gfx1030 (see gemu backends)\n"
    "  --entry NAME     Kernel name, required except for V1\n"
    "  --size N         1..4194304 invocations (default 1003)\n"
    "  --local N        Set or check the one-dimensional workgroup size\n"
    "  --max-steps N    Total instruction budget (default 10000000)\n"
    "  --check MODE     Bind A, B, C, N (V1 uses A, B, C), check C and 21 guards\n"
    "                   fadd, fmul, saxpy, dot4 (FP32)\n"
    "                   add, mul, sub, xor, choose, accumulate (uint32)\n"
    "  --arg U64        Manual scalar or byte address, repeat in parameter order\n"
    "  --buffer SPEC    Manual mapping ADDR:WORDS[:FILL], repeatable (default fill 0)\n"
    "  --trace          Write the backend instruction trace to stderr\n"
    "  --dump NEW_FILE  Save checked C or all manual mappings in order (LE32)\n"
    "  --json           Emit machine-readable results on stdout\n"
    "  --model          Estimate serial costs for PTX and AMDGPU (uncalibrated)\n"
    "  --cost KEY=N     Override issue, branch, load, store, sector or sector_bytes\n"
    "Supply --check or manual bindings. Numbers accept decimal and 0x prefixes.\n"
    "Use gemu run FILE without --backend for the original V1 runner.";

[[noreturn]] void fail(const std::string &why) { throw std::runtime_error(why); }

uint64_t number(Text s, uint64_t limit = UINT64_MAX) {
    int base = 10;
    if (s.starts_with("0x")) { s.remove_prefix(2); base = 16; }
    uint64_t n{};
    auto result = std::from_chars(s.data(), s.data() + s.size(), n, base);
    if (result.ec != std::errc{} || result.ptr != s.data() + s.size() || n > limit)
        fail("invalid number: " + std::string(s));
    return n;
}

struct Mapping {
    uint64_t address;
    Words data;
    Access access = Access::read_write;
};

struct Options {
    Dispatch job;
    std::vector<uint64_t> args;
    std::vector<Mapping> mappings;
    const char *path = nullptr, *dump = nullptr;
    Text check{};
    bool json{}, model{};
    Costs costs;
};

void cost(Costs &c, Text key, uint32_t value) {
    if (key == "issue") c.issue = value;
    else if (key == "branch") c.branch = value;
    else if (key == "load") c.load = value;
    else if (key == "store") c.store = value;
    else if (key == "sector") c.sector = value;
    else if (key == "sector_bytes") c.sector_bytes = value;
    else fail("invalid cost field: " + std::string(key));
}

Options parse(int argc, char **argv) {
    Options o;
    o.job.invocations = 1003;
    std::set<Text> flags, keys;
    size_t total{};
    for (int i = 0; i < argc; ++i) {
        Text flag = argv[i];
        if (!flag.starts_with("--")) {
            if (o.path) fail("expected one input file");
            o.path = argv[i];
            continue;
        }
        if (flag != "--buffer" && flag != "--arg" && flag != "--cost" &&
            !flags.insert(flag).second) fail("duplicate option: " + std::string(flag));
        if (flag == "--json") { o.json = true; continue; }
        if (flag == "--model") { o.model = true; continue; }
        if (flag == "--trace") { o.job.trace = &std::cerr; continue; }
        if (++i == argc || !argv[i][0]) fail("missing value for " + std::string(flag));
        Text val = argv[i];
        if (flag == "--backend") o.job.target = backend(val).id;
        else if (flag == "--entry") o.job.entry = val;
        else if (flag == "--dump") o.dump = argv[i];
        else if (flag == "--check") o.check = val;
        else if (flag == "--size") o.job.invocations = uint32_t(number(val, 4'194'304));
        else if (flag == "--max-steps") o.job.max_steps = number(val);
        else if (flag == "--local") {
            o.job.local_size = uint32_t(number(val, 1024));
            if (!o.job.local_size) fail("invalid local size");
        } else if (flag == "--arg") o.args.push_back(number(val));
        else if (flag == "--buffer") {
            auto colon = val.find(':');
            if (colon == val.npos) fail("expected ADDR:WORDS[:FILL]");
            const auto address = number(val.substr(0, colon));
            val.remove_prefix(colon + 1);
            colon = val.find(':');
            const auto words = number(val.substr(0, colon), (1u << 24) - total);
            const auto fill = colon == val.npos ? 0 : uint32_t(number(val.substr(colon + 1), UINT32_MAX));
            if (!words || o.mappings.size() >= 256) fail("invalid buffer size or count");
            total += words;
            o.mappings.push_back({address, Words(words, fill)});
        } else if (flag == "--cost") {
            const auto eq = val.find('=');
            auto key = val.substr(0, eq);
            if (eq == val.npos || !keys.insert(key).second) fail("expected unique --cost KEY=N");
            cost(o.costs, key, uint32_t(number(val.substr(eq + 1), UINT32_MAX)));
        } else fail("unknown compute option: " + std::string(flag));
    }
    if (!o.path || o.job.target == Backend::invalid || !o.job.invocations || !o.job.max_steps)
        fail(usage);
    if (!o.model && !keys.empty()) fail("--cost requires --model");
    if (!o.check.empty() && (!o.args.empty() || !o.mappings.empty()))
        fail("--check cannot be combined with manual bindings");
    return o;
}

std::vector<uint8_t> image(const Options &o) {
    if (o.job.target == Backend::v1) {
        auto words = compute_v1_words(o.path);
        std::vector<uint8_t> bytes(words.size() * 8);
        std::memcpy(bytes.data(), words.data(), bytes.size());
        return bytes;
    }
    std::ifstream f(o.path, std::ios::binary | std::ios::ate);
    if (!f) fail("cannot open " + std::string(o.path));
    auto len = f.tellg();
    if (len <= 0 || len > (64 << 20)) fail("invalid compute image size");
    std::vector<uint8_t> bytes(static_cast<size_t>(len));
    if (!f.seekg(0).read(reinterpret_cast<char *>(bytes.data()), len)) fail("image read failed");
    return bytes;
}

constexpr uint32_t prefix = 8, guards = 21, sentinel = 0xa5c3e19b;

void prepare(Options &o) {
    const auto n = o.job.invocations;
    const bool fp = o.check == "fadd" || o.check == "fmul" || o.check == "saxpy" || o.check == "dot4";
    const auto inputs = o.check == "dot4" ? 4 * n : n;
    if (!fp && o.check != "add" && o.check != "mul" && o.check != "sub" &&
        o.check != "xor" && o.check != "choose" && o.check != "accumulate") fail("unknown compute check");
    const uint64_t base = o.job.target == Backend::v3d ? 0 : (1ull << 32);
    o.mappings = {{base + 0x08000000, Words(inputs), Access::read},
                  {base + 0x10000000, Words(inputs), Access::read},
                  {base + 0x18000000 - 4 * prefix, Words(n + guards, sentinel), Access::write}};
    o.args = {o.mappings[0].address, o.mappings[1].address, o.mappings[2].address + 4 * prefix};
    if (o.job.target != Backend::v1) o.args.push_back(n);
    if (o.check == "saxpy") o.args.push_back(std::bit_cast<uint32_t>(1.5f));
    for (uint32_t i = 0; i < inputs; ++i) {
        auto &a = o.mappings[0].data[i], &b = o.mappings[1].data[i];
        if (fp) {
            a = std::bit_cast<uint32_t>(float(int(i % 61) - 30) / 4);
            b = std::bit_cast<uint32_t>(float(int((i * 13) % 47) - 23) / 8);
        } else {
            a = 0x9e3779b9u * (i + 1);
            b = (0xfeed0001u - 17 * i) ^ (i << 16);
        }
    }
}

// This reference executes only after run() has returned. No entry name,
// opcode or expected output is passed to the device as an operation selector.
uint32_t expected(Text check, const Words &left, const Words &right, size_t i) {
    if (check == "dot4") {
        double sum{};
        for (auto j = 4 * i; j < 4 * (i + 1); ++j)
            sum += double(std::bit_cast<float>(left[j])) * std::bit_cast<float>(right[j]);
        return std::bit_cast<uint32_t>(float(sum));
    }
    const uint32_t a = left[i], b = right[i];
    if (check == "accumulate") {
        uint32_t sum = 0;
        for (unsigned j = 0; j <= (b & 15); ++j) sum = sum * b + a;
        return sum;
    }
    if (check == "add") return a + b;
    if (check == "mul") return a * b;
    if (check == "sub") return a - b;
    if (check == "xor") return a ^ b;
    if (check == "choose") return (i & 1) ? b : a;
    // The checked FP32 inputs and products are exactly representable.
    const double x = std::bit_cast<float>(a), y = std::bit_cast<float>(b);
    return std::bit_cast<uint32_t>(float(check == "saxpy" ? 1.5 * x + y : check == "fadd" ? x + y : x * y));
}

std::span<const uint32_t> verify(const Options &o, const Result &r) {
    const auto n = o.job.invocations;
    auto all = std::span<const uint32_t>(o.mappings[2].data);
    for (size_t i = 0; i < all.size(); ++i) {
        if ((i < prefix || i >= n + prefix) && all[i] != sentinel)
            fail("guard changed at word " + std::to_string(i));
    }
    auto out = all.subspan(prefix, n);
    for (size_t i = 0; i < n; ++i) {
        auto ref = expected(o.check, o.mappings[0].data, o.mappings[1].data, i);
        if (out[i] != ref) fail("reference mismatch index=" + std::to_string(i) +
                                " expected=" + std::to_string(ref) + " actual=" + std::to_string(out[i]));
    }
    if (r.stores != n) fail("unexpected store count");
    return out;
}

void dump(const Options &o, std::span<const uint32_t> out) {
    if (!o.dump) return;
    auto *f = std::fopen(o.dump, "wbx");
    if (!f) fail("cannot create new dump file");
    auto write = [&](std::span<const uint32_t> data) {
        return std::fwrite(data.data(), 4, data.size(), f) == data.size();
    };
    bool ok = true;
    if (!out.empty()) ok = write(out);
    else for (const auto &mapping : o.mappings) ok &= write(mapping.data);
    if (std::fclose(f) || !ok) fail("dump write failed");
}

void report(const Options &o, const Result &r, std::span<const uint32_t> out) {
    const auto &b = backend(r.target);
    if (o.json) std::cout << "{\"backend\":\"" << b.name << '"';
    else std::cout << (out.empty() ? "OK" : "PASS") << " backend=" << b.name;
    auto field = [&](Text key, uint64_t value) {
        if (o.json) std::cout << ",\"" << key << "\":" << value;
        else std::cout << ' ' << key << '=' << value;
    };
    field("n", o.job.invocations);
    field("local", r.local_size);
    field("lanes", b.lanes);
    field("groups", r.groups);
    field("waves", r.waves);
    field("steps", r.steps);
    field("loads", r.loads);
    field("stores", r.stores);
    if (b.model_available) {
        field("branches", r.branches);
        field("load_packets", r.load_packets);
        field("store_packets", r.store_packets);
    }
    if (o.model) {
        const auto &c = o.costs;
        std::cout << (o.json ? ",\"model\":\"serial-v1\",\"calibrated\":false"
                             : " model=serial-v1 calibrated=no");
        field("issue", c.issue);
        field("branch", c.branch);
        field("load", c.load);
        field("store", c.store);
        field("sector", c.sector);
        field("sector_bytes", c.sector_bytes);
        field("sectors", r.sectors);
        field("model_cycles", r.model_cycles);
    }
    if (!out.empty()) {
        field("guards", guards);
        field("checksum", std::accumulate(out.begin(), out.end(), uint64_t{}));
        std::cout << (o.json ? ",\"cpu_match\":true" : " cpu_match=yes");
    } else std::cout << (o.json ? ",\"cpu_match\":null" : " cpu_match=unchecked");
    std::cout << (o.json ? "}\n" : "\n");
}

} // namespace

int backends_main(int argc, char **argv) {
    bool json = argc == 1 && Text(argv[0]) == "--json";
    if (argc == 1 && Text(argv[0]) == "--help") { std::cout << usage << '\n'; return 0; }
    if (argc && !json) fail(usage);
    if (json) std::cout << '[';
    const char *separator = "";
    for (const auto &b : backends()) {
        if (json) {
            std::cout << separator << "{\"name\":\"" << b.name << "\",\"format\":\"" << b.format
                      << "\",\"lanes\":" << b.lanes << ",\"address_bits\":" << b.address_bits
                      << ",\"entry_required\":" << (b.entry_required ? "true" : "false")
                      << ",\"serial_model\":" << (b.model_available ? "true" : "false") << '}';
            separator = ",";
        } else {
            std::cout << b.name << " format=" << b.format << " lanes=" << b.lanes
                      << " address_bits=" << b.address_bits << " entry=" << (b.entry_required ? "yes" : "no")
                      << " serial_model=" << (b.model_available ? "yes" : "no") << '\n';
        }
    }
    if (json) std::cout << "]\n";
    return 0;
}

int compute_main(int argc, char **argv) {
    if (argc == 1 && Text(argv[0]) == "--help") { std::cout << usage << '\n'; return 0; }
    auto o = parse(argc, argv);
    auto bytes = image(o);
    if (!o.check.empty()) prepare(o);
    std::vector<Buffer> buffers;
    for (auto &b : o.mappings) buffers.push_back({b.address, b.data, b.access});
    o.job.args = o.args;
    o.job.image = bytes;
    if (o.model) o.job.costs = &o.costs;
    auto result = run(o.job, buffers);
    std::span<const uint32_t> out;
    if (!o.check.empty()) out = verify(o, result);
    dump(o, out);
    report(o, result, out);
    return 0;
}
