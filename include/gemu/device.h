#ifndef GEMU_DEVICE_H
#define GEMU_DEVICE_H

#include <gemu/gemu.h>

#ifdef __cplusplus
extern "C" {
#endif

/* One ordered queue per context. Serialize calls on a given context. */
typedef struct gemu_v3d_context gemu_v3d_context;
typedef uint64_t gemu_bo;
typedef uint64_t gemu_fence;
enum { GEMU_READ = 1, GEMU_WRITE = 2, GEMU_EXEC = 4 };
typedef enum gemu_fence_state {
    GEMU_PENDING, GEMU_COMPLETE, GEMU_FAILED
} gemu_fence_state;

typedef struct gemu_fence_info {
    gemu_fence_state state;
    gemu_status status; /* meaningful once signaled */
    uint64_t steps;
    uint32_t waves;
    char error[256];
} gemu_fence_info;

typedef enum gemu_event_kind {
    GEMU_INSTRUCTION, GEMU_LOAD, GEMU_STORE,
    GEMU_ATOMIC_OLD, GEMU_BARRIER_WAIT, GEMU_BARRIER_RELEASE, GEMU_TMU_WAIT
} gemu_event_kind;

typedef struct gemu_event {
    gemu_event_kind kind;
    uint32_t pc, group, wave, lane; /* lane = UINT32_MAX for wave events */
    uint64_t instruction;
    uint32_t address, value;       /* VA and word for memory, value = round for barriers */
    /* INSTRUCTION value: pre-issue ADD / MUL lane masks in low / high 16 bits.
       NOP slots and branches have zero masks. */
} gemu_event;

/* Called synchronously during wait. Do not reenter the context. */
typedef void (*gemu_observer)(void *user, const gemu_event *event);

typedef struct gemu_csd {
    uint32_t cfg[8]; /* V3D 7.1 QUEUED_CFG0..7 */
    /* GEMU metadata below, not hardware fields. */
    uint32_t code_bytes, uniform_bytes;
    uint64_t max_steps; /* zero selects device default */
    gemu_observer observe;
    void *user; /* must remain valid through wait */
} gemu_csd;

const gemu_device *gemu_v3d_device(void);
gemu_status gemu_v3d_create(const gemu_device *device, gemu_v3d_context **out);
void gemu_v3d_destroy(gemu_v3d_context *ctx); /* cancels pending work */

/* Explicit nonzero 32-bit GPU VA. Permissions govern GPU access.
   Mapping grants exclusive host access until unmap. */
gemu_status gemu_bo_alloc(gemu_v3d_context *ctx, uint32_t base, size_t bytes,
                          unsigned permissions, gemu_bo *out);
gemu_status gemu_bo_map(gemu_v3d_context *ctx, gemu_bo bo, void **out);
gemu_status gemu_bo_unmap(gemu_v3d_context *ctx, gemu_bo bo);
gemu_status gemu_bo_free(gemu_v3d_context *ctx, gemu_bo bo);

/* Submission pins the current mappings. Query never executes work.
   Wait drains FIFO through the specified fence and returns its own status. */
gemu_status gemu_submit_csd(gemu_v3d_context *ctx, const gemu_csd *job, gemu_fence *out);
/* Optional host execution settings, copied at submission. Zero selects the
   default schedule with no group-private mapping. Not hardware CSD fields. */
typedef struct gemu_csd_options {
    uint32_t shared_base, shared_bytes;
    uint32_t reverse; /* 1 = alternate group/wave order and issue quantum */
} gemu_csd_options;
gemu_status gemu_submit_csd_ex(gemu_v3d_context *ctx, const gemu_csd *job,
                               const gemu_csd_options *options, gemu_fence *out);
gemu_status gemu_fence_query(gemu_v3d_context *ctx, gemu_fence fence, gemu_fence_info *out);
gemu_status gemu_fence_wait(gemu_v3d_context *ctx, gemu_fence fence);
gemu_status gemu_fence_free(gemu_v3d_context *ctx, gemu_fence fence);

#ifdef __cplusplus
}
#endif
#endif
