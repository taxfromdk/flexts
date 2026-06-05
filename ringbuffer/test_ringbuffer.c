#include "ringbuffer.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static void test_create_free(void)
{
    printf("test_create_free... ");
    ringbuffer_t *rb = ringbuffer_create(1024);
    assert(rb != NULL);
    assert(ringbuffer_capacity(rb) == 1024);
    assert(ringbuffer_available(rb) == 0);
    assert(ringbuffer_free_space(rb) == 1024);
    ringbuffer_free(rb);

    assert(ringbuffer_create(0) == NULL);
    printf("OK\n");
}

static void test_write_read(void)
{
    printf("test_write_read... ");
    ringbuffer_t *rb = ringbuffer_create(64);

    const char *msg = "hello world";
    size_t len = strlen(msg);
    size_t w = ringbuffer_write(rb, msg, len);
    assert(w == len);
    assert(ringbuffer_available(rb) == len);

    char buf[64] = {0};
    size_t r = ringbuffer_read(rb, buf, sizeof(buf));
    assert(r == len);
    assert(memcmp(buf, msg, len) == 0);
    assert(ringbuffer_available(rb) == 0);

    ringbuffer_free(rb);
    printf("OK\n");
}

static void test_wraparound(void)
{
    printf("test_wraparound... ");
    ringbuffer_t *rb = ringbuffer_create(16);

    /* Fill 12 bytes */
    char data[12];
    memset(data, 'A', sizeof(data));
    assert(ringbuffer_write(rb, data, 12) == 12);

    /* Read 8 bytes to free head space */
    char tmp[8];
    assert(ringbuffer_read(rb, tmp, 8) == 8);

    /* Write 10 bytes — will wrap around */
    memset(data, 'B', 10);
    assert(ringbuffer_write(rb, data, 10) == 10);
    /* 4 remaining A's + 10 B's = 14 bytes used (capacity is 16, so 2 free) */
    assert(ringbuffer_available(rb) == 14);
    assert(ringbuffer_free_space(rb) == 2);

    /* Read everything back and verify */
    char out[14];
    assert(ringbuffer_read(rb, out, 14) == 14);
    /* First 4 should be 'A', next 10 should be 'B' */
    for (int i = 0; i < 4; i++)
        assert(out[i] == 'A');
    for (int i = 4; i < 14; i++)
        assert(out[i] == 'B');

    assert(ringbuffer_available(rb) == 0);
    ringbuffer_free(rb);
    printf("OK\n");
}

static void test_full_buffer(void)
{
    printf("test_full_buffer... ");
    ringbuffer_t *rb = ringbuffer_create(8);

    char data[10];
    memset(data, 'X', sizeof(data));
    /* Try to write 10 into an 8-byte buffer */
    size_t w = ringbuffer_write(rb, data, 10);
    assert(w == 8);
    assert(ringbuffer_free_space(rb) == 0);

    /* Further writes should return 0 */
    assert(ringbuffer_write(rb, data, 1) == 0);

    ringbuffer_free(rb);
    printf("OK\n");
}

static void test_ptr_interface(void)
{
    printf("test_ptr_interface... ");
    ringbuffer_t *rb = ringbuffer_create(32);

    /* Write via pointer */
    size_t wsize;
    void *wp = ringbuffer_write_ptr(rb, &wsize);
    assert(wsize == 32);
    memcpy(wp, "ABCDEFGH", 8);
    ringbuffer_commit_write(rb, 8);

    /* Read via pointer */
    size_t rsize;
    const void *rp = ringbuffer_read_ptr(rb, &rsize);
    assert(rsize == 8);
    assert(memcmp(rp, "ABCDEFGH", 8) == 0);
    ringbuffer_commit_read(rb, 8);

    ringbuffer_free(rb);
    printf("OK\n");
}

static void test_reset(void)
{
    printf("test_reset... ");
    ringbuffer_t *rb = ringbuffer_create(64);
    ringbuffer_write(rb, "test", 4);
    assert(ringbuffer_available(rb) == 4);
    ringbuffer_reset(rb);
    assert(ringbuffer_available(rb) == 0);
    assert(ringbuffer_free_space(rb) == 64);
    ringbuffer_free(rb);
    printf("OK\n");
}

static void test_speed(void)
{
    printf("test_speed (data/video.ts)... ");
    fflush(stdout);

    FILE *f = fopen("data/video.ts", "rb");
    if (!f) {
        printf("SKIP (data/video.ts not found)\n");
        return;
    }

    /* Get file size */
    fseek(f, 0, SEEK_END);
    long fsize = ftell(f);
    fseek(f, 0, SEEK_SET);

    /* 4 MB ring buffer */
    const size_t rb_size = 4 * 1024 * 1024;
    ringbuffer_t *rb = ringbuffer_create(rb_size);
    assert(rb != NULL);

    /* Temporary read buffer for file I/O */
    const size_t io_buf_size = 256 * 1024;
    unsigned char *io_buf = malloc(io_buf_size);
    assert(io_buf != NULL);

    /* Sink buffer for draining */
    unsigned char *sink = malloc(rb_size);
    assert(sink != NULL);

    size_t total_fed = 0;
    struct timespec t_start, t_end;
    clock_gettime(CLOCK_MONOTONIC, &t_start);

    while (!feof(f)) {
        size_t n = fread(io_buf, 1, io_buf_size, f);
        if (n == 0)
            break;

        size_t offset = 0;
        while (offset < n) {
            size_t w = ringbuffer_write(rb, io_buf + offset, n - offset);
            if (w == 0) {
                /* Drain the ring buffer */
                ringbuffer_read(rb, sink, ringbuffer_available(rb));
            }
            offset += w;
        }
        total_fed += n;
    }

    /* Drain remaining */
    ringbuffer_read(rb, sink, ringbuffer_available(rb));

    clock_gettime(CLOCK_MONOTONIC, &t_end);

    double elapsed = (t_end.tv_sec - t_start.tv_sec)
                   + (t_end.tv_nsec - t_start.tv_nsec) / 1e9;
    double mb = total_fed / (1024.0 * 1024.0);
    double gb = total_fed / (1024.0 * 1024.0 * 1024.0);

    printf("OK\n");
    printf("  File size:  %.2f GB\n", fsize / (1024.0 * 1024.0 * 1024.0));
    printf("  Throughput: %.2f MB/s (%.2f GB in %.3f s)\n",
           mb / elapsed, gb, elapsed);

    free(sink);
    free(io_buf);
    ringbuffer_free(rb);
    fclose(f);
}

int main(void)
{
    printf("=== Ring Buffer Tests ===\n");
    test_create_free();
    test_write_read();
    test_wraparound();
    test_full_buffer();
    test_ptr_interface();
    test_reset();
    test_speed();
    printf("=== All tests passed ===\n");
    return 0;
}
