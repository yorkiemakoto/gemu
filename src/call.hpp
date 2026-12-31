#pragma once

#include "error.hpp"
#include <new>

namespace gpuemu {

inline thread_local char last_error[256];

template<class F>
gpuemu_status call(F action) noexcept {
    last_error[0] = '\0';
    try {
        action();
        return GPUEMU_OK;
    } catch (const gpuemu::Fault &f) {
        std::snprintf(last_error, sizeof last_error, "%s", f.message);
        return f.status;
    } catch (const std::bad_alloc &) {
        std::snprintf(last_error, sizeof last_error, "host allocation failed");
        return GPUEMU_OUT_OF_MEMORY;
    } catch (...) {
        std::snprintf(last_error, sizeof last_error, "unexpected internal error");
        return GPUEMU_INTERNAL_ERROR;
    }
}

} // namespace gpuemu
