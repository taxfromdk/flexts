#ifndef RINGBUFFER_H
#define RINGBUFFER_H

#include <stddef.h>

typedef struct ringbuffer ringbuffer_t;

/* Create a ring buffer with the given capacity in bytes. Returns NULL on failure. */
ringbuffer_t *ringbuffer_create(size_t capacity);

/* Free the ring buffer. */
void ringbuffer_free(ringbuffer_t *rb);

/* Reset the ring buffer to empty. */
void ringbuffer_reset(ringbuffer_t *rb);

/* Number of bytes available to read. */
size_t ringbuffer_available(const ringbuffer_t *rb);

/* Free space available for writing. */
size_t ringbuffer_free_space(const ringbuffer_t *rb);

/* Total capacity. */
size_t ringbuffer_capacity(const ringbuffer_t *rb);

/*
 * Get a pointer and contiguous size for writing.
 * Returns a pointer to the write position; *size is set to the number of
 * contiguous bytes that can be written there. Caller must call
 * ringbuffer_commit_write() after writing.
 */
void *ringbuffer_write_ptr(ringbuffer_t *rb, size_t *size);

/* Advance the write position by n bytes (must be <= the size from write_ptr). */
void ringbuffer_commit_write(ringbuffer_t *rb, size_t n);

/*
 * Get a pointer and contiguous size for reading.
 * Returns a pointer to the read position; *size is set to the number of
 * contiguous bytes that can be read. Caller must call
 * ringbuffer_commit_read() after consuming.
 */
const void *ringbuffer_read_ptr(const ringbuffer_t *rb, size_t *size);

/* Advance the read position by n bytes (must be <= the size from read_ptr). */
void ringbuffer_commit_read(ringbuffer_t *rb, size_t n);

/* Convenience: copy data into the ring buffer. Returns bytes written. */
size_t ringbuffer_write(ringbuffer_t *rb, const void *data, size_t len);

/* Convenience: copy data out of the ring buffer. Returns bytes read. */
size_t ringbuffer_read(ringbuffer_t *rb, void *dst, size_t len);

#endif
