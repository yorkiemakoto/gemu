#pragma once

#include <gpuemu/gpuemu.h>
#include <map>
#include <memory>

namespace gpuemu {

// The QPU can issue words through host mappings or a guest page table.
class WordMemory {
public:
    virtual ~WordMemory() = default;
    virtual uint32_t load(gpuemu_addr base, uint32_t index) = 0;
    virtual void check_store(gpuemu_addr base, uint32_t index) = 0;
    virtual void store(gpuemu_addr base, uint32_t index, uint32_t value) = 0;
};

class AddressSpace final : public WordMemory {
public:
    explicit AddressSpace(uint64_t capacity) : capacity_(capacity) {}

    gpuemu_addr allocate(size_t bytes);
    void map(gpuemu_addr base, void *host, size_t bytes, unsigned access = 3);
    void release(gpuemu_addr base);
    void upload(gpuemu_addr dst, const void *src, size_t bytes);
    void download(void *dst, gpuemu_addr src, size_t bytes);
    uint32_t load(gpuemu_addr base, uint32_t index) override;
    void check_store(gpuemu_addr base, uint32_t index) override;
    void store(gpuemu_addr base, uint32_t index, uint32_t value) override;

private:
    struct Region {
        size_t size;
        std::unique_ptr<unsigned char[]> owned;
        unsigned char *data;
        unsigned access = 3; // read=1, write=2, execute=4
    };
    void check_size(size_t bytes) const;
    unsigned char *resolve(gpuemu_addr base, uint64_t offset, size_t bytes, unsigned access);
    unsigned char *word(gpuemu_addr base, uint32_t index, unsigned access);

    std::map<gpuemu_addr, Region> regions_;
    uint64_t capacity_;
    uint64_t used_ = 0;
};

} // namespace gpuemu
