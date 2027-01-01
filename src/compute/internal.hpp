#pragma once

#include <gemu/backend.hpp>
#include "../memory.hpp"
#include <array>
#include <stdexcept>
#include <string>
#include <vector>

namespace gemu::compute::detail {

[[noreturn]] inline void reject(const std::string &s) { throw std::runtime_error(s); }

enum class Kind { alu, branch, load, scalar_load, store };

// The two vendor interpreters share dispatch accounting and checked global
// memory, never a decoder, register file or control flow implementation.
struct Machine {
    const Dispatch &job;
    gpuemu::AddressSpace &memory;
    Result &result;
    uint32_t group{}, wave{}, pc{};

    void shape(uint32_t local);
    void issue(uint32_t at, uint64_t mask, std::string_view opcode, Kind kind);
    [[noreturn]] void fault(uint32_t lane, const std::string &why) const;
    uint32_t load(uint32_t lane, uint64_t address);
    void store(uint32_t lane, uint64_t address, uint32_t value);

    void access(uint32_t lane, uint64_t address, uint32_t value, bool write);
    std::array<uint64_t, 64 * 4> sectors{}; // wave64 × dwordx4
    unsigned used{};
};

inline uint64_t mask_for(unsigned lanes) {
    return lanes == 64 ? UINT64_MAX : (uint64_t{1} << lanes) - 1;
}

void ptx(Machine &);
void amdgpu(Machine &);

} // namespace gemu::compute::detail
