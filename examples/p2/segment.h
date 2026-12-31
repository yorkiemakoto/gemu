#ifndef GEMU_SEGMENT_H
#define GEMU_SEGMENT_H

#include "g2d_trace.h"

typedef struct {
    int id;
    uint32_t *data;
    ewokos_addr_t phy;
} segment;

static int allocate(segment *s, unsigned bytes) {
    return g2d_shm_alloc_phy(bytes, &s->id, &s->data, &s->phy);
}

static g2d_canvas_t canvas(segment *s, unsigned bytes, unsigned words) {
    g2d_canvas_t c = g2d_canvas(s->id, bytes, words, 1);
    c.phy = s->phy;
    return c;
}

#endif
