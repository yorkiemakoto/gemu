#include "interpreter.hpp"
#include "error.hpp"

#include <array>
#include <bitset>
#include <cinttypes>
#include <ostream>

namespace gpuemu {
namespace {

constexpr uint32_t width = GPUEMU_V1_WIDTH;
using Registers = std::array<uint32_t, GPUEMU_V1_REGISTERS>;

struct Wave {
    uint32_t pc = 0;
    std::bitset<width> active;
    std::array<Registers, width> lanes{};

    template<class F>
    void each(F action) {
        for (uint32_t lane = 0; lane < width; ++lane)
            if (active[lane])
                action(lane, lanes[lane]);
    }
};

void run_group(AddressSpace &memory, std::span<const v1::Instruction> program,
               const gpuemu_launch &launch, gpuemu_stats &stats, V1Observation *observe) {
    const uint32_t group = stats.groups;
    const uint32_t first = group * width;
    Wave wave;
    for (uint32_t l = 0; l < width; ++l)
        wave.active[l] = l < launch.threads - first;

    while (true) {
        if (wave.pc >= program.size())
            fail(GPUEMU_INVALID_INSTRUCTION, "group=%u pc=%u: fell off program without END",
                 group, wave.pc);
        if (stats.steps == launch.max_steps)
            fail(GPUEMU_STEP_LIMIT, "group=%u pc=%u: step limit %" PRIu64 " reached",
                 group, wave.pc, launch.max_steps);

        const auto [op, dst, a, b, imm] = program[wave.pc];
        if (observe && observe->trace)
            *observe->trace << "group=" << group << " wave=0 pc=" << wave.pc
                            << " op=" << unsigned(op) << " mask=0x" << std::hex
                            << wave.active.to_ulong() << std::dec << '\n';
        auto next = wave.pc + 1;
        switch (op) {
        case GPUEMU_END:
            ++stats.steps;
            return;
        case GPUEMU_JMP:
            next = imm;
            break;
        case GPUEMU_BANY:
            wave.each([&](uint32_t, const Registers &r) {
                if (r[a]) next = imm;
            });
            break;
        case GPUEMU_MASK:
            wave.each([&](uint32_t lane, const Registers &r) { wave.active[lane] = r[a] != 0; });
            break;
        case GPUEMU_REDUCE_ADD: {
            // Read every source before broadcasting, including when dst == a.
            uint32_t sum = 0;
            wave.each([&](uint32_t, const Registers &r) { sum += r[a]; });
            wave.each([&](uint32_t, Registers &r) { r[dst] = sum; });
            break;
        }
        case GPUEMU_LD:
        case GPUEMU_ST:
            wave.each([&](uint32_t lane, Registers &r) {
                try {
                    if (observe) ++(op == GPUEMU_LD ? observe->loads : observe->stores);
                    if (op == GPUEMU_LD)
                        r[dst] = memory.load(launch.buffers[imm], r[a]);
                    else
                        memory.store(launch.buffers[imm], r[b], r[a]);
                } catch (const Fault &f) {
                    fail(f.status, "group=%u pc=%u lane=%u %s slot=%u: %s",
                         group, wave.pc, lane, op == GPUEMU_LD ? "LD" : "ST", imm, f.message);
                }
            });
            break;
        default:
            wave.each([&](uint32_t lane, Registers &r) {
                switch (op) {
                case GPUEMU_MOVI:  r[dst] = imm; break;
                case GPUEMU_TID:   r[dst] = first + lane; break;
                case GPUEMU_LANE:  r[dst] = lane; break;
                case GPUEMU_GROUP: r[dst] = group; break;
                case GPUEMU_ADD:   r[dst] = r[a] + r[b]; break;
                case GPUEMU_MUL:   r[dst] = r[a] * r[b]; break;
                case GPUEMU_SUB:   r[dst] = r[a] - r[b]; break;
                case GPUEMU_LT:    r[dst] = r[a] < r[b]; break;
                default: fail(GPUEMU_INTERNAL_ERROR, "pc=%u: unhandled opcode", wave.pc);
                }
            });
        }
        wave.pc = next;
        ++stats.steps;
    }
}

} // namespace

void execute(AddressSpace &memory, std::span<const v1::Instruction> program,
             const gpuemu_launch &launch, gpuemu_stats &stats, V1Observation *observe) {
    const auto groups = 1 + (launch.threads - 1) / width;
    while (stats.groups < groups) {
        run_group(memory, program, launch, stats, observe);
        ++stats.groups;
    }
}

} // namespace gpuemu
