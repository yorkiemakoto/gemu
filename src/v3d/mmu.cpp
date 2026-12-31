#include "mmu.hpp"
#include "../error.hpp"

#include <cinttypes>
#include <utility>

namespace gpuemu::v3d {
namespace {
constexpr uint32_t pfn_mask = 0x00ffffff;
constexpr uint32_t faults = GEMU_MMU_WRITE_FAULT | GEMU_MMU_PT_INVALID_FAULT | GEMU_MMU_CAP_FAULT;
constexpr uint32_t required = GEMU_MMU_ENABLE | GEMU_MMU_PT_INVALID_ENABLE |
                              GEMU_MMU_PT_INVALID_ABORT | GEMU_MMU_WRITE_ABORT;
constexpr uint32_t controls = required | GEMU_MMU_CAP_ABORT | GEMU_MMU_CAP_INT |
                              GEMU_MMU_PT_INVALID_INT | GEMU_MMU_WRITE_INT;

uint32_t word_va(gpuemu_addr base, uint32_t index) {
    const uint64_t offset = uint64_t(index) * 4;
    if (base > UINT32_MAX || offset > UINT32_MAX - base || base % 4)
        fail(GEMU_MEMORY_FAULT, "unaligned or overflowing GPU VA base=0x%" PRIx64 " index=%u",
             base, index);
    return uint32_t(base + offset);
}
} // namespace

uint32_t Mmu::read(uint32_t offset) const {
    switch (offset) {
    case GEMU_MMUC_CONTROL: return mmuc_;
    case GEMU_MMU_CTL: return ctl_;
    case GEMU_MMU_PT_PA_BASE: return table_;
    case GEMU_MMU_ILLEGAL_ADDR: return illegal_;
    case GEMU_MMU_HIT: case GEMU_MMU_MISSES: case GEMU_MMU_STALLS:
        return 0; // stats disabled
    case GEMU_MMU_DEBUG_INFO: return (6u << 8) | (6u << 4); // 30+6 PA and VIO bits
    case GEMU_MMU_VIO_ADDR: return violation_ >> 4; // upper 32 of 36 bits
    case GEMU_MMU_VIO_ID: return 0; // L2T class, no per-client modeling
    default: fail(GEMU_INVALID_ARGUMENT, "unsupported MMU read +0x%x", offset);
    }
}

void Mmu::write(uint32_t offset, uint32_t value) {
    switch (offset) {
    case GEMU_MMUC_CONTROL:
        if (value & ~3u) break;
        if ((value & GEMU_MMUC_FLUSH) || !(value & GEMU_MMUC_ENABLE)) cache_ = {};
        mmuc_ = value & GEMU_MMUC_ENABLE;
        return;
    case GEMU_MMU_PT_PA_BASE:
        // The entire 2^20-entry table must fit on the 36-bit bus.
        if (value > pfn_mask - 1023) break;
        table_ = value;
        cache_ = {};
        return;
    case GEMU_MMU_ILLEGAL_ADDR:
        if (value & ~(0x80000000u | pfn_mask)) break;
        illegal_ = value;
        return;
    case GEMU_MMU_CTL:
        if (value & ~(controls | faults | GEMU_MMU_TLB_CLEAR)) break;
        if ((value & GEMU_MMU_TLB_CLEAR) || !(value & GEMU_MMU_ENABLE)) cache_ = {};
        ctl_ = (value & controls) | (ctl_ & faults & ~value); // sticky W1C
        return;
    }
    fail(GEMU_INVALID_ARGUMENT, "unsupported MMU write +0x%x value=0x%x", offset, value);
}

void Mmu::check_mode() const {
    if ((ctl_ & required) != required)
        fail(GEMU_MEMORY_FAULT, "need MMU with invalid-page and write abort enabled, CTL=0x%x", ctl_);
}

uint32_t Mmu::take_interrupt() { return std::exchange(interrupt_, 0); }

uint32_t Mmu::read_pa(uint64_t pa, uint32_t va, const char *kind) const {
    uint32_t value = 0;
    if (bus_.read(bus_.user, pa, &value, sizeof value))
        fail(GEMU_MEMORY_FAULT, "%s DMA read failed VA=0x%x PA=0x%" PRIx64, kind, va, pa);
    return value;
}

uint64_t Mmu::translate(uint32_t va, bool writing) {
    const auto vpn = va >> 12;
    auto &entry = cache_[vpn % cache_.size()];
    uint32_t pte = entry.pte;
    if (!pte || entry.vpn != vpn) {
        const uint64_t pte_pa = (uint64_t(table_) << 12) + 4 * vpn;
        pte = read_pa(pte_pa, va, "PTE");
        if (!(pte & GEMU_PTE_VALID)) {
            violation_ = va;
            ctl_ |= GEMU_MMU_PT_INVALID_FAULT;
            if (ctl_ & GEMU_MMU_PT_INVALID_INT) interrupt_ = GEMU_INT_MMU_PTI;
            fail(GEMU_MEMORY_FAULT, "invalid PTE VA=0x%x PTE_PA=0x%" PRIx64 " value=0x%x",
                 va, pte_pa, pte);
        }
        if (pte & ~(pfn_mask | GEMU_PTE_VALID | GEMU_PTE_WRITABLE))
            fail(GEMU_MEMORY_FAULT, "unsupported PTE flags or PFN VA=0x%x value=0x%x", va, pte);
        if (mmuc_) entry = {vpn, pte};
    }
    if (writing && !(pte & GEMU_PTE_WRITABLE)) {
        violation_ = va;
        ctl_ |= GEMU_MMU_WRITE_FAULT;
        if (ctl_ & GEMU_MMU_WRITE_INT) interrupt_ = GEMU_INT_MMU_WRV;
        fail(GEMU_MEMORY_FAULT, "read-only PTE VA=0x%x value=0x%x", va, pte);
    }
    return (uint64_t(pte & pfn_mask) << 12) | (va & 4095);
}

uint32_t Mmu::load(gpuemu_addr base, uint32_t index) {
    const auto va = word_va(base, index);
    return read_pa(translate(va, false), va, "data");
}

void Mmu::check_store(gpuemu_addr base, uint32_t index) {
    translate(word_va(base, index), true);
}

void Mmu::store(gpuemu_addr base, uint32_t index, uint32_t value) {
    const auto va = word_va(base, index);
    const auto pa = translate(va, true);
    if (bus_.write(bus_.user, pa, &value, sizeof value))
        fail(GEMU_MEMORY_FAULT, "DMA write failed VA=0x%x PA=0x%" PRIx64, va, pa);
}

} // namespace gpuemu::v3d
