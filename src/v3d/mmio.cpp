#include <gemu/mmio.h>
#include "execute.hpp"
#include "mmu.hpp"
#include "timing.hpp"
#include "../call.hpp"

#include <cinttypes>
#include <stdexcept>

namespace {
using namespace gpuemu;

struct Interrupts {
    uint32_t status = 0, mask = UINT32_MAX;
    bool asserted = false;

    void update(const gemu_bus &bus, gemu_irq line) {
        const bool level = (status & ~mask) != 0;
        if (level != asserted) {
            asserted = level;
            bus.irq(bus.user, line, level);
        }
    }

    void clear(const gemu_bus &bus, gemu_irq line) {
        status = 0;
        mask = UINT32_MAX;
        update(bus, line);
    }

    bool write(uint32_t offset, uint32_t value, const gemu_bus &bus, gemu_irq line) {
        switch (offset) {
        case GEMU_INT_CLR: status &= ~value; break;
        case GEMU_INT_MSK_SET: mask |= value; break;
        case GEMU_INT_MSK_CLR: mask &= ~value; break;
        default: return false;
        }
        update(bus, line);
        return true;
    }
};

using Config = std::array<uint32_t, 8>;
constexpr uint32_t core = GEMU_V3D_CORE0;
constexpr uint32_t queued = core + GEMU_CSD_QUEUED_CFG0;
constexpr uint32_t current = core + GEMU_CSD_CURRENT_CFG0;

uint32_t check_access(uint64_t offset, unsigned size) {
    if (size != 4 || offset % 4 || offset >= GEMU_V3D_WINDOW)
        fail(GEMU_INVALID_ARGUMENT, "invalid MMIO offset=0x%" PRIx64 " width=%u", offset, size);
    return uint32_t(offset);
}
} // namespace

struct gemu_mmio {
    explicit gemu_mmio(const gemu_bus &callbacks) : bus(callbacks), mmu(bus) {}

    gemu_bus bus;
    v3d::Mmu mmu;
    Interrupts hub_irq, core_irq;
    uint32_t axi = 0, l2 = 0, l2t = 0, first = 0, last = 0;
    Config staging{}, snapshot{};
    uint32_t completed = 0;
    uint64_t serial = 0;
    bool entered = false;
    gemu_mmio_info info{};
    v3d::Result result;
    std::unique_ptr<v3d::CsdRunner> runner;
    std::unique_ptr<v3d::Timeline> model;

    bool busy() const {
        return info.state == GEMU_MMIO_QUEUED || info.state == GEMU_MMIO_RUNNING;
    }

    void reset() {
        runner.reset(); // discard pending stores without DMA
        if (model) model->reset();
        result = {};
        info = {};
        staging = snapshot = {};
        completed = axi = l2 = l2t = first = last = 0;
        mmu = v3d::Mmu(bus);
        core_irq.clear(bus, GEMU_IRQ_CORE0);
        hub_irq.clear(bus, GEMU_IRQ_HUB);
        // serial survives reset, including a reset from the SMS register.
    }

    uint32_t read(uint32_t offset) const {
        if (offset >= queued && offset < queued + 32) return staging[(offset - queued) / 4];
        if (offset >= current && offset < current + 32) return snapshot[(offset - current) / 4];
        if (offset >= GEMU_MMUC_CONTROL && offset <= GEMU_MMU_DEBUG_INFO) return mmu.read(offset);
        switch (offset) {
        // Only identified fields are populated. See the evidence table.
        case GEMU_HUB_AXICFG: return axi;
        case GEMU_HUB_IDENT0: return 0x42554856;
        case GEMU_HUB_IDENT1: return (1u << 19) | (1u << 8) | (1u << 4) | 7;
        case GEMU_HUB_IDENT2: return 1u << 8;
        case GEMU_HUB_IDENT3: return (10u << 8) | 16;
        case core + GEMU_CTL_IDENT0: return 7u << 24;
        case core + GEMU_CTL_IDENT1: return (1u << 12) | (4u << 8) | (3u << 4) | 1;
        case GEMU_INT_STS: return hub_irq.status;
        case GEMU_INT_MSK_STS: return hub_irq.mask;
        case core + GEMU_INT_STS: return core_irq.status;
        case core + GEMU_INT_MSK_STS: return core_irq.mask;
        case core + GEMU_CTL_L2CACTL: return l2;
        case core + GEMU_CTL_SLCACTL: return 0;
        case core + GEMU_CTL_L2TCACTL: return l2t;
        case core + GEMU_CTL_L2TFLSTA: return first;
        case core + GEMU_CTL_L2TFLEND: return last;
        case core + GEMU_CSD_STATUS:
            return (completed << 4) | (info.state == GEMU_MMIO_QUEUED ? 1u :
                                       info.state == GEMU_MMIO_RUNNING ? 6u : 0u);
        case GEMU_V3D_SMS: case GEMU_V3D_SMS + 0x400: return 0; // idle
        default: fail(GEMU_INVALID_ARGUMENT, "unsupported MMIO read +0x%x", offset);
        }
    }

    void write(uint32_t offset, uint32_t value) {
        if (offset >= queued && offset < queued + 32) {
            if (offset == queued && busy())
                fail(GEMU_INVALID_ARGUMENT, "CSD CFG0 while busy");
            staging[(offset - queued) / 4] = value;
            if (offset == queued) {
                snapshot = staging;
                result = {};
                info = {};
                info.state = GEMU_MMIO_QUEUED;
                info.submission = ++serial;
                if (model) {
                    model->begin();
                    model->elapsed = 0;
                }
            }
            return;
        }
        if (offset >= GEMU_MMUC_CONTROL && offset <= GEMU_MMU_DEBUG_INFO) {
            if (busy()) fail(GEMU_INVALID_ARGUMENT, "MMU reconfiguration while busy");
            mmu.write(offset, value);
            if (model && offset == GEMU_MMU_PT_PA_BASE) model->invalidate();
            return;
        }
        if (offset < core && hub_irq.write(offset, value, bus, GEMU_IRQ_HUB)) return;
        if (offset >= core && core_irq.write(offset - core, value, bus, GEMU_IRQ_CORE0)) return;
        switch (offset) {
        case GEMU_HUB_AXICFG:
            if (value > 15) break;
            axi = value;
            return;
        case core + GEMU_CTL_L2CACTL:
            if (value & ~7u || (value & 3) == 3) break;
            if (model && !busy() && (value & 4)) model->invalidate();
            if (value & 3) l2 = value & 1;
            return;
        case core + GEMU_CTL_SLCACTL:
            if (value & ~0x0f0f0f0fu) break;
            return;
        case core + GEMU_CTL_L2TFLSTA: first = value; return;
        case core + GEMU_CTL_L2TFLEND: last = value; return;
        case core + GEMU_CTL_L2TCACTL:
            // Coherent DMA. Only TMUWCF and the driver's FLUSH/CLEAN modes.
            if (value != 0x100 && value != 1 && value != 5) break;
            if (model && !busy() && (value & 1)) model->invalidate();
            l2t = value & 6;
            return;
        case GEMU_V3D_SMS + 0x400:
            if (value != 1u << 29) break;
            return;
        case GEMU_V3D_SMS:
            if (value != 4) break;
            reset();
            return;
        }
        fail(GEMU_INVALID_ARGUMENT, "unsupported MMIO write +0x%x value=0x%x", offset, value);
    }

    void advance(uint32_t budget) {
        bool finished = false;
        auto status = call([&] {
            mmu.check_mode();
            try {
                if (!runner) {
                    runner = v3d::start_csd(snapshot.data(), mmu,
                                             gemu_v3d_device()->default_max_steps, result, model.get());
                    info.state = GEMU_MMIO_RUNNING;
                }
                finished = runner->advance(budget);
            } catch (const std::runtime_error &e) {
                fail(GEMU_INVALID_INSTRUCTION, "%s", e.what());
            }
        });
        info.steps = result.steps;
        info.waves = result.waves;
        if (status != GEMU_OK) {
            runner.reset();
            if (model) model->reset();
            info.state = GEMU_MMIO_FAULT;
            info.status = status;
            std::snprintf(info.error, sizeof info.error, "%s", last_error);
            hub_irq.status |= mmu.take_interrupt();
            hub_irq.update(bus, GEMU_IRQ_HUB);
            fail(status, "%s", info.error);
        }
        if (finished) {
            runner.reset();
            snapshot[4] = 0;
            info.state = GEMU_MMIO_COMPLETE;
            completed = (completed + 1) & 255;
            core_irq.status |= GEMU_INT_CSD_DONE;
            core_irq.update(bus, GEMU_IRQ_CORE0);
        }
    }
};

namespace {
template<class F>
gemu_status access_device(gemu_mmio *dev, F action) {
    if (!dev || dev->entered)
        return call([] { fail(GEMU_INVALID_ARGUMENT, "null or reentered MMIO device"); });
    dev->entered = true;
    const auto status = call(action);
    if (status != GEMU_OK && dev->bus.error)
        dev->bus.error(dev->bus.user, status, last_error);
    dev->entered = false;
    return status;
}
} // namespace

extern "C" {
gemu_status gemu_mmio_create(const gemu_bus *bus, gemu_mmio **out) {
    return call([&] {
        if (!bus || !out || !bus->read || !bus->write || !bus->irq)
            fail(GEMU_INVALID_ARGUMENT, "missing MMIO callback or output");
        *out = new gemu_mmio(*bus);
    });
}

void gemu_mmio_destroy(gemu_mmio *dev) {
    if (!dev || dev->entered) return;
    dev->entered = true;
    dev->reset();
    delete dev;
}

gemu_status gemu_mmio_reset(gemu_mmio *dev) {
    return access_device(dev, [&] { dev->reset(); });
}

gemu_status gemu_mmio_read(gemu_mmio *dev, uint64_t offset, unsigned size, uint32_t *out) {
    return access_device(dev, [&] {
        if (!out) fail(GEMU_INVALID_ARGUMENT, "null MMIO read output");
        *out = dev->read(check_access(offset, size));
    });
}

gemu_status gemu_mmio_write(gemu_mmio *dev, uint64_t offset, unsigned size, uint32_t value) {
    return access_device(dev, [&] { dev->write(check_access(offset, size), value); });
}

gemu_status gemu_mmio_query(const gemu_mmio *dev, gemu_mmio_info *out) {
    return call([&] {
        if (!dev || !out || dev->entered) fail(GEMU_INVALID_ARGUMENT, "invalid MMIO query");
        *out = dev->info;
    });
}

gemu_status gemu_mmio_step(gemu_mmio *dev, uint64_t submission, uint32_t budget) {
    return access_device(dev, [&] {
        if (!budget) fail(GEMU_INVALID_ARGUMENT, "zero MMIO step budget");
        if (dev->model) fail(GEMU_INVALID_ARGUMENT, "timed device requires gemu_mmio_advance");
        if (dev->busy() && submission == dev->info.submission) dev->advance(budget);
    });
}

gemu_status gemu_mmio_set_timing(gemu_mmio *dev, const gemu_timing_config *config) {
    return access_device(dev, [&] {
        if (dev->busy()) fail(GEMU_INVALID_ARGUMENT, "timing change while busy");
        if (!config) { dev->model.reset(); return; }
        if (gemu_timing_validate(config) != GEMU_OK)
            fail(GEMU_INVALID_ARGUMENT, "%s", last_error);
        dev->model = std::make_unique<v3d::Timeline>(*config);
    });
}

gemu_status gemu_mmio_timing(const gemu_mmio *dev, gemu_timing_stats *out) {
    return call([&] {
        if (!dev || dev->entered || !out || !dev->model)
            fail(GEMU_INVALID_ARGUMENT, "invalid timing query or timing disabled");
        *out = dev->model->stats;
    });
}

gemu_status gemu_mmio_advance(gemu_mmio *dev, uint64_t submission, uint64_t elapsed,
                              uint32_t budget, uint64_t *next_cycle) {
    if (next_cycle) *next_cycle = UINT64_MAX;
    return access_device(dev, [&] {
        if (!next_cycle || !budget || !dev->model)
            fail(GEMU_INVALID_ARGUMENT, "invalid advance or timing disabled");
        if (!dev->busy() || submission != dev->info.submission) return;
        auto &model = *dev->model;
        if (elapsed < model.elapsed) fail(GEMU_INVALID_ARGUMENT, "virtual time moved backwards");
        model.elapsed = elapsed;
        if (model.due()) dev->advance(budget);
        if (dev->busy()) *next_cycle = model.stats.cycles;
    });
}
} // extern "C"
