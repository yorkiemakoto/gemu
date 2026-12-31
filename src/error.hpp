#pragma once

#include <gpuemu/gpuemu.h>
#include <cstdio>

namespace gpuemu {

struct Fault {
    gpuemu_status status;
    char message[256];
};

template<class... Args>
[[noreturn]] void fail(gpuemu_status status, const char *format, Args... args) {
    Fault fault{status, {}};
    if constexpr (sizeof...(args) == 0)
        std::snprintf(fault.message, sizeof fault.message, "%s", format);
    else
        std::snprintf(fault.message, sizeof fault.message, format, args...);
    throw fault;
}

} // namespace gpuemu
