#pragma once

#include <gemu/timing.hpp>
#include <cstdio>
#include <optional>
#include <set>

struct TimingOptions {
    const char *path = nullptr;
    const char *sync_path = nullptr;
    const char *phase_path = nullptr;
    gemu_timing_config config = gemu_timing_default();
    std::set<std::string_view> keys;
    unsigned repeat = 1;

    bool parse(std::string_view flag, const char *value);
    bool requested() const { return path || sync_path || phase_path || !keys.empty(); }
};

// Each repetition starts with the same bytes. Forward functional output,
// trace and profile only once, even when sampling a warm cache.
class TimingReport {
    using File = std::unique_ptr<FILE, decltype(&std::fclose)>;
    File file{nullptr, std::fclose};
    const TimingOptions &options;
    std::unique_ptr<gemu::v3d::Timing> timing;
    std::optional<gemu::v3d::SyncCalibration> calibration;
    std::vector<gemu::v3d::EntryClock> clocks;
    uint64_t dispatch = 0;
    void write(std::string_view entry, bool reverse, unsigned repetition, uint32_t waves);

public:
    explicit TimingReport(const TimingOptions &opts);
    gemu::v3d::Result run(std::string_view entry, const gemu::v3d::Program &program,
                          std::span<const gemu::v3d::Buffer> buffers, uint64_t limit,
                          std::ostream *trace, const gemu_csd &job);
    gemu::v3d::Replay replay(const gemu::v3d::Dispatch &d);
};
