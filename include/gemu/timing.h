#ifndef GEMU_TIMING_H
#define GEMU_TIMING_H

#include <gemu/mmio.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Experimental V3D 7.1 model, not calibrated hardware constants.
   Times are integer GPU cycles. See docs/v3d-p4.md for units and bounds. */
typedef struct gemu_timing_config {
    uint32_t clock_mhz, keep_cache;
    uint32_t line_bytes, l1_sets, l1_ways, l2_sets, l2_ways;
    uint32_t l1_latency, l2_latency, dram_latency;
    uint32_t dram_bytes_per_cycle, dram_outstanding;
    uint32_t add_latency, mul_latency, sfu_latency;
    uint32_t add_interval, mul_interval, sfu_interval;
    uint32_t shared_latency, atomic_latency, barrier_latency;
} gemu_timing_config;

typedef struct gemu_cache_stats {
    uint64_t hits, misses, merged, evictions, writebacks;
} gemu_cache_stats;

typedef struct gemu_timing_stats {
    /* Disjoint components sum to cycles for completed jobs. */
    uint64_t cycles, issue_cycles, stall_dependency, stall_pipeline;
    uint64_t stall_memory, stall_barrier, stall_drain;
    /* Diagnostics below overlap the cycle breakdown. */
    uint64_t dual_issues, overlap_issues, barriers;
    uint64_t loads, stores, atomics, shared_words, packets, transactions;
    gemu_cache_stats l1, l2;
    uint64_t l2_read_bytes, l2_write_bytes, dram_read_bytes, dram_write_bytes;
    uint64_t dram_busy_cycles, dram_queue_cycles, dram_peak;
} gemu_timing_stats;

gemu_timing_config gemu_timing_default(void);
gemu_status gemu_timing_validate(const gemu_timing_config *config);

/* Copy settings on an idle device. NULL disables timing. Reset keeps settings
   but discards all cache state and pending events. Do not mix step and advance. */
gemu_status gemu_mmio_set_timing(gemu_mmio *dev, const gemu_timing_config *config);
/* Both cycle arguments are absolute from acceptance of this CFG0. Supply
   nondecreasing elapsed cycles and a positive instruction budget. UINT64_MAX
   means no next event (also on stale tokens). If next <= elapsed, resume at
   the same virtual time. Results are independent of the host slice size. */
gemu_status gemu_mmio_advance(gemu_mmio *dev, uint64_t submission,
                              uint64_t elapsed_cycles, uint32_t budget, uint64_t *next_cycle);
/* Current / most recent job. Only COMPLETE has final counters. */
gemu_status gemu_mmio_timing(const gemu_mmio *dev, gemu_timing_stats *out);

#ifdef __cplusplus
}
#endif
#endif
