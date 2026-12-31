/* Link only the real raspi5 BSP. The upstream core probes a simulator if
 * BSP discovery fails. Give that probe zero devices on BOTH targets. */
#include "internal.h"
#include <stdlib.h>
#include <string.h>

CUresult kuda_native_init(unsigned flags);
static int absent(void) { return 0; }

const struct kuda_backend *kuda_backend_sim(void) {
    static const struct kuda_backend unavailable = {.probe = absent};
    return &unavailable;
}

CUresult kuInit(unsigned flags) {
    const char *device = getenv("KUDA_DEVICE");
#ifdef __ewokos__
    if (device && strcmp(device, "v3d")) return KUDA_ERROR_INVALID_DEVICE;
#else
    if (!device || strcmp(device, "gemu")) return KUDA_ERROR_INVALID_DEVICE;
#endif
    CUresult rc = kuda_native_init(flags);
    if (rc != KUDA_SUCCESS) return rc;
    int count;
    rc = kuDeviceGetCount(&count);
    if (rc != KUDA_SUCCESS) return rc;
    return count == 1 ? KUDA_SUCCESS : KUDA_ERROR_NO_DEVICE;
}

#ifndef __ewokos__
#include <gemu/device.h>
#include <stdio.h>

const struct kuda_backend *kuda_raspi5_bsp(void);
CUresult gemu_kuda_open(CUcontext ctx);
void gemu_kuda_close(CUcontext ctx);

/* The core also accepts in-process simulation descriptor tables. They do
 * not carry a KVD7 image, so never let these reach the V3D launcher. */
static CUresult reject_descriptor(CUmodule module) {
    (void)module;
    return KUDA_ERROR_NOT_SUPPORTED;
}

static CUresult open_context(CUcontext ctx) {
    CUresult rc = kuda_raspi5_bsp()->ctx_create(ctx);
    if (rc) return rc;
    rc = gemu_kuda_open(ctx);
    if (rc) kuda_raspi5_bsp()->ctx_destroy(ctx);
    return rc;
}

static CUresult close_context(CUcontext ctx) {
    gemu_kuda_close(ctx);
    return kuda_raspi5_bsp()->ctx_destroy(ctx);
}

static int probe(void) {
    /* The BSP's disabled-device log promises a CPU fallback that is absent here. */
    const char *enabled = getenv("V3D_ENABLE");
    if (enabled && !strcmp(enabled, "0")) return 0;
    return kuda_raspi5_bsp()->probe();
}

static CUresult device_name(CUdevice dev, char *name, int len) {
    (void)dev;
    snprintf(name, (size_t)len, "GEMU (V3D 7.1)");
    return KUDA_SUCCESS;
}

static CUresult device_memory(CUdevice dev, size_t *bytes) {
    (void)dev;
    *bytes = gemu_v3d_device()->memory_bytes;
    return KUDA_SUCCESS;
}

static CUresult memory_info(CUcontext ctx, size_t *available, size_t *total) {
    CUresult rc = kuda_raspi5_bsp()->mem_info(ctx, available, total);
    if (rc) return rc;
    size_t used = *total - *available;
    device_memory(ctx->dev, total);
    *available = used < *total ? *total - used : 0;
    return KUDA_SUCCESS;
}

static CUresult allocate(CUcontext ctx, CUdeviceptr *ptr, size_t bytes) {
    size_t available, total;
    CUresult rc = memory_info(ctx, &available, &total);
    if (rc) return rc;
    if (bytes > available) return KUDA_ERROR_OUT_OF_MEMORY;
    return kuda_raspi5_bsp()->mem_alloc(ctx, ptr, bytes);
}

const struct kuda_backend *kuda_backend_bsp(void) {
    static struct kuda_backend backend;
    backend = *kuda_raspi5_bsp();
    backend.name = "gemu";
    backend.probe = probe;
    backend.device_name = device_name;
    backend.module_load = reject_descriptor;
    backend.device_total_mem = device_memory;
    backend.mem_info = memory_info;
    backend.mem_alloc = allocate;
    backend.ctx_create = open_context;
    backend.ctx_destroy = close_context;
    return &backend;
}
#endif
