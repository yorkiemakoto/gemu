/* SPDX-License-Identifier: GPL-2.0-or-later */
/* In-process GEMU compute device for QEMU 11.1.4. */
#include "qemu/osdep.h"
#include "qemu/bswap.h"
#include "qemu/log.h"
#include "qemu/module.h"
#include "qemu/rcu.h"
#include "qemu/timer.h"
#include "hw/core/irq.h"
#include "hw/core/qdev-properties.h"
#include "hw/core/sysbus.h"
#include "migration/vmstate.h"
#include "qapi/error.h"
#include "system/address-spaces.h"
#include "trace.h"
#include <gemu/timing.h>

#define TYPE_GEMU_V3D "gemu-v3d"
OBJECT_DECLARE_SIMPLE_TYPE(GemuV3D, GEMU_V3D)

struct GemuV3D {
    SysBusDevice parent_obj;
    MemoryRegion regs;
    MemoryRegion *ram;
    qemu_irq core, hub;
    QEMUTimer *timer;
    gemu_mmio *device;
    uint64_t token;
    uint64_t stores;
    bool timing;
    uint32_t budget;
    gemu_timing_config cfg;
    int64_t origin_ns, resume_ns;
};

/*
 * The MMU splits GPU pages before issuing aligned little-endian words.
 * Require the entire transaction to translate to the machine's plain RAM.
 * Do not dispatch to any MMIO device (including ourselves), ROM or hole.
 * BQL serializes MMIO, timer, reset and teardown. No host RAM pointers.
 */
static int gemu_dma(GemuV3D *s, uint64_t pa, void *dst, const void *src,
                    size_t bytes)
{
    MemTxAttrs attrs = { .memory = true };
    AddressSpace *as = &address_space_memory;
    hwaddr xlat, len = bytes;
    MemTxResult result;
    RCU_READ_LOCK_GUARD();

    if (bytes != 4 || (pa & 3) ||
        address_space_translate(as, pa, &xlat, &len, src != NULL, attrs)
            != s->ram || len < bytes) {
        return -1;
    }
    if (src) {
        result = address_space_write(as, pa, attrs, src, bytes);
    } else {
        result = address_space_read(as, pa, attrs, dst, bytes);
    }
    if (result != MEMTX_OK) {
        return -1;
    }
    if (src) {
        s->stores++;
    }
    trace_gemu_v3d_dma(s->token, src != NULL, pa, ldl_le_p(src ? src : dst));
    return 0;
}

static int gemu_dma_read(void *opaque, uint64_t pa, void *buf, size_t len)
{
    return gemu_dma(opaque, pa, buf, NULL, len);
}

static int gemu_dma_write(void *opaque, uint64_t pa, const void *buf, size_t len)
{
    return gemu_dma(opaque, pa, NULL, buf, len);
}

static void gemu_interrupt(void *opaque, gemu_irq line, int level)
{
    GemuV3D *s = opaque;
    bool core = line == GEMU_IRQ_CORE0;

    trace_gemu_v3d_irq(s->token, core, level, s->stores);
    qemu_set_irq(core ? s->core : s->hub, level);
}

static void gemu_error(void *opaque, gemu_status status, const char *msg)
{
    qemu_log_mask(LOG_GUEST_ERROR, TYPE_GEMU_V3D ": %s\n", msg);
}

/* Split before multiplying. The remainder product fits in 64 bits. */
static uint64_t gemu_scale(uint64_t value, uint32_t mul, uint32_t div,
                           bool round_up)
{
    uint64_t whole = value / div;
    uint64_t tail = ((value % div) * mul + (round_up ? div - 1 : 0)) / div;

    return whole > (UINT64_MAX - tail) / mul ? UINT64_MAX : whole * mul + tail;
}

static void gemu_schedule(GemuV3D *s, int64_t base, uint64_t delay)
{
    /* A deadline beyond the virtual clock horizon cannot be reached.
     * Never wrap around, round it down or spin at INT64_MAX. */
    if (delay > INT64_MAX - (uint64_t)base) {
        qemu_log_mask(LOG_GUEST_ERROR, TYPE_GEMU_V3D ": timer out of range\n");
        return;
    }
    timer_mod_ns(s->timer, base + delay);
}

static bool gemu_active(const gemu_mmio_info *info)
{
    return info->state == GEMU_MMIO_QUEUED || info->state == GEMU_MMIO_RUNNING;
}

static void gemu_advance(GemuV3D *s, int64_t now)
{
    uint64_t token = s->token;
    uint64_t elapsed = 0, next = UINT64_MAX;
    gemu_mmio_info info;
    gemu_status status;

    if (gemu_mmio_query(s->device, &info) != GEMU_OK ||
        info.submission != token || !gemu_active(&info)) {
        return;
    }
    if (s->timing) {
        uint64_t ns = now - s->origin_ns;

        elapsed = gemu_scale(ns, s->cfg.clock_mhz, 1000, false);
        status = gemu_mmio_advance(s->device, token, elapsed, s->budget, &next);
        trace_gemu_v3d_advance(token, ns, elapsed, next, s->cfg.clock_mhz,
                               s->budget);
    } else {
        status = gemu_mmio_step(s->device, token, 128);
    }
    if (gemu_mmio_query(s->device, &info) != GEMU_OK ||
        info.submission != token) {
        return;
    }
    if (status == GEMU_OK && gemu_active(&info)) {
        if (!s->timing) {
            /* Functional mode yields periodically as in P3. */
            gemu_schedule(s, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL), 10000);
        } else if (next != UINT64_MAX) {
            if (next <= elapsed) {
                /* Slice exhausted. Requeue behind peers at this instant,
                 * keeping the sample even if the callback itself is late. */
                s->resume_ns = now;
                timer_mod_ns(s->timer, now);
            } else {
                gemu_schedule(s, s->origin_ns,
                              gemu_scale(next, 1000, s->cfg.clock_mhz, true));
            }
        }
    } else {
        if (s->timing && info.state == GEMU_MMIO_COMPLETE) {
            gemu_timing_stats stats;

            if (gemu_mmio_timing(s->device, &stats) == GEMU_OK) {
                uint64_t ns = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) - s->origin_ns;

                trace_gemu_v3d_timing(token, stats.cycles, ns,
                                      stats.stall_memory, stats.stall_pipeline,
                                      stats.dram_busy_cycles, stats.l1.misses);
            }
        }
        trace_gemu_v3d_retire(token, status, info.steps, info.waves, s->stores);
    }
}

static void gemu_tick(void *opaque)
{
    GemuV3D *s = opaque;
    int64_t now = s->resume_ns;

    s->resume_ns = -1;
    gemu_advance(s, now >= 0 ? now : qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL));
}

static MemTxResult gemu_read(void *opaque, hwaddr addr, uint64_t *value,
                             unsigned size, MemTxAttrs attrs)
{
    GemuV3D *s = opaque;
    uint32_t data = 0;
    gemu_status status = gemu_mmio_read(s->device, addr, size, &data);

    trace_gemu_v3d_mmio(false, addr, data, status);
    *value = data;
    return status == GEMU_OK ? MEMTX_OK : MEMTX_ERROR;
}

static void gemu_cancel(GemuV3D *s)
{
    timer_del(s->timer);
    s->resume_ns = -1;
    s->token = 0;
    s->stores = 0;
}

static MemTxResult gemu_write(void *opaque, hwaddr addr, uint64_t data,
                              unsigned size, MemTxAttrs attrs)
{
    GemuV3D *s = opaque;
    gemu_status status = gemu_mmio_write(s->device, addr, size, data);

    trace_gemu_v3d_mmio(true, addr, data, status);
    if (status != GEMU_OK) {
        return MEMTX_ERROR;
    }
    if (addr == GEMU_V3D_SMS) {
        /* The core has already reset itself on this accepted write. */
        gemu_cancel(s);
    } else if (addr == GEMU_V3D_CORE0 + GEMU_CSD_QUEUED_CFG0) {
        gemu_mmio_info info;

        s->origin_ns = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
        if (gemu_mmio_query(s->device, &info) != GEMU_OK ||
            info.state != GEMU_MMIO_QUEUED) {
            return MEMTX_ERROR;
        }
        s->token = info.submission;
        s->stores = 0;
        s->resume_ns = -1;
        trace_gemu_v3d_submit(s->token);
        if (s->timing) {
            gemu_advance(s, s->origin_ns);
        } else {
            gemu_schedule(s, s->origin_ns, 10000);
        }
    }
    return MEMTX_OK;
}

/* Keep an 8-byte AddressSpace write intact until the validity check.
 * A valid.max of 4 would split it into two potentially live registers. */
static bool gemu_accepts(void *opaque, hwaddr addr, unsigned size,
                         bool is_write, MemTxAttrs attrs)
{
    return size == 4 && !(addr & 3);
}

static const MemoryRegionOps gemu_ops = {
    .endianness = DEVICE_LITTLE_ENDIAN,
    .read_with_attrs = gemu_read,
    .write_with_attrs = gemu_write,
    .valid = {
        .min_access_size = 4,
        .max_access_size = 8,
        .unaligned = true,
        .accepts = gemu_accepts,
    },
    .impl = { .min_access_size = 4, .max_access_size = 4, .unaligned = true },
};

static void gemu_realize(DeviceState *dev, Error **errp)
{
    GemuV3D *s = GEMU_V3D(dev);
    const gemu_bus bus = {
        .user = s,
        .read = gemu_dma_read,
        .write = gemu_dma_write,
        .irq = gemu_interrupt,
        .error = gemu_error,
    };

    if (!s->ram || !memory_region_is_ram(s->ram) ||
        memory_region_is_ram_device(s->ram) || memory_region_is_rom(s->ram)) {
        error_setg(errp, TYPE_GEMU_V3D " requires a writable RAM link");
        return;
    }
    if (s->timing && !s->budget) {
        error_setg(errp, TYPE_GEMU_V3D ": budget must be positive");
        return;
    }
    if (gemu_mmio_create(&bus, &s->device) != GEMU_OK) {
        error_setg(errp, TYPE_GEMU_V3D ": %s", gemu_last_error());
        return;
    }
    if (s->timing && gemu_mmio_set_timing(s->device, &s->cfg) != GEMU_OK) {
        error_setg(errp, TYPE_GEMU_V3D ": %s", gemu_last_error());
        gemu_mmio_destroy(s->device);
        s->device = NULL;
        return;
    }
    s->timer = timer_new_ns(QEMU_CLOCK_VIRTUAL, gemu_tick, s);
}

static void gemu_reset_hold(Object *obj, ResetType type)
{
    GemuV3D *s = GEMU_V3D(obj);

    gemu_cancel(s);
    gemu_mmio_reset(s->device);
}

static void gemu_unrealize(DeviceState *dev)
{
    GemuV3D *s = GEMU_V3D(dev);

    timer_free(s->timer); /* Includes timer_del before release. */
    s->timer = NULL;
    gemu_mmio_destroy(s->device);
    s->device = NULL;
}

static void gemu_init(Object *obj)
{
    GemuV3D *s = GEMU_V3D(obj);
    SysBusDevice *bus = SYS_BUS_DEVICE(obj);

    s->cfg = gemu_timing_default();
    memory_region_init_io(&s->regs, obj, &gemu_ops, s, TYPE_GEMU_V3D,
                          GEMU_V3D_WINDOW);
    sysbus_init_mmio(bus, &s->regs);
    sysbus_init_irq(bus, &s->core);
    sysbus_init_irq(bus, &s->hub);
}

static const VMStateDescription gemu_vmstate = {
    .name = TYPE_GEMU_V3D,
    .unmigratable = true,
};

static const Property gemu_properties[] = {
    DEFINE_PROP_LINK("ram", GemuV3D, ram, TYPE_MEMORY_REGION, MemoryRegion *),
    DEFINE_PROP_BOOL("timing", GemuV3D, timing, false),
    DEFINE_PROP_UINT32("budget", GemuV3D, budget, 128),
    /* Preserve defaults and validation from the linked GEMU core. */
    DEFINE_PROP_UNSIGNED_NODEFAULT("clock-mhz", GemuV3D, cfg.clock_mhz,
                                  qdev_prop_uint32, uint32_t),
    DEFINE_PROP_UNSIGNED_NODEFAULT("dram-bytes-per-cycle", GemuV3D,
                                  cfg.dram_bytes_per_cycle, qdev_prop_uint32,
                                  uint32_t),
    DEFINE_PROP_UNSIGNED_NODEFAULT("mul-interval", GemuV3D, cfg.mul_interval,
                                  qdev_prop_uint32, uint32_t),
    DEFINE_PROP_UNSIGNED_NODEFAULT("keep-cache", GemuV3D, cfg.keep_cache,
                                  qdev_prop_uint32, uint32_t),
};

static void gemu_class_init(ObjectClass *oc, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(oc);

    dc->user_creatable = false;
    dc->realize = gemu_realize;
    dc->unrealize = gemu_unrealize;
    dc->vmsd = &gemu_vmstate;
    RESETTABLE_CLASS(oc)->phases.hold = gemu_reset_hold;
    device_class_set_props(dc, gemu_properties);
}

static const TypeInfo gemu_types[] = {
    {
        .name = TYPE_GEMU_V3D,
        .parent = TYPE_SYS_BUS_DEVICE,
        .instance_size = sizeof(GemuV3D),
        .instance_init = gemu_init,
        .class_init = gemu_class_init,
    },
};

DEFINE_TYPES(gemu_types)
