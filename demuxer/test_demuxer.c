#include "demuxer.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

/* --- Test 1: Sync and packet parsing --- */

typedef struct {
    uint64_t count;
    int      all_synced; /* all packets had 0x47 at byte 0 */
} packet_counter_t;

static void count_packets(const uint8_t *pkt, uint16_t pid, void *ud)
{
    (void)pid;
    packet_counter_t *ctx = ud;
    ctx->count++;
    if (pkt[0] != 0x47)
        ctx->all_synced = 0;
}

static void test_sync_and_packets(void)
{
    printf("test_sync_and_packets... ");
    fflush(stdout);

    FILE *f = fopen("data/video.ts", "rb");
    if (!f) {
        printf("SKIP (data/video.ts not found)\n");
        return;
    }

    demuxer_t *dmx = demuxer_create(4 * 1024 * 1024);
    assert(dmx != NULL);

    packet_counter_t ctx = { .count = 0, .all_synced = 1 };
    demuxer_set_packet_cb(dmx, count_packets, &ctx);

    /* Feed first 256 KB — enough for ~1300 packets */
    unsigned char buf[256 * 1024];
    size_t n = fread(buf, 1, sizeof(buf), f);
    demuxer_feed(dmx, buf, n);

    assert(ctx.count > 0);
    assert(ctx.all_synced);

    demuxer_stats_t stats;
    demuxer_get_stats(dmx, &stats);
    printf("OK (%lu packets, %lu sync bytes skipped)\n",
           (unsigned long)stats.total_packets,
           (unsigned long)stats.sync_bytes_skipped);

    demuxer_free(dmx);
    fclose(f);
}

/* --- Test 2: Stream discovery --- */

static void on_stream_found(const demuxer_stream_info_t *info, void *ud)
{
    int *count = ud;
    (*count)++;
    printf("  Program %u  PID 0x%04X  type 0x%02X (%s)\n",
           info->program_number, info->pid, info->stream_type,
           demuxer_stream_type_name(info->stream_type));
}

static void test_stream_discovery(void)
{
    printf("test_stream_discovery...\n");
    fflush(stdout);

    FILE *f = fopen("data/video.ts", "rb");
    if (!f) {
        printf("  SKIP (data/video.ts not found)\n");
        return;
    }

    demuxer_t *dmx = demuxer_create(1 * 1024 * 1024);
    assert(dmx != NULL);

    int stream_count = 0;
    demuxer_set_stream_cb(dmx, on_stream_found, &stream_count);

    /* Feed data in 64 KB chunks until we find streams or exhaust 1 MB */
    unsigned char buf[64 * 1024];
    size_t total = 0;
    while (total < 1024 * 1024) {
        size_t n = fread(buf, 1, sizeof(buf), f);
        if (n == 0)
            break;
        demuxer_feed(dmx, buf, n);
        total += n;
        if (stream_count > 0)
            break; /* Found at least one stream */
    }

    /* Feed a bit more to catch all streams */
    for (int i = 0; i < 16 && !feof(f); i++) {
        size_t n = fread(buf, 1, sizeof(buf), f);
        if (n == 0) break;
        demuxer_feed(dmx, buf, n);
    }

    assert(stream_count > 0);
    printf("  Discovered %d stream(s) OK\n", stream_count);

    demuxer_free(dmx);
    fclose(f);
}

/* --- Test 3: Speed benchmark --- */

static void test_speed(void)
{
    printf("test_speed (data/video.ts)... ");
    fflush(stdout);

    FILE *f = fopen("data/video.ts", "rb");
    if (!f) {
        printf("SKIP (data/video.ts not found)\n");
        return;
    }

    fseek(f, 0, SEEK_END);
    long fsize = ftell(f);
    fseek(f, 0, SEEK_SET);

    demuxer_t *dmx = demuxer_create(4 * 1024 * 1024);
    assert(dmx != NULL);

    /* No packet callback — pure parsing speed */
    const size_t io_buf_size = 256 * 1024;
    unsigned char *io_buf = malloc(io_buf_size);
    assert(io_buf != NULL);

    struct timespec t_start, t_end;
    clock_gettime(CLOCK_MONOTONIC, &t_start);

    while (!feof(f)) {
        size_t n = fread(io_buf, 1, io_buf_size, f);
        if (n == 0)
            break;
        size_t offset = 0;
        while (offset < n) {
            size_t w = demuxer_feed(dmx, io_buf + offset, n - offset);
            if (w == 0)
                break;
            offset += w;
        }
    }

    clock_gettime(CLOCK_MONOTONIC, &t_end);

    double elapsed = (t_end.tv_sec - t_start.tv_sec)
                   + (t_end.tv_nsec - t_start.tv_nsec) / 1e9;

    demuxer_stats_t stats;
    demuxer_get_stats(dmx, &stats);

    double mb = stats.total_bytes / (1024.0 * 1024.0);
    double gb = stats.total_bytes / (1024.0 * 1024.0 * 1024.0);

    printf("OK\n");
    printf("  File size:      %.2f GB\n", fsize / (1024.0 * 1024.0 * 1024.0));
    printf("  Packets:        %lu\n", (unsigned long)stats.total_packets);
    printf("  Sync losses:    %lu\n", (unsigned long)stats.sync_losses);
    printf("  Bytes skipped:  %lu\n", (unsigned long)stats.sync_bytes_skipped);
    printf("  Throughput:     %.2f MB/s (%.2f GB in %.3f s)\n",
           mb / elapsed, gb, elapsed);

    free(io_buf);
    demuxer_free(dmx);
    fclose(f);
}

int main(void)
{
    printf("=== Demuxer Tests ===\n");
    test_sync_and_packets();
    test_stream_discovery();
    test_speed();
    printf("=== All tests passed ===\n");
    return 0;
}
