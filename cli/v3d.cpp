#include <gemu/v3d.hpp>
#include "profile.hpp"
#include "timing.hpp"

#include <algorithm>
#include <bit>
#include <charconv>
#include <cmath>
#include <cstring>
#include <fstream>
#include <iostream>
#include <limits>
#include <sstream>
#include <stdexcept>

namespace {
namespace qpu = gemu::v3d;
using Words = std::vector<uint32_t>;

constexpr char usage[] =
    "usage: gemu v3d disasm FILE [--entry NAME | --hex]\n"
    "       gemu v3d run FILE [--hex] [--single] [--uniform U32] [--buffer SPEC]\n"
    "       gemu v3d run FILE --entry NAME [--size N] [--arg U32] [--buffer SPEC]\n"
    "       gemu v3d run FILE --entry NAME --check MODE [--size N]\n"
    "\n"
    "Raw QPU code defaults to little-endian binary and one SIMD16 wave.\n"
    "  --hex           Read one 16-digit hexadecimal word per line.\n"
    "  --single        Start the end sequence at the first THRSW.\n"
    "  --groups X:Y:Z  Raw workgroup counts (default 1:1:1).\n"
    "  --local N       Raw local invocation count, 1..256 (default 16).\n"
    "  --uniform U32   Append a uniform word (repeatable).\n"
    "\n"
    "Images (KFAT or KVD7) require --entry NAME.\n"
    "  --size N        1..1048576 invocations or check inputs (default 1003).\n"
    "  --extent X:Y:Z  Invocation counts for manual image binding instead of --size.\n"
    "  --arg U32       Append a scalar or GPU address in parameter order.\n"
    "  --check MODE    Supply arguments and buffers and compare with a CPU reference.\n"
    "                  add, mul, sum, gemm, gemv, scale, argmax, silu, silu_mul,\n"
    "                  sigmoid_mul, gelu, gelu_mul\n"
    "\n"
    "Run options (numbers are decimal or 0x-prefixed uint32 values)\n"
    "  --buffer SPEC   Map ADDR:WORDS[:FILL] (repeatable, default fill 0, no --check).\n"
    "  --shared A:N    Group-private window at byte VA A, N words (manual runs).\n"
    "  --reverse       Alternate group/wave order and issue quantum (manual runs).\n"
    "  --max-steps N   Total QPU instruction budget (default 10000000).\n"
    "  --trace         Print instructions to stderr before execution.\n"
    "  --profile PATH  Write one JSON object per dispatch to a new file.\n"
    "  --line-size N   Profile line bytes, decimal power of two 4..4096 (64).\n"
    "  --events PATH   Stream memory operations to a new CSV file.\n"
    "  --timing PATH   Write uncalibrated cycle estimates to a new JSONL file.\n"
    "  --timing-set KEY=N  Set a timing.h field (decimal, repeatable).\n"
    "  --timing-sync FILE  Add Pi 5 synchronous call estimates (default P4, forward).\n"
    "  --timing-phase FILE Add entry clock estimates (pi5.sync, keep_cache=1, repeat 2).\n"
    "  --timing-repeat N   Run each job 1..1000 times with fresh input bytes.";

[[noreturn]] void fail(const std::string &message) { throw std::runtime_error(message); }

uint32_t number(std::string_view text) {
    int base = 10;
    if (text.starts_with("0x")) { text.remove_prefix(2); base = 16; }
    uint32_t result = 0;
    const auto *end = text.data() + text.size();
    auto parsed = std::from_chars(text.data(), end, result, base);
    if (parsed.ec != std::errc{} || parsed.ptr != end)
        fail("expected uint32: " + std::string(text));
    return result;
}

qpu::Extent dimensions(std::string_view value) {
    qpu::Extent dims{};
    for (unsigned axis = 0; axis < 3; ++axis) {
        const auto sep = value.find(':');
        if ((sep == value.npos) != (axis == 2)) fail("expected X:Y:Z");
        dims[axis] = number(value.substr(0, sep));
        if (!dims[axis]) fail("zero dispatch dimension");
        if (axis < 2) value.remove_prefix(sep + 1);
    }
    return dims;
}

struct Mapping {
    uint32_t addr;
    Words words;
};

struct Options {
    ProfileOptions profile;
    TimingOptions timing;
    std::string entry, check;
    Words args, uniforms;
    std::vector<Mapping> buffers;
    uint32_t n = 1003, limit = 10'000'000;
    bool trace = false, hex = false, single = false, reverse = false;
    qpu::Extent groups{1, 1, 1}, extent{};
    uint32_t local = 16, shared = 0, shared_bytes = 0;
};

Options parse(int argc, char **argv) {
    Options opts;
    size_t mapped = 0;
    bool size_set = false, raw_shape = false;
    for (int i = 2; i < argc; ++i) {
        const std::string_view flag(argv[i]);
        if (flag == "--trace") { opts.trace = true; continue; }
        if (flag == "--reverse") { opts.reverse = true; continue; }
        if (flag == "--hex") { opts.hex = true; continue; }
        if (flag == "--single") { opts.single = true; continue; }
        if (++i == argc) fail("missing value for " + std::string(flag));
        const std::string_view value(argv[i]);
        if (opts.profile.parse(flag, argv[i])) continue;
        if (opts.timing.parse(flag, argv[i])) continue;
        if (flag == "--entry") opts.entry = value;
        else if (flag == "--check") opts.check = value;
        else if (flag == "--size") { opts.n = number(value); size_set = true; }
        else if (flag == "--groups") { opts.groups = dimensions(value); raw_shape = true; }
        else if (flag == "--local") { opts.local = number(value); raw_shape = true; }
        else if (flag == "--extent") opts.extent = dimensions(value);
        else if (flag == "--shared") {
            const auto sep = value.find(':');
            if (sep == value.npos || opts.shared_bytes) fail("expected one --shared ADDR:WORDS");
            opts.shared = number(value.substr(0, sep));
            const auto count = number(value.substr(sep + 1));
            if (!count || count > 16384) fail("invalid shared memory size");
            opts.shared_bytes = count * 4;
        } else if (flag == "--max-steps") opts.limit = number(value);
        else if (flag == "--arg") opts.args.push_back(number(value));
        else if (flag == "--uniform") opts.uniforms.push_back(number(value));
        else if (flag == "--buffer") {
            const auto sep = value.find(':');
            if (sep == value.npos) fail("expected --buffer address:words[:fill]");
            const auto rest = value.substr(sep + 1);
            const auto next = rest.find(':');
            auto count = number(rest.substr(0, next));
            if (!count || count > (1u << 24) - mapped) fail("invalid buffer size");
            mapped += count;
            auto fill = next == rest.npos ? 0 : number(rest.substr(next + 1));
            opts.buffers.push_back({number(value.substr(0, sep)), Words(count, fill)});
        } else fail("unknown V3D option " + std::string(flag));
    }
    if (!opts.n || opts.n > 1048576 || !opts.limit) fail("invalid size or step limit");
    if (opts.extent[0] && (size_set || !opts.check.empty() || opts.entry.empty()))
        fail("--extent requires manual image binding without --size");
    if (opts.entry.empty()) {
        if (!opts.args.empty() || !opts.check.empty() || size_set)
            fail("--arg, --size and --check require --entry");
    } else {
        if (raw_shape || opts.hex || opts.single || !opts.uniforms.empty()) fail("raw option with image entry");
        if (!opts.check.empty() && (opts.reverse || opts.shared_bytes))
            fail("--reverse and --shared require manual runs");
        if (!opts.check.empty() && (!opts.args.empty() || !opts.buffers.empty()))
            fail("--check supplies its own arguments and buffers");
    }
    return opts;
}

std::vector<uint8_t> read_file(const char *path) {
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    if (!file) fail("cannot open " + std::string(path));
    const auto bytes = file.tellg();
    if (bytes <= 0 || bytes > (64 << 20)) fail("invalid file length");
    std::vector<uint8_t> data(static_cast<size_t>(bytes));
    file.seekg(0);
    if (!file.read(reinterpret_cast<char *>(data.data()), bytes)) fail("failed to read file");
    return data;
}

std::vector<uint64_t> raw_code(const std::vector<uint8_t> &file, bool hex) {
    std::vector<uint64_t> code;
    if (!hex) {
        if (file.size() % 8 || file.size() > 65536 * 8) fail("invalid raw QPU length");
        code.resize(file.size() / 8);
        std::memcpy(code.data(), file.data(), file.size());
    } else {
        std::istringstream stream(std::string(file.begin(), file.end()));
        for (std::string line; std::getline(stream, line);) {
            std::istringstream fields(line.substr(0, line.find('#')));
            std::string word, extra;
            if (!(fields >> word)) continue;
            if (word.size() != 16 || (fields >> extra) || code.size() == 65536)
                fail("expected one 16-digit native QPU word at pc=" + std::to_string(code.size()));
            uint64_t x = 0;
            const auto *end = word.data() + 16;
            auto parsed = std::from_chars(word.data(), end, x, 16);
            if (parsed.ec != std::errc{} || parsed.ptr != end) fail("invalid QPU hex digits");
            code.push_back(x);
        }
    }
    if (code.empty()) fail("empty QPU code");
    return code;
}

struct Runner {
    const Options &opts;
    std::unique_ptr<qpu::Profiler> profiler;
    TimingReport timing;
    uint64_t steps = 0, waves = 0, groups = 0, passes = 0;

    void execute(const qpu::Program &program, std::span<const qpu::Buffer> buffers) {
        if (steps >= opts.limit) fail("step budget exhausted before next dispatch");
        gemu_csd job{};
        const std::string_view entry = opts.entry.empty() ? "raw" : opts.entry.c_str();
        if (profiler) job = profiler->begin({}, entry, program.reverse);
        auto result = timing.run(entry, program, buffers, opts.limit - steps,
                                 opts.trace ? &std::cerr : nullptr, job);
        if (profiler) profiler->finish();
        steps += result.steps;
        waves += result.waves;
        groups += uint64_t(program.groups) * program.groups_y * program.groups_z;
        ++passes;
    }
};

float input_a(size_t i) { return float(int((i * 37 + 7) % 127) - 63) / 16; }
float input_b(size_t i) { return float(int((i * 13 + 23) % 71) - 35) / 8; }
uint32_t bits(float x) { return std::bit_cast<uint32_t>(x); }

constexpr uint32_t columns = 7, matrix_width = 5, partials = 1024;

Words reference(const std::string &check, unsigned n) {
    if (check == "sum") {
        double sum = 0;
        for (unsigned i = 0; i < n; ++i) sum += input_a(i);
        return {bits(float(sum))};
    }
    if (check == "argmax") {
        Words pairs;
        for (unsigned i = 0; i < partials; ++i) {
            float best = std::numeric_limits<float>::lowest();
            uint32_t index = INT32_MAX;
            for (unsigned j = i; j < n; j += partials) {
                if (input_a(j) > best) { best = input_a(j); index = j; }
            }
            pairs.push_back(bits(best));
            pairs.push_back(index);
        }
        return pairs;
    }
    if (check == "gemm") {
        Words expected;
        for (unsigned row = 0; row < n; ++row) {
            for (unsigned col = 0; col < matrix_width; ++col) {
                double dot = input_b(col + columns);
                for (unsigned k = 0; k < columns; ++k)
                    dot += input_a(row * columns + k) * input_b(k * matrix_width + col);
                expected.push_back(bits(float(dot)));
            }
        }
        return expected;
    }
    Words expected(n);
    for (unsigned i = 0; i < n; ++i) {
        const double x = input_a(i), y = input_b(i);
        double v;
        if (check == "add") v = x + y;
        else if (check == "mul") v = x * y;
        else if (check == "scale") v = x * input_b(0);
        else if (check == "silu" || check == "silu_mul")
            v = x / (1 + std::exp(-x)) * (check == "silu" ? 1 : y);
        else if (check == "sigmoid_mul") v = x / (1 + std::exp(-y));
        else if (check == "gelu" || check == "gelu_mul")
            v = 0.5 * x * (1 + std::tanh(0.7978845608 * x * (1 + 0.044715 * x * x))) *
                (check == "gelu" ? 1 : y);
        else if (check == "gemv") {
            v = input_b(i + columns);
            for (unsigned j = 0; j < columns; ++j) v += input_a(i * columns + j) * input_b(j);
        } else fail("unknown CPU check " + check);
        expected[i] = bits(float(v));
    }
    return expected;
}

// Only the caller-selected check determines the ABI fixture. No kernel names
// are used here, and every output originates in native QPU stores.
Words checked_dispatch(std::span<const uint8_t> image, Runner &runner) {
    constexpr uint32_t x = 0x10000000, y = 0x20000000, z = 0x30000000, bias = 0x40000000;
    const auto &opts = runner.opts;
    const auto &check = opts.check;
    const auto n = opts.n;
    const bool matrix = check == "gemv" || check == "gemm";
    Words a(matrix ? n * columns : n);
    for (size_t i = 0; i < a.size(); ++i) a[i] = bits(input_a(i));
    if (check == "sum") {
        do {
            const auto count = uint32_t(a.size());
            const auto outputs = 1 + (count - 1) / 16;
            Words out(outputs, 0x7fc00000);
            const qpu::Buffer buffers[] = {{x, a}, {z, out}};
            const uint32_t args[] = {x, z, count};
            runner.execute(qpu::bind(image, opts.entry, args, outputs), buffers);
            a = std::move(out);
        } while (a.size() > 1);
        return a;
    }

    const auto width = check == "gemm" ? matrix_width : 1u;
    Words b(matrix ? columns * width : check == "scale" ? 1 : n);
    for (size_t i = 0; i < b.size(); ++i) b[i] = bits(input_b(i));
    Words out(check == "argmax" ? 2 * partials : n * width, 0x7fc00000);
    Words offsets;
    std::vector<qpu::Buffer> buffers{{x, a}};
    Words args;
    unsigned invocations = n;
    bool inplace = false;
    if (check == "scale") {
        buffers.push_back({y, b});
        args = {x, y, n};
        inplace = true;
    } else if (check == "silu" || check == "gelu") {
        args = {x, n};
        inplace = true;
    } else if (check == "argmax") {
        buffers.push_back({z, out});
        args = {x, n, z};
        invocations = partials;
    } else if (matrix) {
        offsets.resize(check == "gemv" ? n : width);
        for (size_t i = 0; i < offsets.size(); ++i) offsets[i] = bits(input_b(i + columns));
        buffers.insert(buffers.end(), {{y, b}, {bias, offsets}, {z, out}});
        args = {x, y, bias, z, n};
        if (check == "gemm") args.push_back(width);
        args.push_back(columns);
        invocations = n * width;
    } else {
        buffers.insert(buffers.end(), {{y, b}, {z, out}});
        args = {x, y, z, n};
    }
    runner.execute(qpu::bind(image, opts.entry, args, invocations), buffers);
    if (inplace) return a;
    return out;
}

void verify(std::span<const uint8_t> image, Runner &runner) {
    const Options &opts = runner.opts;
    const auto expected = reference(opts.check, opts.n);
    const auto actual = checked_dispatch(image, runner);
    if (expected.size() != actual.size()) fail("output length mismatch");
    const bool approximate = opts.check.starts_with("silu") || opts.check.starts_with("gelu") ||
                             opts.check == "sigmoid_mul";
    double error = 0;
    for (size_t i = 0; i < expected.size(); ++i) {
        if (expected[i] == actual[i]) continue;
        const auto ref = std::bit_cast<float>(expected[i]), got = std::bit_cast<float>(actual[i]);
        const double diff = std::abs(double(ref) - got);
        if (!approximate || !std::isfinite(diff) || diff > 1e-5) {
            std::ostringstream os;
            os << "CPU mismatch index=" << i << " expected=0x" << std::hex << expected[i]
               << " actual=0x" << actual[i];
            fail(os.str());
        }
        error = std::max(error, diff);
    }
    std::cout << "PASS V3D 7.1 entry=" << opts.entry << " check=" << opts.check
              << " n=" << opts.n << " outputs=" << actual.size() << " max_abs_error=" << error;
    if (opts.check == "sum") std::cout << " sum=" << std::bit_cast<float>(actual[0]);
    std::cout << " cpu_match=yes";
}

} // namespace

int v3d_main(int argc, char **argv) {
    if (argc == 1 && std::string_view(argv[0]) == "--help") {
        std::cout << usage << '\n';
        return 0;
    }
    if (argc < 2 || (std::string_view(argv[0]) != "disasm" && std::string_view(argv[0]) != "run"))
        fail(usage);
    auto opts = parse(argc, argv);
    auto file = read_file(argv[1]);
    if (std::string_view(argv[0]) == "disasm") {
        if (opts.timing.requested()) fail("timing requires execution");
        if (opts.profile.summary || opts.profile.events || opts.profile.configured)
            fail("profiling requires execution");
        auto code = opts.entry.empty() ? raw_code(file, opts.hex) : qpu::extract(file, opts.entry);
        for (size_t pc = 0; pc < code.size(); ++pc)
            std::cout << qpu::disassemble(code[pc], pc) << '\n';
        return 0;
    }

    Runner runner{opts, opts.profile.open(), TimingReport(opts.timing)};
    if (!opts.check.empty()) {
        verify(file, runner);
    } else {
        qpu::Program program;
        if (opts.entry.empty()) {
            program.code = raw_code(file, opts.hex);
            program.uniforms = opts.uniforms;
            program.single_segment = opts.single;
            program.groups = opts.groups[0];
            program.groups_y = opts.groups[1];
            program.groups_z = opts.groups[2];
            program.local_size = opts.local;
        } else if (opts.extent[0]) {
            program = qpu::bind_nd(file, opts.entry, opts.args, opts.extent);
        } else {
            program = qpu::bind(file, opts.entry, opts.args, opts.n);
        }
        program.reverse = opts.reverse;
        program.shared_base = opts.shared;
        program.shared_bytes = opts.shared_bytes;
        std::vector<qpu::Buffer> buffers;
        for (auto &m : opts.buffers) buffers.push_back({m.addr, m.words});
        runner.execute(program, buffers);
        for (auto &m : opts.buffers) {
            std::cout << "buffer=0x" << std::hex << m.addr;
            for (auto value : m.words) std::cout << " 0x" << value;
            std::cout << std::dec << '\n';
        }
        std::cout << "OK V3D 7.1";
    }
    std::cout << " passes=" << runner.passes << " groups=" << runner.groups
              << " waves=" << runner.waves << " steps=" << runner.steps << '\n';
    return 0;
}
