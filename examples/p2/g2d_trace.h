#ifndef GEMU_G2D_TRACE_H
#define GEMU_G2D_TRACE_H

#include <g2dclient/g2dclient.h>
#include <stdio.h>
#include <string.h>

/* One record per SHM segment, even for aliases. Only logical addresses
 * survive serialization. Data must cover the whole declared segment. */
typedef struct {
    int shm_id;
    const uint32_t *data;
    uint32_t base, bytes, access; /* GPU read = 1, write = 2 */
} trace_bo;

/* Record the synchronous EwokOS CL request at the client boundary. The
 * caller supplies the image used for CL_PROGRAM and the job uniform view.
 * Returns -1 on failure, never retries or falls back. Do not resubmit. */
static int trace_dispatch(FILE *file, const void *image, uint32_t image_bytes,
                          const char *entry, const g2d_cl_dispatch_req_t *r,
                          const uint32_t *params, const trace_bo *bos, uint32_t count) {
    uint32_t ver = 0, bindings[8][2];
    size_t length = strlen(entry);
    if (!file || !image || !image_bytes || !length || length > 127 ||
        !count || count > 8 || !r->num_args || r->num_args > 8 ||
        r->num_uniforms > 64 || (r->num_uniforms && !params) ||
        !r->wg_count[0] || r->wg_count[0] > 65535 ||
        !r->wg_count[1] || r->wg_count[1] > 65535 ||
        !r->wg_count[2] || r->wg_count[2] > 65535 ||
        (uint64_t)r->wg_count[0]*r->wg_count[1]*r->wg_count[2]*(r->wg_size/16) > UINT32_MAX ||
        !r->wg_size || r->wg_size % 16 || r->wg_size > 256 ||
        g2d_get_version(&ver) != G2D_OK || ver != 71) return -1;

    uint32_t header[] = {1, ver, 1, r->wg_count[0], r->wg_count[1], r->wg_count[2],
                         r->wg_size, (uint32_t)length, image_bytes, r->num_uniforms,
                         count, r->num_args};
    uint64_t total = 8 + sizeof(header) + length + image_bytes + 4*r->num_uniforms
                   + 12*count + 8*r->num_args + 8;
    int writable = 0;
    for (unsigned i = 0; i < count; ++i) {
        const trace_bo *b = &bos[i];
        uint64_t end = (uint64_t)b->base + b->bytes;
        if (!b->base || b->base % 4 || !b->bytes || b->bytes % 4 || !b->data ||
            end > (1ull << 32) || !b->access || b->access > 3) return -1;
        for (unsigned j = 0; j < i; ++j) {
            if (b->shm_id == bos[j].shm_id ||
                (bos[j].base < end && (uint64_t)bos[j].base + bos[j].bytes > b->base))
                return -1;
        }
        total += b->bytes;
        if (b->access & 2) {
            writable = 1;
            total += b->bytes;
        }
    }
    if (!writable || total > (64u << 20)) return -1;
    for (unsigned i = 0; i < r->num_args; ++i) {
        const g2d_canvas_t *arg = &r->args[i];
        unsigned j = 0;
        while (j < count && bos[j].shm_id != arg->shm_id) ++j;
        if (j == count || arg->dma != 2 || arg->size != bos[j].bytes ||
            arg->addr >= arg->size || arg->addr % 4 || arg->h != 1 ||
            arg->w != (arg->size - arg->addr)/4) return -1;
        bindings[i][0] = bos[j].base + (uint32_t)arg->addr;
        bindings[i][1] = arg->w * 4;
    }
    if (fwrite("GEMUTRCE", 1, 8, file) != 8 ||
        fwrite(header, 1, sizeof(header), file) != sizeof(header) ||
        fwrite(entry, 1, length, file) != length ||
        fwrite(image, 1, image_bytes, file) != image_bytes ||
        fwrite(params, 4, r->num_uniforms, file) != r->num_uniforms) return -1;
    for (unsigned i = 0; i < count; ++i) {
        const trace_bo *b = &bos[i];
        uint32_t fields[] = {b->base, b->bytes, b->access};
        if (fwrite(fields, 4, 3, file) != 3 ||
            fwrite(b->data, 1, b->bytes, file) != b->bytes) return -1;
    }
    if (fwrite(bindings, 8, r->num_args, file) != r->num_args) return -1;

    int32_t status[2];
    status[0] = g2d_cl_dispatch(r);
    status[1] = g2d_cl_finish();
    printf("CL_DISPATCH=%d CL_FINISH=%d groups=%u local=%u\n",
           status[0], status[1], r->wg_count[0], r->wg_size);
    if (fwrite(status, 4, 2, file) != 2 ||
        status[0] != G2D_OK || status[1] != G2D_OK) return -1;
    for (unsigned i = 0; i < count; ++i) {
        const trace_bo *b = &bos[i];
        if ((b->access & 2) && fwrite(b->data, 1, b->bytes, file) != b->bytes) return -1;
    }
    return 0;
}
#endif
