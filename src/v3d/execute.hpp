#pragma once

#include <gemu/device.h>
#include <gemu/v3d.hpp>
#include "../memory.hpp"

namespace gpuemu::v3d {

struct Observer {
    gemu_observer emit = nullptr;
    void *user = nullptr;
};

void execute(const Program &program, AddressSpace &memory, uint64_t limit,
             Result &result, Observer observer, std::ostream *trace = nullptr);

} // namespace gpuemu::v3d
