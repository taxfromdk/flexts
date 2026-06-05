#include "demuxer.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

/* --- Shared test context --- */

typedef struct {
    uint64_t packet_count;
    int      all_synced;
    int      pid_count;
    int      stream_count;
    uint64_t pes_count;
    uint64_t pes_bytes;
} test_ctx_t;

/* --- Test 1: Sync and packet parsing --- */

static void count_packets(const uint8_t *pkt, uint16_t pid, void *ud)
{
    (void)pid;
    test_ctx_t *ctx = ud;
    ctx->packet_count++;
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

    test_ctx_t ctx = { .packet_count = 0, .all_synced = 1 };
    demuxer_config_t cfg = {
        .rb_capacity = 4 * 1024 * 1024,
        .packet_cb   = count_packets,
        .userdata    = &ctx,
    };
    demuxer_t *dmx = demuxer_create(&cfg);
    assert(dmx != NULL);

    unsigned char buf[256 * 1024];
    size_t n = fread(buf, 1, sizeof(buf), f);
    demuxer_feed(dmx, buf, n);

    assert(ctx.packet_count > 0);
    assert(ctx.all_synced);

    demuxer_stats_t stats;
    demuxer_get_stats(dmx, &stats);
    printf("OK (%lu packets, %lu sync bytes skipped)\n",
           (unsigned long)stats.total_packets,
           (unsigned long)stats.sync_bytes_skipped);

    demuxer_free(dmx);
    fclose(f);
}

/* --- Test 2: PID discovery --- */

static void on_pid_found(uint16_t pid, void *ud)
{
    test_ctx_t *ctx = ud;
    ctx->pid_count++;
    printf("  PID 0x%04X\n", pid);
}

static void test_pid_discovery(void)
{
    printf("test_pid_discovery...\n");
    fflush(stdout);

    FILE *f = fopen("data/video.ts", "rb");
    if (!f) {
        printf("  SKIP (data/video.ts not found)\n");
        return;
    }

    test_ctx_t ctx = { 0 };
    demuxer_config_t cfg = {
        .rb_capacity = 1 * 1024 * 1024,
        .pid_cb      = on_pid_found,
        .userdata    = &ctx,
    };
    demuxer_t *dmx = demuxer_create(&cfg);
    assert(dmx != NULL);

    unsigned char buf[64 * 1024];
    size_t total = 0;
    while (total < 1024 * 1024) {
        size_t n = fread(buf, 1, sizeof(buf), f);
        if (n == 0)
            break;
        demuxer_feed(dmx, buf, n);
        total += n;
    }

    assert(ctx.pid_count > 0);
    printf("  Discovered %d unique PID(s) OK\n", ctx.pid_count);

    demuxer_free(dmx);
    fclose(f);
}

/* --- Test 3: Stream discovery --- */

static int on_stream_found(const demuxer_stream_info_t *info, void *ud)
{
    test_ctx_t *ctx = ud;
    ctx->stream_count++;
    printf("  Program %u  PID 0x%04X  type 0x%02X (%s)\n",
           info->program_number, info->pid, info->stream_type,
           demuxer_stream_type_name(info->stream_type));
    return 0; /* don't track for PES in this test */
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

    test_ctx_t ctx = { 0 };
    demuxer_config_t cfg = {
        .rb_capacity = 1 * 1024 * 1024,
        .stream_cb   = on_stream_found,
        .userdata    = &ctx,
    };
    demuxer_t *dmx = demuxer_create(&cfg);
    assert(dmx != NULL);

    unsigned char buf[64 * 1024];
    size_t total = 0;
    while (total < 1024 * 1024) {
        size_t n = fread(buf, 1, sizeof(buf), f);
        if (n == 0)
            break;
        demuxer_feed(dmx, buf, n);
        total += n;
        if (ctx.stream_count > 0)
            break;
    }

    for (int i = 0; i < 16 && !feof(f); i++) {
        size_t n = fread(buf, 1, sizeof(buf), f);
        if (n == 0) break;
        demuxer_feed(dmx, buf, n);
    }

    assert(ctx.stream_count > 0);
    printf("  Discovered %d stream(s) OK\n", ctx.stream_count);

    demuxer_free(dmx);
    fclose(f);
}

/* --- Test 4: PES assembly --- */

static int track_all_streams(const demuxer_stream_info_t *info, void *ud)
{
    (void)ud;
    printf("  Tracking PID 0x%04X (%s)\n", info->pid,
           demuxer_stream_type_name(info->stream_type));
    return 1; /* track all streams */
}

static void on_pes_packet(uint16_t pid, const uint8_t *data, size_t len,
                          int64_t pts, void *ud)
{
    (void)data;
    test_ctx_t *ctx = ud;
    ctx->pes_count++;
    ctx->pes_bytes += len;

    /* Print first few */
    if (ctx->pes_count <= 20) {
        if (pts >= 0)
            printf("  PES: PID 0x%04X  len=%zu  PTS=%.3f\n",
                   pid, len, pts / 90000.0);
        else
            printf("  PES: PID 0x%04X  len=%zu  PTS=none\n", pid, len);
    } else if (ctx->pes_count == 21) {
        printf("  ... (more PES packets follow)\n");
    }
}

static void test_pes_assembly(void)
{
    printf("test_pes_assembly...\n");
    fflush(stdout);

    FILE *f = fopen("data/video.ts", "rb");
    if (!f) {
        printf("  SKIP (data/video.ts not found)\n");
        return;
    }

    test_ctx_t ctx = { 0 };
    demuxer_config_t cfg = {
        .rb_capacity     = 4 * 1024 * 1024,
        .pes_rb_capacity = 2 * 1024 * 1024,
        .stream_cb       = track_all_streams,
        .pes_cb          = on_pes_packet,
        .userdata         = &ctx,
    };
    demuxer_t *dmx = demuxer_create(&cfg);
    assert(dmx != NULL);

    /* Feed first 10 MB to get a good number of PES packets */
    unsigned char buf[256 * 1024];
    size_t total = 0;
    while (total < 10 * 1024 * 1024) {
        size_t n = fread(buf, 1, sizeof(buf), f);
        if (n == 0)
            break;
        size_t offset = 0;
        while (offset < n) {
            size_t w = demuxer_feed(dmx, buf + offset, n - offset);
            if (w == 0) break;
            offset += w;
        }
        total += n;
    }

    demuxer_stats_t stats;
    demuxer_get_stats(dmx, &stats);

    printf("  Total PES packets: %lu (%lu bytes)\n",
           (unsigned long)ctx.pes_count, (unsigned long)ctx.pes_bytes);
    printf("  PES discarded (mid-stream): %lu\n",
           (unsigned long)stats.pes_discarded);

    assert(ctx.pes_count > 0);
    printf("  OK\n");

    demuxer_free(dmx);
    fclose(f);
}

/* --- Test 5: Speed benchmark --- */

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

    demuxer_config_t cfg = {
        .rb_capacity = 4 * 1024 * 1024,
    };
    demuxer_t *dmx = demuxer_create(&cfg);
    assert(dmx != NULL);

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
    test_pid_discovery();
    test_stream_discovery();
    test_pes_assembly();
    test_speed();
    printf("=== All tests passed ===\n");
    return 0;
}
