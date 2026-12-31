/* C11 host for examples/v3d/lanes.bin, using only MMIO and guest DMA. */
#include <gemu/timing.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(expr) do { if (!(expr)) { \
    fprintf(stderr, "line %d: %s (%s)\n", __LINE__, #expr, gemu_last_error()); \
    exit(1); \
} } while (0)

enum { PAGE = 4096, PT = 4 * 1024 * 1024, CORE = GEMU_V3D_CORE0 };
static const uint64_t ram_pa = UINT64_C(0x130000000);
static unsigned char ram[PT + 4 * PAGE];
static unsigned stores, edges;
static int irq_level;

static int dma_read(void *user, uint64_t pa, void *dst, size_t bytes) {
    if (bytes > sizeof ram || pa - ram_pa > sizeof ram - bytes) return -1;
    memcpy(dst, (unsigned char *)user + (pa - ram_pa), bytes);
    return 0;
}

static int dma_write(void *user, uint64_t pa, const void *src, size_t bytes) {
    if (bytes > sizeof ram || pa - ram_pa > sizeof ram - bytes) return -1;
    memcpy((unsigned char *)user + (pa - ram_pa), src, bytes);
    ++stores;
    return 0;
}

static void irq(void *user, gemu_irq line, int level) {
    (void)user;
    CHECK(line == GEMU_IRQ_CORE0 && level != irq_level && stores == 16);
    irq_level = level;
    ++edges;
}

static void put(size_t offset, uint32_t value) {
    memcpy(ram + offset, &value, 4);
}

int main(int argc, char **argv) {
    int timed = argc == 3 && !strcmp(argv[2], "--timing");
    CHECK(argc == 2 || timed);
    FILE *file = fopen(argv[1], "rb");
    CHECK(file && fread(ram + PT, 1, 88, file) == 88 && fgetc(file) == EOF);
    fclose(file);

    /* First 4 MiB of RAM hold the page table. Map VA 0x1000, 0x2000,
       0x3000 to the next three pages for code, uniforms and output. */
    uint32_t pfn = (uint32_t)((ram_pa + PT) >> 12);
    put(4, GEMU_PTE_VALID | pfn);
    put(8, GEMU_PTE_VALID | (pfn + 1));
    put(12, GEMU_PTE_VALID | GEMU_PTE_WRITABLE | (pfn + 2));
    put(PT + PAGE, 0x3000);

    gemu_bus bus = {ram, dma_read, dma_write, irq, NULL};
    gemu_mmio *dev;
    CHECK(gemu_mmio_create(&bus, &dev) == GEMU_OK);
    if (timed) {
        gemu_timing_config config = gemu_timing_default();
        CHECK(gemu_mmio_set_timing(dev, &config) == GEMU_OK);
    }
#define WRITE(reg, value) CHECK(gemu_mmio_write(dev, (reg), 4, (value)) == GEMU_OK)
    uint32_t ctl = GEMU_MMU_ENABLE | GEMU_MMU_PT_INVALID_ENABLE |
        GEMU_MMU_PT_INVALID_ABORT | GEMU_MMU_PT_INVALID_INT |
        GEMU_MMU_WRITE_ABORT | GEMU_MMU_WRITE_INT | GEMU_MMU_CAP_ABORT | GEMU_MMU_CAP_INT;
    WRITE(GEMU_MMU_PT_PA_BASE, (uint32_t)(ram_pa >> 12));
    WRITE(GEMU_MMU_ILLEGAL_ADDR, 0x80000000u | (pfn + 3));
    WRITE(GEMU_MMU_CTL, ctl);
    WRITE(GEMU_MMUC_CONTROL, GEMU_MMUC_ENABLE);
    WRITE(GEMU_MMUC_CONTROL, GEMU_MMUC_ENABLE | GEMU_MMUC_FLUSH);
    WRITE(GEMU_MMU_CTL, ctl | GEMU_MMU_TLB_CLEAR);
    WRITE(CORE + GEMU_INT_MSK_SET, UINT32_MAX);
    WRITE(CORE + GEMU_INT_CLR, UINT32_MAX);
    WRITE(CORE + GEMU_INT_MSK_CLR, GEMU_INT_CSD_DONE);

    const uint32_t cfg[] = {1 << 16, 1 << 16, 1 << 16, 0x110, 1, 0x1005, 0x2000, 0};
    for (unsigned i = 1; i <= 7; ++i)
        WRITE(CORE + GEMU_CSD_QUEUED_CFG0 + 4 * i, cfg[i]);
    WRITE(CORE + GEMU_CSD_QUEUED_CFG0, cfg[0]);

    gemu_mmio_info info;
    CHECK(gemu_mmio_query(dev, &info) == GEMU_OK && info.state == GEMU_MMIO_QUEUED);
    if (timed) {
        uint64_t now = 0, next;
        for (;;) {
            CHECK(gemu_mmio_advance(dev, info.submission, now, 8, &next) == GEMU_OK);
            if (next == UINT64_MAX) break;
            CHECK(!edges && next > now);
            now = next;
        }
        gemu_timing_stats stats;
        CHECK(gemu_mmio_timing(dev, &stats) == GEMU_OK && now == stats.cycles);
        CHECK(stats.stores == 16 && stats.transactions == 1 && stats.dram_read_bytes == 64);
        printf("modeled cycles=%llu\n", (unsigned long long)now);
    } else {
        CHECK(gemu_mmio_step(dev, info.submission, 3) == GEMU_OK && !edges && !stores);
        CHECK(gemu_mmio_step(dev, info.submission, 8) == GEMU_OK);
    }
    CHECK(edges == 1 && irq_level);
    WRITE(CORE + GEMU_INT_CLR, GEMU_INT_CSD_DONE);
    CHECK(edges == 2 && !irq_level);
    for (unsigned i = 0; i < 16; ++i) {
        uint32_t word;
        memcpy(&word, ram + PT + 2 * PAGE + 4 * i, 4);
        CHECK(word == i);
    }
    gemu_mmio_destroy(dev);
    puts("PASS MMIO lanes=16 stores=16 CORE0_IRQ=1,0");
    return 0;
}
