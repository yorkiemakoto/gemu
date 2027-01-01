#pragma once

#include <gemu/timing.h>
#include <gemu/trace.hpp>
#include <memory>

namespace gpuemu::v3d {

class Timeline;

// Optional estimate of one synchronous EwokOS call. Feed the final stats
// and wave count of a forward, default P4 run (keep_cache may vary).
// No part of this estimate enters the simulated clock or device deadlines.
struct SyncEstimate {
    double reference_us, fixed_us, compute_us, memory_us, transfer_us, total_us;
};

struct SyncCalibration {
    std::string train_sha256;
    uint32_t reference_ns{}, reference_ps{}, fixed_ns{}, cap{}, dependency{};
    uint32_t compute_ps{}, memory_ps{}, transaction_ps{}, byte_ps{};

    static SyncCalibration load(std::istream &);
    SyncEstimate estimate(const gemu_timing_stats &, uint32_t waves) const;
};

// Pi 5 entry clock paired outside the synchronous call. All timestamps use
// one origin. Supply the second forward repetition with default P4 + keep_cache.
struct EntryClock {
    uint32_t hz{}, common{}, u1_us{}, cnt1{};
    uint64_t ns{};
    uint32_t tick_us{}, cnt2{}, u2_us{}, start{};

    static constexpr unsigned threshold_us = 150;
    static constexpr double scale = 0.5;
    static bool supports(const SyncCalibration &);
    uint32_t age_ticks() const;
    double estimate(const SyncCalibration &, const gemu_timing_stats &, uint32_t waves) const;
};

// Serialize calls. Tags may persist across jobs at the same GPU VAs.
// No data is cached. Failed jobs discard their timing state.
class Timing {
    std::unique_ptr<Timeline> model;

public:
    explicit Timing(const gemu_timing_config &config = gemu_timing_default());
    ~Timing();
    void reset();
    gemu_timing_stats stats() const;

    Result run(const Program &, std::span<const Buffer> = {}, uint64_t limit = 10'000'000,
               std::ostream *trace = nullptr, gemu_observer observe = nullptr, void *user = nullptr);
    Replay replay(const Dispatch &);
};

} // namespace gpuemu::v3d
