#ifndef GEMU_MMIO_H
#define GEMU_MMIO_H

#include <gemu/gemu.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Byte offsets in the EwokOS Pi 5 V3D mapping. No board address or SPI
   number is part of this API. See docs/v3d-p3.md for sources and limits. */
enum {
    GEMU_V3D_WINDOW = 0x40000,
    GEMU_V3D_HUB = 0,
    GEMU_V3D_CORE0 = 0x8000,
    GEMU_V3D_SMS = 0x30800,

    /* HUB-relative */
    GEMU_HUB_AXICFG = 0,
    GEMU_HUB_IDENT0 = 0x08, GEMU_HUB_IDENT1 = 0x0c,
    GEMU_HUB_IDENT2 = 0x10, GEMU_HUB_IDENT3 = 0x14,
    GEMU_MMUC_CONTROL = 0x1000,
    GEMU_MMU_CTL = 0x1200, GEMU_MMU_PT_PA_BASE = 0x1204,
    GEMU_MMU_HIT = 0x1208, GEMU_MMU_MISSES = 0x120c, GEMU_MMU_STALLS = 0x1210,
    GEMU_MMU_VIO_ID = 0x122c, GEMU_MMU_ILLEGAL_ADDR = 0x1230,
    GEMU_MMU_VIO_ADDR = 0x1234, GEMU_MMU_DEBUG_INFO = 0x1238,

    /* CORE0-relative */
    GEMU_CTL_IDENT0 = 0, GEMU_CTL_IDENT1 = 4,
    GEMU_CTL_L2CACTL = 0x20, GEMU_CTL_SLCACTL = 0x24,
    GEMU_CTL_L2TCACTL = 0x30, GEMU_CTL_L2TFLSTA = 0x34, GEMU_CTL_L2TFLEND = 0x38,
    GEMU_CSD_STATUS = 0x900,
    GEMU_CSD_QUEUED_CFG0 = 0x930, GEMU_CSD_CURRENT_CFG0 = 0x958,

    /* Same offsets in HUB and CORE0, independent interrupt banks. */
    GEMU_INT_STS = 0x50, GEMU_INT_CLR = 0x58, GEMU_INT_MSK_STS = 0x5c,
    GEMU_INT_MSK_SET = 0x60, GEMU_INT_MSK_CLR = 0x64,
    GEMU_INT_MMU_CAP = 1 << 3, GEMU_INT_MMU_PTI = 1 << 4,
    GEMU_INT_MMU_WRV = 1 << 5, GEMU_INT_CSD_DONE = 1 << 6,

    GEMU_MMU_ENABLE = 1, GEMU_MMU_TLB_CLEAR = 1 << 2,
    GEMU_MMU_WRITE_INT = 1 << 10, GEMU_MMU_WRITE_ABORT = 1 << 11,
    GEMU_MMU_WRITE_FAULT = 1 << 12,
    GEMU_MMU_PT_INVALID_ENABLE = 1 << 16, GEMU_MMU_PT_INVALID_INT = 1 << 18,
    GEMU_MMU_PT_INVALID_ABORT = 1 << 19, GEMU_MMU_PT_INVALID_FAULT = 1 << 20,
    GEMU_MMU_CAP_INT = 1 << 25, GEMU_MMU_CAP_ABORT = 1 << 26,
    GEMU_MMU_CAP_FAULT = 1 << 27,
    GEMU_MMUC_ENABLE = 1, GEMU_MMUC_FLUSH = 2,
    GEMU_PTE_VALID = 1 << 28, GEMU_PTE_WRITABLE = 1 << 29
};

typedef struct gemu_mmio gemu_mmio;
typedef enum gemu_irq { GEMU_IRQ_HUB, GEMU_IRQ_CORE0 } gemu_irq;

/* Serialize all calls. Callbacks run synchronously, must not reenter the
   device or throw, and must remain valid through destroy. DMA returns 0
   on success, nonzero on failure. Buffers are temporary little-endian bytes. */
typedef struct gemu_bus {
    void *user;
    int (*read)(void *user, uint64_t guest_pa, void *dst, size_t bytes);
    int (*write)(void *user, uint64_t guest_pa, const void *src, size_t bytes);
    void (*irq)(void *user, gemu_irq line, int level);
    void (*error)(void *user, gemu_status status, const char *message); /* optional */
} gemu_bus;

typedef enum gemu_mmio_state {
    GEMU_MMIO_IDLE, GEMU_MMIO_QUEUED, GEMU_MMIO_RUNNING,
    GEMU_MMIO_COMPLETE, GEMU_MMIO_FAULT
} gemu_mmio_state;

typedef struct gemu_mmio_info {
    uint64_t submission; /* host scheduling token, never a register */
    gemu_mmio_state state;
    gemu_status status;
    uint64_t steps;
    uint32_t waves;
    char error[256];
} gemu_mmio_info;

gemu_status gemu_mmio_create(const gemu_bus *bus, gemu_mmio **out);
void gemu_mmio_destroy(gemu_mmio *dev);
gemu_status gemu_mmio_reset(gemu_mmio *dev);

/* Aligned 4-byte operations only. Reads and queries never execute work. */
gemu_status gemu_mmio_read(gemu_mmio *dev, uint64_t offset, unsigned size, uint32_t *out);
gemu_status gemu_mmio_write(gemu_mmio *dev, uint64_t offset, unsigned size, uint32_t value);
gemu_status gemu_mmio_query(const gemu_mmio *dev, gemu_mmio_info *out);
/* Run at most budget SIMD instructions. A stale or retired token does
   nothing. On fault, earlier DMA writes survive and no DONE is posted. */
gemu_status gemu_mmio_step(gemu_mmio *dev, uint64_t submission, uint32_t budget);

#ifdef __cplusplus
}
#endif
#endif
