#pragma once

#include <gemu/device.h>
#include <gemu/v3d.hpp>
#include <memory>

namespace gpuemu::v3d {

// Direct, synchronous execution with the same event stream as a CSD job.
Result run_observed(const Program &, std::span<const Buffer>, uint64_t limit,
                    std::ostream *trace, gemu_observer observe, void *user);

// One serialized stream of dispatches. Paths are exclusive-create or null.
// Pair begin/finish around each successful run. Cancel on execution failure.
// For replay, attach to a copy of the job. Any previous observer is forwarded.
class Profiler {
    struct Impl;
    std::unique_ptr<Impl> state;

public:
    Profiler(const char *jsonl, const char *csv, uint32_t line_size = 64);
    ~Profiler();
    gemu_csd begin(gemu_csd job, std::string_view entry, bool reverse = false);
    void finish();
    void cancel();
};

} // namespace gpuemu::v3d
