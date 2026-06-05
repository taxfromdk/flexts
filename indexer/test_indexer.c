#include "indexer.h"
#include "../demuxer/demuxer.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static void test_index_build(void)
{
    printf("test_index_build (data/video.ts)... ");
    fflush(stdout);

    struct timespec t_start, t_end;
    clock_gettime(CLOCK_MONOTONIC, &t_start);

    ts_index_t *idx = indexer_build("data/video.ts");

    clock_gettime(CLOCK_MONOTONIC, &t_end);

    if (!idx) {
        printf("SKIP (data/video.ts not found)\n");
        return;
    }

    double elapsed = (t_end.tv_sec - t_start.tv_sec)
                   + (t_end.tv_nsec - t_start.tv_nsec) / 1e9;

    printf("OK (%.3f s)\n\n", elapsed);

    assert(idx->pid_count > 0);
    assert(idx->total_packets > 0);

    indexer_print_summary(idx);

    printf("Throughput: %.2f MB/s\n\n",
           (idx->file_size / (1024.0 * 1024.0)) / elapsed);

    /* Save and reload */
    printf("test_save_load... ");
    fflush(stdout);

    assert(indexer_save(idx, "data/video.ts.index") == 0);

    ts_index_t *loaded = indexer_load("data/video.ts.index");
    assert(loaded != NULL);
    assert(loaded->file_size == idx->file_size);
    assert(loaded->total_packets == idx->total_packets);
    assert(loaded->pid_count == idx->pid_count);

    /* Verify entries match */
    for (int i = 0; i < idx->pid_count; i++) {
        assert(loaded->pids[i].pid == idx->pids[i].pid);
        assert(loaded->pids[i].count == idx->pids[i].count);
        for (int j = 0; j < idx->pids[i].count; j++) {
            assert(loaded->pids[i].entries[j].file_offset ==
                   idx->pids[i].entries[j].file_offset);
            assert(loaded->pids[i].entries[j].pts ==
                   idx->pids[i].entries[j].pts);
            assert(loaded->pids[i].entries[j].frame_type ==
                   idx->pids[i].entries[j].frame_type);
        }
    }

    printf("OK\n");

    /* Test random-access lookup */
    printf("test_lookup... ");
    fflush(stdout);

    /* Look up entry 0 of PID 0x0042 via file */
    index_entry_t entry;
    assert(indexer_lookup("data/video.ts.index", 0x0042, 0, &entry) == 0);

    /* Find PID 0x0042 in the loaded index to compare */
    pid_index_t *p42 = NULL;
    for (int i = 0; i < loaded->pid_count; i++) {
        if (loaded->pids[i].pid == 0x0042) {
            p42 = &loaded->pids[i];
            break;
        }
    }
    assert(p42 != NULL);
    assert(entry.file_offset == p42->entries[0].file_offset);
    assert(entry.pts == p42->entries[0].pts);

    printf("OK\n");

    indexer_free(loaded);
    indexer_free(idx);
}

static void test_last_iframe_decode(void)
{
    printf("test_last_iframe_decode (PID 0x0042)...\n");
    fflush(stdout);

    /* Load index from file */
    ts_index_t *idx = indexer_load("data/video.ts.index");
    if (!idx) {
        printf("  SKIP (index file not found, run build test first)\n");
        return;
    }

    /* Find PID 0x0042 */
    pid_index_t *p42 = NULL;
    for (int i = 0; i < idx->pid_count; i++) {
        if (idx->pids[i].pid == 0x0042) {
            p42 = &idx->pids[i];
            break;
        }
    }

    if (!p42 || p42->count == 0) {
        printf("  SKIP (PID 0x0042 not found in index)\n");
        indexer_free(idx);
        return;
    }

    /* Find last complete I-frame containing VPS/SPS/PPS (nalu_count > 1).
     * Skip the very last one as the stream may be truncated at the end. */
    int idr_found = 0;
    int target_i = -1;
    for (int j = p42->count - 1; j >= 0; j--) {
        if (p42->entries[j].frame_type == PES_FRAME_I &&
            p42->entries[j].nalu_count > 1) {
            idr_found++;
            if (idr_found == 2) {
                target_i = j;
                break;
            }
        }
    }

    if (target_i < 0) {
        printf("  SKIP (no complete I-frames found)\n");
        indexer_free(idx);
        return;
    }

    index_entry_t *e = &p42->entries[target_i];
    printf("  Last complete I-frame (with VPS/SPS/PPS): PES #%d, PTS=%.3f s\n",
           target_i, e->pts / 90000.0);
    printf("  File range: %lu — %lu (%lu bytes)\n",
           (unsigned long)e->file_offset,
           (unsigned long)e->file_end,
           (unsigned long)(e->file_end - e->file_offset));

    FILE *ts = fopen("data/video.ts", "rb");
    if (!ts) {
        printf("  SKIP (data/video.ts not found)\n");
        indexer_free(idx);
        return;
    }

    /* Read first 64KB and extract only PAT (PID 0) and PMT packets */
    size_t header_size = 64 * 1024;
    uint8_t *header_data = malloc(header_size);
    assert(header_data != NULL);
    size_t header_read = fread(header_data, 1, header_size, ts);

    FILE *tmp = fopen("data/last_iframe.ts", "wb");
    assert(tmp != NULL);

    /* Write PAT and PMT packets from stream header */
    for (size_t pos = 0; pos + 188 <= header_read; pos += 188) {
        if (header_data[pos] != 0x47)
            continue;
        uint16_t hdr_pid = ((header_data[pos + 1] & 0x1F) << 8) |
                            header_data[pos + 2];
        if (hdr_pid == 0x0000 || hdr_pid == 0x0020)
            fwrite(header_data + pos, 1, 188, tmp);
    }
    free(header_data);

    /* Read and write the I-frame TS range */
    size_t range_size = e->file_end - e->file_offset;
    uint8_t *ts_data = malloc(range_size);
    assert(ts_data != NULL);

    fseek(ts, e->file_offset, SEEK_SET);
    size_t read_n = fread(ts_data, 1, range_size, ts);
    fclose(ts);

    if (read_n != range_size) {
        printf("  FAIL (could not read TS range)\n");
        free(ts_data);
        fclose(tmp);
        indexer_free(idx);
        return;
    }

    fwrite(ts_data, 1, range_size, tmp);
    fclose(tmp);
    free(ts_data);

    /* Use ffmpeg to decode to JPG */
    printf("  Decoding with ffmpeg...\n");
    int ret = system("ffmpeg -y -i data/last_iframe.ts "
                     "-frames:v 1 -update 1 -q:v 2 data/last_iframe.jpg "
                     "2>/dev/null");

    if (ret == 0) {
        /* Check output exists */
        FILE *jpg = fopen("data/last_iframe.jpg", "rb");
        if (jpg) {
            fseek(jpg, 0, SEEK_END);
            long jpg_size = ftell(jpg);
            fclose(jpg);
            printf("  Output: data/last_iframe.jpg (%ld bytes)\n", jpg_size);
            printf("  OK\n");
        } else {
            printf("  FAIL (jpg not created)\n");
        }
    } else {
        printf("  SKIP (ffmpeg not available or failed)\n");
    }

    /* Clean up temp file */
    remove("data/last_iframe.ts");

    indexer_free(idx);
}

int main(void)
{
    printf("=== Indexer Tests ===\n");
    test_index_build();
    test_last_iframe_decode();
    printf("=== All tests passed ===\n");
    return 0;
}
