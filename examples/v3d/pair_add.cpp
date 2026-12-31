#include <gpuemu/v3d.hpp>

#include <array>
#include <bit>
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>
#include <vector>

namespace qpu = gpuemu::v3d;

int main(int argc, char **argv) {
    try {
        if (argc != 2) throw std::runtime_error("usage: pair_add IMAGE");
        std::ifstream input(argv[1], std::ios::binary);
        if (!input) throw std::runtime_error("cannot open image");
        const std::vector<uint8_t> image(std::istreambuf_iterator<char>(input), {});

        // The kernel takes (x, y, z, n). The three pointers are GPU byte addresses.
        constexpr uint32_t x = 0x1000, y = 0x2000, z = 0x3000, n = 2;
        const uint32_t args[] = {x, y, z, n};
        const auto program = qpu::bind(image, "pair_add", args, n);

        auto bits = [](float f) { return std::bit_cast<uint32_t>(f); };
        std::array<uint32_t, n> a{bits(1.0f), bits(3.0f)};
        std::array<uint32_t, n> b{bits(2.0f), bits(4.0f)};
        std::array<uint32_t, n> out{};
        const qpu::Buffer buffers[] = {{x, a}, {y, b}, {z, out}};
        const auto result = qpu::run(program, buffers);

        if (out[0] != bits(3.0f) || out[1] != bits(7.0f))
            throw std::runtime_error("unexpected pair_add result");
        std::cout << std::bit_cast<float>(out[0]) << ' ' << std::bit_cast<float>(out[1])
                  << " waves=" << result.waves << '\n';
        return 0;
    } catch (const std::exception &e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
