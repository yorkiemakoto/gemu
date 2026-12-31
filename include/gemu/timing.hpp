#pragma once

#include <gemu/timing.h>
#include <gemu/trace.hpp>
#include <memory>

namespace gpuemu::v3d {

class Timeline;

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
