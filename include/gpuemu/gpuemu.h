#ifndef GPUEMU_GPUEMU_H
#define GPUEMU_GPUEMU_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef uint64_t gpuemu_addr;
typedef struct gpuemu_context gpuemu_context;

typedef enum gpuemu_status {
    GPUEMU_OK = 0,
    GPUEMU_INVALID_ARGUMENT,
    GPUEMU_OUT_OF_MEMORY,
    GPUEMU_MEMORY_FAULT,
    GPUEMU_INVALID_INSTRUCTION,
    GPUEMU_STEP_LIMIT,
    GPUEMU_INTERNAL_ERROR
} gpuemu_status;

typedef struct gpuemu_device {
    const char *name;
    uint32_t simd_width;
    uint64_t memory_bytes;
    uint64_t default_max_steps;
} gpuemu_device;

typedef struct gpuemu_launch {
    const uint64_t *code;  /* GPUEMU-V1, one native uint64_t per instruction */
    size_t code_words;
    uint32_t threads;      /* positive, one workgroup per SIMD vector */
    gpuemu_addr buffers[3];
    uint64_t max_steps;    /* across all groups, zero selects the device default */
} gpuemu_launch;

typedef struct gpuemu_stats {
    uint64_t steps;        /* successfully executed SIMD instructions, including END */
    uint32_t groups;       /* completed workgroups */
} gpuemu_stats;

/* Immutable singleton, valid for the lifetime of the process. */
const gpuemu_device *gpuemu_get_device(void);
gpuemu_status gpuemu_create_context(const gpuemu_device *device, gpuemu_context **out);
void gpuemu_destroy_context(gpuemu_context *ctx);

/* Allocation is zero-filled. Map borrows writable host storage until free/destroy.
 * Free takes the exact base and never deallocates borrowed host storage. */
gpuemu_status gpuemu_alloc(gpuemu_context *ctx, size_t bytes, gpuemu_addr *out);
gpuemu_status gpuemu_map(gpuemu_context *ctx, gpuemu_addr base, void *host, size_t bytes);
gpuemu_status gpuemu_free(gpuemu_context *ctx, gpuemu_addr base);
gpuemu_status gpuemu_upload(gpuemu_context *ctx, gpuemu_addr dst, const void *src, size_t bytes);
gpuemu_status gpuemu_download(gpuemu_context *ctx, void *dst, gpuemu_addr src, size_t bytes);

/* Synchronous. Stats may be NULL. Earlier stores survive a runtime fault. */
gpuemu_status gpuemu_dispatch(gpuemu_context *ctx, const gpuemu_launch *launch,
                              gpuemu_stats *stats);
/* Thread-local, valid until the next status-returning call on this thread. */
const char *gpuemu_last_error(void);

#ifdef __cplusplus
}
#endif
#endif
