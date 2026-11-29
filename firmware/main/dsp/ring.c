#include "ring.h"

#include <stdint.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

struct ring {
    uint8_t *buf;
    int cap, frame_bytes, mask;
    atomic_int w, r;  // free-running frame indices
};

ring_t *ring_new(int frames, int frame_bytes, void *(*alloc)(size_t bytes))
{
    if (frames < 2 || (frames & (frames - 1)) || frame_bytes < 1 || !alloc) return NULL;
    ring_t *r = alloc(sizeof(ring_t));
    if (!r) return NULL;
    r->buf = alloc((size_t)frames * frame_bytes);
    if (!r->buf) {
        free(r);
        return NULL;
    }
    r->cap = frames;
    r->frame_bytes = frame_bytes;
    r->mask = frames - 1;
    atomic_init(&r->w, 0);
    atomic_init(&r->r, 0);
    return r;
}

void ring_free(ring_t *r)
{
    if (!r) return;
    free(r->buf);
    free(r);
}

int ring_write(ring_t *r, const void *data, int frames)
{
    const int space = ring_space(r);
    if (frames > space) frames = space;
    if (frames <= 0) return 0;
    const int w = atomic_load_explicit(&r->w, memory_order_relaxed);
    const uint8_t *src = data;
    const int tail = r->cap - (w & r->mask);
    const int first = frames < tail ? frames : tail;
    memcpy(r->buf + (size_t)(w & r->mask) * r->frame_bytes, src, (size_t)first * r->frame_bytes);
    memcpy(r->buf, src + (size_t)first * r->frame_bytes, (size_t)(frames - first) * r->frame_bytes);
    atomic_store_explicit(&r->w, w + frames, memory_order_release);
    return frames;
}

int ring_read(ring_t *r, void *out, int frames)
{
    const int count = ring_count(r);
    if (frames > count) frames = count;
    if (frames <= 0) return 0;
    const int rd = atomic_load_explicit(&r->r, memory_order_relaxed);
    uint8_t *dst = out;
    const int tail = r->cap - (rd & r->mask);
    const int first = frames < tail ? frames : tail;
    memcpy(dst, r->buf + (size_t)(rd & r->mask) * r->frame_bytes, (size_t)first * r->frame_bytes);
    memcpy(dst + (size_t)first * r->frame_bytes, r->buf, (size_t)(frames - first) * r->frame_bytes);
    atomic_store_explicit(&r->r, rd + frames, memory_order_release);
    return frames;
}

int ring_count(const ring_t *r)
{
    // Each side reads its own index relaxed and the other's possibly stale: the diff
    // only ever understates, which is safe for both.
    return atomic_load_explicit(&r->w, memory_order_relaxed) -
           atomic_load_explicit(&r->r, memory_order_relaxed);
}

int ring_space(const ring_t *r) { return r->cap - ring_count(r); }

void ring_reset(ring_t *r)
{
    atomic_store_explicit(&r->w, atomic_load_explicit(&r->r, memory_order_relaxed), memory_order_release);
}
