// Execute the four entries of examples/v3d/kernels.cu on four backends.
// Build with CMake's compute_crosscheck target, no GPU or vendor SDK required.
#include <gemu/backend.hpp>
#include <algorithm>
#include <array>
#include <bit>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
using namespace gemu::compute;
using Words = std::vector<uint32_t>;
using Args = std::vector<uint64_t>;
constexpr uint64_t x = 0x100000, y = 0x200000, z = 0x300000, out = 0x400000;
constexpr uint32_t guard = 0x7fabc123, head = 8, tail = 13;

uint32_t bits(double f) { return std::bit_cast<uint32_t>(float(f)); }
double value(uint32_t word) { return std::bit_cast<float>(word); }

Words input(unsigned n, unsigned factor) {
    Words data(std::max(1u, n));
    for (unsigned i = 0; i < n; ++i)
        data[i] = bits((int((i * factor + i / 5 + 13) % 67) - 33) / 8.0);
    return data;
}

struct Device {
    Backend id;
    std::vector<uint8_t> image;
    unsigned dispatches{}, outputs{};

    Device(Backend target, const std::string &path) : id(target) {
        std::ifstream f(path, std::ios::binary);
        if (!f) throw std::runtime_error("cannot open " + path);
        image.assign(std::istreambuf_iterator<char>(f), {});
    }

    Words launch(std::string_view entry, const Args &args, std::vector<Buffer> maps,
                 const Words &reference, uint64_t loads) {
        const auto n = uint32_t(reference.size());
        Words data(head + n + tail, guard);
        maps.push_back({out - head * 4, data, Access::write});
        const Dispatch job{id, image, entry, n, args, 128};
        const auto result = run(job, maps);
        const std::string label = std::string(backend(id).name) + "/" + std::string(entry) +
                                  " n=" + std::to_string(n);
        if (result.stores != n || result.loads != loads || result.groups != (n + 127) / 128)
            throw std::runtime_error(label + " dispatch counters differ");
        for (unsigned i = 0; i < data.size(); ++i) {
            const auto expected = i < head || i >= n + head ? guard : reference[i - head];
            if (data[i] != expected)
                throw std::runtime_error(label + " word " + std::to_string(i) + " differs");
        }
        ++dispatches;
        outputs += n;
        return {data.begin() + head, data.end() - tail};
    }

    void pairs(unsigned n) {
        auto a = input(n, 3), b = input(n, 7);
        for (bool mul : {false, true}) {
            Words ref(n);
            for (unsigned i = 0; i < n; ++i) {
                const auto u = value(a[i]), v = value(b[i]);
                ref[i] = bits(mul ? u * v : u + v);
            }
            launch(mul ? "pair_mul" : "pair_add", {x, y, out, n},
                   {{x, a, Access::read}, {y, b, Access::read}}, ref, 2 * n);
        }
    }

    void reduction(unsigned n) {
        auto a = input(n, 11);
        double total{};
        for (auto word : a) total += value(word);
        do {
            Words ref((n + 15) / 16);
            for (unsigned i = 0; i < ref.size(); ++i) {
                double sum{};
                for (auto j = i * 16; j < std::min(n, i * 16 + 16); ++j) sum += value(a[j]);
                ref[i] = bits(sum);
            }
            // Feed the next pass the actual prior readback.
            a = launch("chunk_sum", {x, out, n}, {{x, a, Access::read}}, ref, n);
            n = uint32_t(a.size());
        } while (n > 1);
        if (a.front() != bits(total)) throw std::runtime_error("final sum differs");
    }

    void matrix(unsigned rows, unsigned cols, unsigned depth) {
        auto a = input(rows * depth, 17), b = input(cols * depth, 31), bias = input(cols, 51);
        Words ref(rows * cols);
        for (unsigned i = 0; i < rows; ++i) for (unsigned j = 0; j < cols; ++j) {
            double sum = value(bias[j]);
            for (unsigned k = 0; k < depth; ++k)
                sum += value(a[i * depth + k]) * value(b[k * cols + j]);
            ref[i * cols + j] = bits(sum);
        }
        launch("matrix_bias", {x, y, z, out, rows, cols, depth},
               {{x, a, Access::read}, {y, b, Access::read}, {z, bias, Access::read}},
               ref, rows * cols * (2 * depth + 1));
    }
};

} // namespace

int main(int argc, char **argv) {
    try {
        if (argc != 2) throw std::runtime_error("usage: compute_crosscheck PATH_TO_EXAMPLES");
        std::string dir = argv[1];
        struct File { Backend id; const char *path; };
        constexpr File files[] = {
            {Backend::v3d, "/v3d/kernels.v3d"}, {Backend::ptx, "/compute/shared.ptx"},
            {Backend::gfx900, "/compute/shared-gfx900.elf"},
            {Backend::gfx1030, "/compute/shared-gfx1030.elf"}
        };
        for (auto file : files) {
            Device device(file.id, dir + file.path);
            for (unsigned n : {1u, 15u, 16u, 17u, 31u, 32u, 33u, 63u, 64u, 65u,
                               127u, 128u, 129u, 1003u, 4099u}) {
                device.pairs(n);
                device.reduction(n);
            }
            for (unsigned cols : {1u, 2u, 3u, 7u, 19u, 32u, 65u, 129u, 257u})
                for (unsigned depth : {0u, 1u, 3u, 8u}) device.matrix(3, cols, depth);
            device.matrix(17, 23, 13);
            std::cout << "PASS " << backend(file.id).name << " entries=4 dispatches="
                      << device.dispatches << " outputs=" << device.outputs
                      << " guards_per_dispatch=" << head + tail << " bitwise=yes\n";
        }
    } catch (const std::exception &e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
