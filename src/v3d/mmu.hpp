#pragma once

#include <gemu/mmio.h>
#include "../memory.hpp"
#include <array>

namespace gpuemu::v3d {

// EwokOS uses a single 4 MiB table of 4 KiB pages. Model positive
// translations only. Cache organization is a host implementation detail.
class Mmu final : public WordMemory {
public:
    explicit Mmu(const gemu_bus &bus) : bus_(bus) {}
    uint32_t read(uint32_t offset) const;
    void write(uint32_t offset, uint32_t value);
    void check_mode() const;
    uint32_t take_interrupt();

    uint32_t load(gpuemu_addr base, uint32_t index) override;
    void check_store(gpuemu_addr base, uint32_t index) override;
    void store(gpuemu_addr base, uint32_t index, uint32_t value) override;

private:
    struct Entry { uint32_t vpn = 0, pte = 0; };
    std::array<Entry, 64> cache_{};
    gemu_bus bus_;
    uint32_t ctl_ = 0, mmuc_ = 0, table_ = 0, illegal_ = 0;
    uint32_t violation_ = 0, interrupt_ = 0;

    uint64_t translate(uint32_t va, bool writing);
    uint32_t read_pa(uint64_t pa, uint32_t va, const char *kind) const;
};

} // namespace gpuemu::v3d
