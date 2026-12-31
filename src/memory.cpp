#include "memory.hpp"
#include "error.hpp"

#include <bit>
#include <cinttypes>
#include <cstring>
#include <iterator>
#include <utility>

namespace gpuemu {

static_assert(std::endian::native == std::endian::little, "P0 requires a little-endian host");

void AddressSpace::check_size(size_t bytes) const {
    if (!bytes)
        fail(GPUEMU_INVALID_ARGUMENT, "zero-length mapping");
    if (bytes > capacity_ - used_)
        fail(GPUEMU_OUT_OF_MEMORY, "device memory budget exceeded (%zu bytes requested)", bytes);
}

gpuemu_addr AddressSpace::allocate(size_t bytes) {
    check_size(bytes);
    // First fit above 4 GiB. A user mapping can extend to the last byte of VA space.
    constexpr uint64_t align = 256;
    gpuemu_addr base = UINT64_C(1) << 32;
    for (const auto &[start, region] : regions_) {
        if (start >= base && start - base >= bytes)
            break;
        const auto last = start + (region.size - 1);
        if (last < base)
            continue;
        if (last > UINT64_MAX - align)
            fail(GPUEMU_OUT_OF_MEMORY, "virtual address space exhausted");
        base = (last + align) & ~(align - 1);
    }
    if (bytes - 1 > UINT64_MAX - base)
        fail(GPUEMU_OUT_OF_MEMORY, "virtual address space exhausted");

    auto storage = std::make_unique<unsigned char[]>(bytes);
    auto *data = storage.get();
    regions_.emplace(base, Region{bytes, std::move(storage), data});
    used_ += bytes;
    return base;
}

void AddressSpace::map(gpuemu_addr base, void *host, size_t bytes, unsigned access) {
    if (!base || !host || !bytes || bytes - 1 > UINT64_MAX - base)
        fail(GPUEMU_INVALID_ARGUMENT, "invalid mapping base=0x%" PRIx64 " bytes=%zu", base, bytes);
    check_size(bytes);
    const auto next = regions_.lower_bound(base);
    if (next != regions_.end() && next->first - base < bytes)
        fail(GPUEMU_INVALID_ARGUMENT, "mapping overlaps next region");
    if (next != regions_.begin()) {
        const auto &prev = *std::prev(next);
        if (base - prev.first < prev.second.size)
            fail(GPUEMU_INVALID_ARGUMENT, "mapping overlaps preceding region");
    }
    regions_.emplace_hint(next, base, Region{bytes, {}, static_cast<unsigned char *>(host), access});
    used_ += bytes;
}

void AddressSpace::release(gpuemu_addr base) {
    const auto it = regions_.find(base);
    if (it == regions_.end())
        fail(GPUEMU_MEMORY_FAULT, "no mapping at base=0x%" PRIx64, base);
    used_ -= it->second.size;
    regions_.erase(it);
}

unsigned char *AddressSpace::resolve(gpuemu_addr base, uint64_t offset, size_t bytes, unsigned access) {
    if (!bytes)
        fail(GPUEMU_INVALID_ARGUMENT, "zero-length transfer");
    if (offset > UINT64_MAX - base || bytes - 1 > UINT64_MAX - (base + offset))
        fail(GPUEMU_MEMORY_FAULT, "address overflow base=0x%" PRIx64 " offset=%" PRIu64
             " bytes=%zu", base, offset, bytes);

    // Resolve from the original binding: a large index cannot jump to another region.
    auto it = regions_.upper_bound(base);
    if (it != regions_.begin()) {
        const auto &[start, region] = *--it;
        const auto pos = base + offset - start;
        if (pos < region.size && bytes <= region.size - pos) {
            if (!(region.access & access))
                fail(GPUEMU_MEMORY_FAULT, "%s denied address=0x%" PRIx64,
                     access == 1 ? "read" : "write", base + offset);
            return region.data + pos;
        }
    }
    fail(GPUEMU_MEMORY_FAULT, "out of bounds address=0x%" PRIx64 " bytes=%zu base=0x%" PRIx64,
         base + offset, bytes, base);
}

void AddressSpace::upload(gpuemu_addr dst, const void *src, size_t bytes) {
    if (!src)
        fail(GPUEMU_INVALID_ARGUMENT, "null upload source");
    std::memmove(resolve(dst, 0, bytes, 2), src, bytes);
}

void AddressSpace::download(void *dst, gpuemu_addr src, size_t bytes) {
    if (!dst)
        fail(GPUEMU_INVALID_ARGUMENT, "null download destination");
    std::memmove(dst, resolve(src, 0, bytes, 1), bytes);
}

unsigned char *AddressSpace::word(gpuemu_addr base, uint32_t index, unsigned access) {
    if (base % 4)
        fail(GPUEMU_MEMORY_FAULT, "unaligned word base=0x%" PRIx64, base);
    return resolve(base, uint64_t{index} * 4, 4, access);
}

uint32_t AddressSpace::load(gpuemu_addr base, uint32_t index) {
    uint32_t value;
    std::memcpy(&value, word(base, index, 1), sizeof value);
    return value;
}

void AddressSpace::check_store(gpuemu_addr base, uint32_t index) {
    (void)word(base, index, 2);
}

void AddressSpace::store(gpuemu_addr base, uint32_t index, uint32_t value) {
    std::memcpy(word(base, index, 2), &value, sizeof value);
}

} // namespace gpuemu
