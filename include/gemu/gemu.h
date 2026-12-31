#ifndef GEMU_GEMU_H
#define GEMU_GEMU_H

#include <gpuemu/gpuemu.h>

/* Both API spellings use the same device, context and launch layouts. */
typedef gpuemu_addr gemu_addr;
typedef gpuemu_context gemu_context;
typedef gpuemu_device gemu_device;
typedef gpuemu_launch gemu_launch;
typedef gpuemu_stats gemu_stats;
typedef gpuemu_status gemu_status;

#define GEMU_OK GPUEMU_OK
#define GEMU_INVALID_ARGUMENT GPUEMU_INVALID_ARGUMENT
#define GEMU_OUT_OF_MEMORY GPUEMU_OUT_OF_MEMORY
#define GEMU_MEMORY_FAULT GPUEMU_MEMORY_FAULT
#define GEMU_INVALID_INSTRUCTION GPUEMU_INVALID_INSTRUCTION
#define GEMU_STEP_LIMIT GPUEMU_STEP_LIMIT
#define GEMU_INTERNAL_ERROR GPUEMU_INTERNAL_ERROR

#ifdef __cplusplus
extern "C" {
#endif

/* The immutable device describes the GPUEMU-V1 instruction set. */
const gemu_device *gemu_get_device(void);
gemu_status gemu_create_context(const gemu_device *device, gemu_context **out);
void gemu_destroy_context(gemu_context *ctx);

/* Map borrows writable storage. Free takes the exact allocation or mapping base. */
gemu_status gemu_alloc(gemu_context *ctx, size_t bytes, gemu_addr *out);
gemu_status gemu_map(gemu_context *ctx, gemu_addr base, void *host, size_t bytes);
gemu_status gemu_free(gemu_context *ctx, gemu_addr base);
gemu_status gemu_upload(gemu_context *ctx, gemu_addr dst, const void *src, size_t bytes);
gemu_status gemu_download(gemu_context *ctx, void *dst, gemu_addr src, size_t bytes);

/* Synchronous. Stats may be NULL. Earlier stores survive a runtime fault. */
gemu_status gemu_dispatch(gemu_context *ctx, const gemu_launch *launch, gemu_stats *stats);
/* Shared with gpuemu_last_error() until the next status-returning call on this thread. */
const char *gemu_last_error(void);

#ifdef __cplusplus
}
#endif
#endif
