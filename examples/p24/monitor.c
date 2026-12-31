/* Link-time instrumentation on the Pi only. Forward the BSP call unchanged. */
#include <g2dclient/g2dclient.h>
#include <stdio.h>

int __real_g2d_get_version(uint32_t *);

int __wrap_g2d_get_version(uint32_t *version) {
    int rc = __real_g2d_get_version(version);
    if (!rc) printf("PI g2d_version=%u\n", *version);
    return rc;
}

int __real_v3d_upload_program(const void *, uint32_t);
int __real_g2d_cl_dispatch(const g2d_cl_dispatch_req_t *);
#ifdef GEMU_BATCH
#include "../p25/monitor.h"
#endif

int __wrap_v3d_upload_program(const void *blob, uint32_t bytes) {
    const uint8_t *data = blob;
    uint32_t hash = 2166136261u;
    for (uint32_t i = 0; i < bytes; ++i) hash = (hash ^ data[i]) * 16777619u;
    int handle = __real_v3d_upload_program(blob, bytes);
    printf("PI CL_PROGRAM handle=%d bytes=%u fnv=%08x\n", handle, bytes, hash);
    return handle;
}

int __wrap_g2d_cl_dispatch(const g2d_cl_dispatch_req_t *req) {
#ifdef GEMU_BATCH
    if (record_request(req)) return G2D_ERR_FAILED;
#endif
    int rc = __real_g2d_cl_dispatch(req);
    printf("PI CL_DISPATCH=%d handle=%d groups=%u,%u,%u local=%u\n", rc,
           req->prog_handle, req->wg_count[0], req->wg_count[1], req->wg_count[2],
           req->wg_size);
#ifdef GEMU_BATCH
    if (time_q6 && !rc) return benchmark(req);
#endif
    return rc;
}
