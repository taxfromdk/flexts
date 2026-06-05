#include "ringbuffer.h"
#include <stdlib.h>
#include <string.h>

struct ringbuffer {
    unsigned char *buf;
    size_t capacity;
    size_t head; /* next read position */
    size_t tail; /* next write position */
    size_t used; /* bytes currently stored */
};

ringbuffer_t *ringbuffer_create(size_t capacity)
{
    if (capacity == 0)
        return NULL;

    ringbuffer_t *rb = malloc(sizeof(*rb));
    if (!rb)
        return NULL;

    rb->buf = malloc(capacity);
    if (!rb->buf) {
        free(rb);
        return NULL;
    }

    rb->capacity = capacity;
    rb->head = 0;
    rb->tail = 0;
    rb->used = 0;
    return rb;
}

void ringbuffer_free(ringbuffer_t *rb)
{
    if (rb) {
        free(rb->buf);
        free(rb);
    }
}

void ringbuffer_reset(ringbuffer_t *rb)
{
    rb->head = 0;
    rb->tail = 0;
    rb->used = 0;
}

size_t ringbuffer_available(const ringbuffer_t *rb)
{
    return rb->used;
}

size_t ringbuffer_free_space(const ringbuffer_t *rb)
{
    return rb->capacity - rb->used;
}

size_t ringbuffer_capacity(const ringbuffer_t *rb)
{
    return rb->capacity;
}

void *ringbuffer_write_ptr(ringbuffer_t *rb, size_t *size)
{
    size_t free = rb->capacity - rb->used;
    size_t contiguous = rb->capacity - rb->tail;

    if (contiguous > free)
        contiguous = free;

    *size = contiguous;
    return rb->buf + rb->tail;
}

void ringbuffer_commit_write(ringbuffer_t *rb, size_t n)
{
    rb->tail = (rb->tail + n) % rb->capacity;
    rb->used += n;
}

const void *ringbuffer_read_ptr(const ringbuffer_t *rb, size_t *size)
{
    size_t contiguous = rb->capacity - rb->head;

    if (contiguous > rb->used)
        contiguous = rb->used;

    *size = contiguous;
    return rb->buf + rb->head;
}

void ringbuffer_commit_read(ringbuffer_t *rb, size_t n)
{
    rb->head = (rb->head + n) % rb->capacity;
    rb->used -= n;
}

size_t ringbuffer_write(ringbuffer_t *rb, const void *data, size_t len)
{
    const unsigned char *src = data;
    size_t written = 0;

    while (written < len) {
        size_t chunk;
        void *ptr = ringbuffer_write_ptr(rb, &chunk);
        if (chunk == 0)
            break;
        if (chunk > len - written)
            chunk = len - written;
        memcpy(ptr, src + written, chunk);
        ringbuffer_commit_write(rb, chunk);
        written += chunk;
    }
    return written;
}

size_t ringbuffer_read(ringbuffer_t *rb, void *dst, size_t len)
{
    unsigned char *out = dst;
    size_t total = 0;

    while (total < len) {
        size_t chunk;
        const void *ptr = ringbuffer_read_ptr(rb, &chunk);
        if (chunk == 0)
            break;
        if (chunk > len - total)
            chunk = len - total;
        memcpy(out + total, ptr, chunk);
        ringbuffer_commit_read(rb, chunk);
        total += chunk;
    }
    return total;
}
