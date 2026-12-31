#pragma once

#include <gemu/timing.hpp>
#include "decode.hpp"

namespace gpuemu::v3d {

enum class Access { load, store, atomic, unifa };

// One ordered issue stream, shared by direct, BO replay and P3 execution.
// stats.cycles is the next issue/retirement boundary, never host wall time.
class Timeline {
    struct Line {
        uint64_t stamp = 0, ready = 0;
        uint32_t tag = 0;
        bool dirty = false;
    };
    struct Cache {
        std::vector<Line> lines;
        uint32_t ways;
        uint64_t port = 0;
        Line &select(uint32_t tag);
        void begin(bool warm);
    };
    struct Wave {
        std::array<std::array<uint64_t, 16>, 64> rf{};
        uint64_t flags = 0, rtop = 0, tmud = 0, unifa = 0;
        uint64_t store = 0, scalar = 0, memory = 0;
        std::array<uint64_t, 16> responses{};
        unsigned head = 0, tail = 0;
    };
    const gemu_timing_config cfg;
    Cache l1, l2;
    std::vector<uint64_t> slots;
    uint64_t stamp = 0, command = 0, bus = 0;
    uint64_t add = 0, mul = 0, sfu = 0, retire = 0;
    uint64_t request = 0;
    uint32_t shared_base = 0, shared_bytes = 0;
    std::vector<Wave> waves;

    uint64_t dram(uint64_t at, bool write);
    uint64_t lower(uint32_t tag, uint64_t at, bool write);
    uint64_t line(uint32_t tag, uint64_t at, bool write);
    void wait(uint64_t until, uint64_t &counter);

public:
    gemu_timing_stats stats{};
    uint64_t elapsed = UINT64_MAX;
    bool due() const { return stats.cycles <= elapsed; }
    explicit Timeline(const gemu_timing_config &config);
    void reset();
    void invalidate();
    void begin();
    void group(const Program &program);
    void prepare(unsigned wave, const Instruction &i, uint32_t masks, bool last);
    void issue(unsigned wave, const Instruction &i, uint32_t masks);
    void memory(unsigned wave, Access kind, const Vector &bases, uint32_t mask, unsigned width);
    void clear_rtop(unsigned wave) { waves[wave].rtop = 0; }
    void end_store(unsigned wave);
    void synchronize(bool barrier);
};

// Borrowed only by the private synchronous replay context.
void attach_timeline(gemu_v3d_context *ctx, Timeline *model);
Replay replay_impl(const Dispatch &, Timeline *);

} // namespace gpuemu::v3d
