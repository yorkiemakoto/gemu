/* Optional diagnostic at the SHM boundary. Do not export physical addresses. */
#pragma once
#include <g2dclient/g2dclient.h>
#include <stdio.h>

static inline uint32_t request_hash(const void *pixels, uint32_t bytes) {
    const uint8_t *p = (const uint8_t *)pixels;
    uint32_t h = 2166136261u;
    for (uint32_t i = 0; i < bytes; ++i) h = (h ^ p[i]) * 16777619u;
    return h;
}

static inline void print_request(const g2d_cl_dispatch_req_t *r, const uint32_t *params,
                                 const uint32_t *hashes) {
    printf("request uniforms");
    for (unsigned i = 0; i < r->num_uniforms; ++i) printf(" %u", params[i]);
    printf(" bindings");
    for (unsigned i = 0; i < r->num_args; ++i) {
        const g2d_canvas_t *a = &r->args[i];
        printf(" %d/%u/%u/%u/%08x", a->shm_id, (unsigned)a->addr, a->size, a->w, hashes[i]);
    }
    printf("\n");
}
