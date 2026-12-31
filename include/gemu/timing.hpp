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
