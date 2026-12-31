#pragma once

#include <gemu/profile.hpp>
#include "../memory.hpp"

namespace gpuemu::v3d {

class Timeline;

struct Observer {
    gemu_observer emit = nullptr;
    void *user = nullptr;
};

// Common register decoder. Only the BO path supplies buffer lengths.
Program decode_csd(const uint32_t cfg[8]);

class CsdRunner {
public:
    virtual ~CsdRunner() = default;
    virtual bool advance(uint64_t budget) = 0; // true after the last store
};

// Fetch code and uniforms at issue time. Memory and result outlive the runner.
std::unique_ptr<CsdRunner> start_csd(const uint32_t cfg[8], WordMemory &memory,
                                     uint64_t limit, Result &result, Timeline *model = nullptr);

void execute(const Program &program, AddressSpace &memory, uint64_t limit,
             Result &result, Observer observer, std::ostream *trace = nullptr,
             Timeline *model = nullptr);

} // namespace gpuemu::v3d
