#pragma once
// Single-producer / single-consumer frame ring, lock-free on one writer + one reader
// (the file task writes, the audio task reads). Free-running indices with
// acquire/release, as proven in ctag-tbd's SDAudio. Capacity must be a power of two.
#include <stddef.h>

typedef struct ring ring_t;

ring_t *ring_new(int frames, int frame_bytes, void *(*alloc)(size_t bytes));
void ring_free(ring_t *r);
// Writes at most `frames`; returns how many were written (0 if full).
int ring_write(ring_t *r, const void *data, int frames);
// Reads at most `frames`; returns how many were read (0 if empty).
int ring_read(ring_t *r, void *out, int frames);
int ring_count(const ring_t *r);
int ring_space(const ring_t *r);
void ring_reset(ring_t *r);
