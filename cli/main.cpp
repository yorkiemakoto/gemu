#include <gemu/gemu.h>
#include <gemu/v1.h>
#include "compute.hpp"

#include <charconv>
#include <fstream>
#include <iostream>
#include <memory>
#include <numeric>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace {

using Words = std::vector<uint32_t>;

constexpr char usage[] =
    "usage: gemu run FILE [--size N] [--max-steps N]\n"
    "       gemu backends [--json]\n"
    "       gemu run FILE --backend NAME [--entry NAME] [OPTIONS]\n"
    "       gemu replay FILE.gemutrace [--reverse] [--trace] [--dump NEW_FILE]\n"
    "       gemu diff FILE.gemutrace [--reverse] [--trace] [--dump NEW_FILE]\n"
    "       gemu v3d run FILE [OPTIONS]\n"
    "       gemu v3d disasm FILE [--entry NAME | --hex]\n"
    "\n"
    "run       Execute GPUEMU-V1 text by default. Use --backend for a compute target.\n"
    "          --size N       1..4194304 elements (default 1003)\n"
    "          --max-steps N  Total SIMD instruction budget (default 10000000)\n"
    "backends  List v1, v3d, ptx, gfx900 and gfx1030. See gemu run --help.\n"
    "replay    Relocate and execute one recorded V3D dispatch. --dump writes output BOs.\n"
    "          --reverse changes group and wave scheduling for both replay and diff.\n"
    "diff      Compare captured outputs bitwise. --trace logs GEMU PCs and memory.\n"
    "V3D run/replay/diff: --profile NEW_JSONL [--line-size BYTES] --events NEW_CSV\n"
    "                     --timing NEW_JSONL [--timing-set KEY=N] [--timing-repeat N]\n"
    "                     [--timing-sync FILE]  Estimate Pi 5 synchronous call time.\n"
    "                     [--timing-phase FILE] Add Pi 5 estimates with measured entry clocks.\n"
    "v3d       Run or disassemble V3D 7.1 QPU code. See gemu v3d --help.";

struct Example {
    bool per_group;
    std::string check;
    std::vector<uint64_t> code;
};

struct Options {
    const char *path;
    uint32_t size = 1003;
    uint64_t limit = gemu_get_device()->default_max_steps;
};

Options parse_args(int argc, char **argv) {
    if (argc < 3 || std::string_view(argv[1]) != "run" || (argc - 3) % 2)
        throw std::runtime_error(usage);
    Options opts{argv[2]};
    for (int i = 3; i < argc; i += 2) {
        const std::string_view key(argv[i]), value(argv[i + 1]);
        uint64_t n = 0;
        const auto *last = value.data() + value.size();
        auto [end, error] = std::from_chars(value.data(), last, n);
        if (error != std::errc{} || end != last || !n)
            throw std::runtime_error("expected a positive integer for " + std::string(key));
        if (key == "--size") {
            if (n > 4'194'304) throw std::runtime_error("--size exceeds 4194304");
            opts.size = uint32_t(n);
        } else if (key == "--max-steps") {
            opts.limit = n;
        } else {
            throw std::runtime_error("unknown option " + std::string(key));
        }
    }
    return opts;
}

Example load(const std::string &path) {
    std::ifstream input(path);
    if (!input) throw std::runtime_error("cannot open " + path);

    Example example{};
    size_t line_number = 0;
    auto invalid = [&](const std::string &why) {
        throw std::runtime_error(path + ":" + std::to_string(line_number) + ": " + why);
    };

    for (std::string line; std::getline(input, line);) {
        ++line_number;
        std::istringstream fields(line.substr(0, line.find('#')));
        std::string token, extra;
        if (line_number == 1) {
            std::string shape;
            if (!(fields >> token >> shape >> example.check) || token != "GPUEMU-V1" ||
                (shape != "elements" && shape != "groups") ||
                (example.check != "add" && example.check != "mul" && example.check != "sum") ||
                (fields >> extra))
                invalid("expected GPUEMU-V1 <elements|groups> <add|mul|sum>");
            example.per_group = shape == "groups";
            continue;
        }
        if (!(fields >> token)) continue;
        uint64_t word = 0;
        auto [end, error] = std::from_chars(token.data(), token.data() + token.size(), word, 16);
        if (token.size() != 16 || error != std::errc{} || end != token.data() + token.size() ||
            (fields >> extra))
            invalid("expected exactly one 16-digit hex instruction");
        if (example.code.size() == GEMU_V1_MAX_WORDS) invalid("program too long");
        example.code.push_back(word);
    }
    if (input.bad() || !input.eof()) invalid("read error");
    if (example.code.empty()) invalid("empty program");
    return example;
}

void require(gemu_status status) {
    if (status != GEMU_OK) throw std::runtime_error(gemu_last_error());
}

gemu_addr buffer(gemu_context *ctx, size_t count, const uint32_t *initial = nullptr) {
    gemu_addr base = 0;
    const auto bytes = count * sizeof(uint32_t);
    require(gemu_alloc(ctx, bytes, &base));
    if (initial) require(gemu_upload(ctx, base, initial, bytes));
    return base;
}

struct Result {
    Words values;
    uint64_t groups = 0;
    uint64_t steps = 0;
    uint32_t passes = 0;
};

Result run(const Example &example, const Words &a, const Words &b, uint64_t limit) {
    const auto *device = gemu_get_device();
    gemu_context *raw = nullptr;
    require(gemu_create_context(device, &raw));
    std::unique_ptr<gemu_context, decltype(&gemu_destroy_context)> ctx(raw, gemu_destroy_context);
    auto input = buffer(ctx.get(), a.size(), a.data());
    const auto second = buffer(ctx.get(), b.size(), b.data());

    Result result;
    auto count = uint32_t(a.size());
    do {
        const auto outputs = example.per_group ? 1 + (count - 1) / device->simd_width : count;
        const auto output = buffer(ctx.get(), outputs);
        if (result.steps == limit)
            throw std::runtime_error("step limit reached before pass=" +
                                     std::to_string(result.passes + 1) + " group=0 pc=0");
        const gemu_launch job{example.code.data(), example.code.size(), count,
                                {input, second, output}, limit - result.steps};
        gemu_stats stats{};
        ++result.passes;
        if (gemu_dispatch(ctx.get(), &job, &stats) != GEMU_OK)
            throw std::runtime_error("pass=" + std::to_string(result.passes) + " " +
                                     gemu_last_error());
        result.steps += stats.steps;
        result.groups += stats.groups;
        require(gemu_free(ctx.get(), input));
        input = output;
        count = outputs;
    } while (example.per_group && count > 1);

    result.values.resize(count);
    require(gemu_download(ctx.get(), result.values.data(), input, count * sizeof(uint32_t)));
    return result;
}

// The oracle never supplies data to the device or to the next reduction pass.
void verify(const std::string &check, const Words &a, const Words &b, const Words &actual) {
    const size_t expected_size = check == "sum" ? 1 : a.size();
    if (actual.size() != expected_size) throw std::runtime_error("reference size mismatch");
    for (size_t i = 0; i < actual.size(); ++i) {
        uint64_t ref;
        if (check == "sum")
            ref = std::accumulate(a.begin(), a.end(), uint64_t{0});
        else if (check == "add")
            ref = uint64_t{a[i]} + b[i];
        else
            ref = uint64_t{a[i]} * b[i];
        if (actual[i] != uint32_t(ref))
            throw std::runtime_error("reference mismatch index=" + std::to_string(i) +
                                     " expected=" + std::to_string(uint32_t(ref)) +
                                     " actual=" + std::to_string(actual[i]));
    }
}

} // namespace

std::vector<uint64_t> compute_v1_words(const char *path) { return load(path).code; }

int replay_main(int argc, char **argv, bool diff);
int v3d_main(int argc, char **argv);

int main(int argc, char **argv) {
    try {
        if (argc == 2 && std::string_view(argv[1]) == "--help") {
            std::cout << usage << '\n';
            return 0;
        }
        if (argc >= 2 && std::string_view(argv[1]) == "v3d")
            return v3d_main(argc - 2, argv + 2);
        if (argc >= 2) {
            std::string_view command = argv[1];
            if (command == "backends") return backends_main(argc - 2, argv + 2);
            if (command == "run") {
                for (int i = 2; i < argc; ++i)
                    if (std::string_view(argv[i]) == "--backend" ||
                        (argc == 3 && std::string_view(argv[i]) == "--help"))
                        return compute_main(argc - 2, argv + 2);
            }
            if (command == "replay" || command == "diff")
                return replay_main(argc - 2, argv + 2, command == "diff");
        }
        const auto opts = parse_args(argc, argv);
        const auto example = load(opts.path);
        Words a(opts.size), b(opts.size);
        for (uint32_t i = 0; i < opts.size; ++i) {
            a[i] = i + 1;
            b[i] = 2 * i + 3;
        }
        const auto result = run(example, a, b, opts.limit);
        verify(example.check, a, b, result.values);
        const auto checksum = std::accumulate(result.values.begin(), result.values.end(), uint64_t{0});
        std::cout << "PASS " << opts.path << " n=" << opts.size << " SIMD="
                  << gemu_get_device()->simd_width << " passes=" << result.passes
                  << " groups=" << result.groups << " steps=" << result.steps
                  << " outputs=" << result.values.size() << " checksum=" << checksum
                  << " cpu_match=yes\n";
        return 0;
    } catch (const std::exception &e) {
        std::cerr << "gemu: " << e.what() << '\n';
        return 1;
    }
}
