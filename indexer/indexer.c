#include "indexer.h"
#include "../demuxer/demuxer.h"
#include "../pes_classifier/pes_classifier.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

#define INITIAL_ENTRIES 1024

typedef struct {
    ts_index_t     *index;
    uint64_t        total_packets;   /* global packet counter */

    /* Track per-PID: file offset of first TS packet for current PES */
    uint16_t       *pes_start_pids;
    uint64_t       *pes_start_offsets;
    int             pes_start_count;

    /* Previous PES start (snapshotted on PUSI for delivery) */
    uint16_t       *prev_start_pids;
    uint64_t       *prev_start_offsets;
    int             prev_start_count;

    /* Track per-PID: file offset past the last TS packet of the PES
     * being delivered. Snapshotted from running_end when PUSI arrives. */
    uint16_t       *pes_end_pids;
    uint64_t       *pes_end_offsets;
    int             pes_end_count;

    /* Track per-PID: running end offset (updated every packet for this PID) */
    uint16_t       *running_end_pids;
    uint64_t       *running_end_offsets;
    int             running_end_count;
} indexer_ctx_t;

static pid_index_t *find_pid_index(ts_index_t *idx, uint16_t pid)
{
    for (int i = 0; i < idx->pid_count; i++) {
        if (idx->pids[i].pid == pid)
            return &idx->pids[i];
    }
    return NULL;
}

static pid_index_t *add_pid_index(ts_index_t *idx, uint16_t pid,
                                  uint8_t stream_type)
{
    pid_index_t *new = realloc(idx->pids,
                               (idx->pid_count + 1) * sizeof(pid_index_t));
    if (!new)
        return NULL;
    idx->pids = new;

    pid_index_t *p = &idx->pids[idx->pid_count];
    memset(p, 0, sizeof(*p));
    p->pid = pid;
    p->stream_type = stream_type;
    p->entries = malloc(INITIAL_ENTRIES * sizeof(index_entry_t));
    p->capacity = p->entries ? INITIAL_ENTRIES : 0;
    idx->pid_count++;
    return p;
}

static void record_pes_start(indexer_ctx_t *ctx, uint16_t pid, uint64_t offset)
{
    /* Update or add */
    for (int i = 0; i < ctx->pes_start_count; i++) {
        if (ctx->pes_start_pids[i] == pid) {
            ctx->pes_start_offsets[i] = offset;
            return;
        }
    }
    int n = ctx->pes_start_count + 1;
    ctx->pes_start_pids = realloc(ctx->pes_start_pids, n * sizeof(uint16_t));
    ctx->pes_start_offsets = realloc(ctx->pes_start_offsets, n * sizeof(uint64_t));
    ctx->pes_start_pids[ctx->pes_start_count] = pid;
    ctx->pes_start_offsets[ctx->pes_start_count] = offset;
    ctx->pes_start_count = n;
}

static uint64_t get_pes_start(indexer_ctx_t *ctx, uint16_t pid)
{
    for (int i = 0; i < ctx->pes_start_count; i++) {
        if (ctx->pes_start_pids[i] == pid)
            return ctx->pes_start_offsets[i];
    }
    return 0;
}

static void snapshot_prev_start(indexer_ctx_t *ctx, uint16_t pid)
{
    uint64_t start = get_pes_start(ctx, pid);
    for (int i = 0; i < ctx->prev_start_count; i++) {
        if (ctx->prev_start_pids[i] == pid) {
            ctx->prev_start_offsets[i] = start;
            return;
        }
    }
    int n = ctx->prev_start_count + 1;
    ctx->prev_start_pids = realloc(ctx->prev_start_pids, n * sizeof(uint16_t));
    ctx->prev_start_offsets = realloc(ctx->prev_start_offsets, n * sizeof(uint64_t));
    ctx->prev_start_pids[ctx->prev_start_count] = pid;
    ctx->prev_start_offsets[ctx->prev_start_count] = start;
    ctx->prev_start_count = n;
}

static uint64_t get_prev_start(indexer_ctx_t *ctx, uint16_t pid)
{
    for (int i = 0; i < ctx->prev_start_count; i++) {
        if (ctx->prev_start_pids[i] == pid)
            return ctx->prev_start_offsets[i];
    }
    return 0;
}

static void record_running_end(indexer_ctx_t *ctx, uint16_t pid, uint64_t offset)
{
    for (int i = 0; i < ctx->running_end_count; i++) {
        if (ctx->running_end_pids[i] == pid) {
            ctx->running_end_offsets[i] = offset;
            return;
        }
    }
    int n = ctx->running_end_count + 1;
    ctx->running_end_pids = realloc(ctx->running_end_pids, n * sizeof(uint16_t));
    ctx->running_end_offsets = realloc(ctx->running_end_offsets, n * sizeof(uint64_t));
    ctx->running_end_pids[ctx->running_end_count] = pid;
    ctx->running_end_offsets[ctx->running_end_count] = offset;
    ctx->running_end_count = n;
}

static uint64_t get_running_end(indexer_ctx_t *ctx, uint16_t pid)
{
    for (int i = 0; i < ctx->running_end_count; i++) {
        if (ctx->running_end_pids[i] == pid)
            return ctx->running_end_offsets[i];
    }
    return 0;
}

/* Snapshot running_end into pes_end (called on PUSI before delivery) */
static void snapshot_pes_end(indexer_ctx_t *ctx, uint16_t pid)
{
    uint64_t end = get_running_end(ctx, pid);
    for (int i = 0; i < ctx->pes_end_count; i++) {
        if (ctx->pes_end_pids[i] == pid) {
            ctx->pes_end_offsets[i] = end;
            return;
        }
    }
    int n = ctx->pes_end_count + 1;
    ctx->pes_end_pids = realloc(ctx->pes_end_pids, n * sizeof(uint16_t));
    ctx->pes_end_offsets = realloc(ctx->pes_end_offsets, n * sizeof(uint64_t));
    ctx->pes_end_pids[ctx->pes_end_count] = pid;
    ctx->pes_end_offsets[ctx->pes_end_count] = end;
    ctx->pes_end_count = n;
}

static uint64_t get_pes_end(indexer_ctx_t *ctx, uint16_t pid)
{
    for (int i = 0; i < ctx->pes_end_count; i++) {
        if (ctx->pes_end_pids[i] == pid)
            return ctx->pes_end_offsets[i];
    }
    return 0;
}

static int on_stream(const demuxer_stream_info_t *info, void *ud)
{
    indexer_ctx_t *ctx = ud;
    add_pid_index(ctx->index, info->pid, info->stream_type);
    return 1; /* track all streams */
}

static void on_pes(uint16_t pid, const uint8_t *data, size_t len,
                   int64_t pts, void *ud)
{
    indexer_ctx_t *ctx = ud;

    pid_index_t *pidx = find_pid_index(ctx->index, pid);
    if (!pidx)
        return;

    /* Find stream type for classifier */
    uint8_t stream_type = pidx->stream_type;

    /* Classify */
    pes_classify_result_t cr;
    pes_classify(data, len, stream_type, &cr);

    /* Grow entries array if needed */
    if (pidx->count >= pidx->capacity) {
        int new_cap = pidx->capacity * 2;
        index_entry_t *new = realloc(pidx->entries,
                                     new_cap * sizeof(index_entry_t));
        if (!new)
            return;
        pidx->entries = new;
        pidx->capacity = new_cap;
    }

    index_entry_t *e = &pidx->entries[pidx->count++];
    e->file_offset = get_prev_start(ctx, pid);
    /* Use snapshotted end if available, otherwise running end
     * (covers the last PES in the stream which has no following PUSI) */
    uint64_t end = get_pes_end(ctx, pid);
    if (end <= e->file_offset)
        end = get_running_end(ctx, pid);
    e->file_end = end;
    e->pes_size = len;
    e->pts = pts;
    e->content_type = cr.content_type;
    e->frame_type = cr.frame_type;
    e->nalu_count = cr.nalu_count;
}

/* Custom packet callback that also tracks PES start/end offsets */
static void on_packet_track(const uint8_t *pkt, uint16_t pid, void *ud)
{
    indexer_ctx_t *ctx = ud;
    uint64_t packet_offset = ctx->total_packets * 188;
    ctx->total_packets++;

    int pusi = (pkt[1] >> 6) & 1;
    if (pusi) {
        /* PUSI: snapshot current start and running_end for the
         * previous PES (which will be delivered shortly). */
        snapshot_prev_start(ctx, pid);
        snapshot_pes_end(ctx, pid);
        record_pes_start(ctx, pid, packet_offset);
    }

    /* Every packet for this PID extends the running end */
    record_running_end(ctx, pid, packet_offset + 188);
}

ts_index_t *indexer_build(const char *path)
{
    FILE *f = fopen(path, "rb");
    if (!f)
        return NULL;

    fseek(f, 0, SEEK_END);
    long fsize = ftell(f);
    fseek(f, 0, SEEK_SET);

    ts_index_t *index = calloc(1, sizeof(*index));
    if (!index) {
        fclose(f);
        return NULL;
    }
    index->file_size = fsize;

    indexer_ctx_t ctx = {
        .index = index,
        .total_packets = 0,
    };

    demuxer_config_t cfg = {
        .rb_capacity     = 4 * 1024 * 1024,
        .pes_rb_capacity = 4 * 1024 * 1024,
        .packet_cb       = on_packet_track,
        .stream_cb       = on_stream,
        .pes_cb          = on_pes,
        .userdata        = &ctx,
    };

    demuxer_t *dmx = demuxer_create(&cfg);
    if (!dmx) {
        free(index);
        fclose(f);
        return NULL;
    }

    const size_t io_buf_size = 256 * 1024;
    unsigned char *io_buf = malloc(io_buf_size);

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

    demuxer_stats_t stats;
    demuxer_get_stats(dmx, &stats);
    index->total_packets = stats.total_packets;

    free(io_buf);
    free(ctx.pes_start_pids);
    free(ctx.pes_start_offsets);
    free(ctx.pes_end_pids);
    free(ctx.pes_end_offsets);
    free(ctx.running_end_pids);
    free(ctx.running_end_offsets);
    free(ctx.prev_start_pids);
    free(ctx.prev_start_offsets);
    demuxer_free(dmx);
    fclose(f);
    return index;
}

void indexer_free(ts_index_t *idx)
{
    if (idx) {
        for (int i = 0; i < idx->pid_count; i++)
            free(idx->pids[i].entries);
        free(idx->pids);
        free(idx);
    }
}

/*
 * Index file format:
 *   Header (24 bytes):
 *     magic[4]         "TSIX"
 *     version[4]       uint32 = 1
 *     file_size[8]     uint64, original TS file size
 *     total_packets[8] uint64
 *
 *   PID table (8192 * 13 = 106496 bytes):
 *     For each PID 0..8191:
 *       stream_type[1]  uint8
 *       count[4]        uint32, number of PES entries
 *       offset[8]       uint64, byte offset in this file to first entry
 *                        (0 if count == 0)
 *
 *   PES entries (40 bytes each):
 *     file_offset[8]   uint64
 *     file_end[8]      uint64
 *     pes_size[8]      uint64
 *     pts[8]           int64
 *     content_type[1]  uint8
 *     frame_type[1]    uint8
 *     nalu_count[2]    uint16
 *     reserved[4]      padding to 40
 */

#define INDEX_MAGIC     "TSIX"
#define INDEX_VERSION   1
#define HEADER_SIZE     24
#define PID_TABLE_SIZE  (8192 * 13)
#define PID_ENTRY_SIZE  13
#define PES_ENTRY_SIZE  40

static void write_u8(FILE *f, uint8_t v)  { fwrite(&v, 1, 1, f); }
static void write_u16(FILE *f, uint16_t v) { fwrite(&v, 2, 1, f); }
static void write_u32(FILE *f, uint32_t v) { fwrite(&v, 4, 1, f); }
static void write_u64(FILE *f, uint64_t v) { fwrite(&v, 8, 1, f); }
static void write_i64(FILE *f, int64_t v)  { fwrite(&v, 8, 1, f); }

static uint8_t  read_u8(FILE *f)  { uint8_t v = 0;  size_t r = fread(&v, 1, 1, f); (void)r; return v; }
static uint16_t read_u16(FILE *f) { uint16_t v = 0; size_t r = fread(&v, 2, 1, f); (void)r; return v; }
static uint32_t read_u32(FILE *f) { uint32_t v = 0; size_t r = fread(&v, 4, 1, f); (void)r; return v; }
static uint64_t read_u64(FILE *f) { uint64_t v = 0; size_t r = fread(&v, 8, 1, f); (void)r; return v; }
static int64_t  read_i64(FILE *f) { int64_t v = 0;  size_t r = fread(&v, 8, 1, f); (void)r; return v; }

int indexer_save(const ts_index_t *idx, const char *path)
{
    FILE *f = fopen(path, "wb");
    if (!f)
        return -1;

    /* Header */
    fwrite(INDEX_MAGIC, 1, 4, f);
    write_u32(f, INDEX_VERSION);
    write_u64(f, idx->file_size);
    write_u64(f, idx->total_packets);

    /* Compute offsets for each PID's entries */
    uint64_t data_start = HEADER_SIZE + PID_TABLE_SIZE;
    uint64_t current_offset = data_start;

    /* Build a lookup from PID number to pid_index_t */
    /* Write PID table */
    for (int pid = 0; pid < 8192; pid++) {
        const pid_index_t *p = NULL;
        for (int i = 0; i < idx->pid_count; i++) {
            if (idx->pids[i].pid == pid) {
                p = &idx->pids[i];
                break;
            }
        }

        if (p && p->count > 0) {
            write_u8(f, p->stream_type);
            write_u32(f, (uint32_t)p->count);
            write_u64(f, current_offset);
            current_offset += (uint64_t)p->count * PES_ENTRY_SIZE;
        } else {
            uint8_t stream_type = p ? p->stream_type : 0;
            write_u8(f, stream_type);
            write_u32(f, 0);
            write_u64(f, 0);
        }
    }

    /* Write PES entries for each PID in order */
    for (int pid = 0; pid < 8192; pid++) {
        const pid_index_t *p = NULL;
        for (int i = 0; i < idx->pid_count; i++) {
            if (idx->pids[i].pid == pid) {
                p = &idx->pids[i];
                break;
            }
        }
        if (!p || p->count == 0)
            continue;

        for (int j = 0; j < p->count; j++) {
            const index_entry_t *e = &p->entries[j];
            write_u64(f, e->file_offset);
            write_u64(f, e->file_end);
            write_u64(f, (uint64_t)e->pes_size);
            write_i64(f, e->pts);
            write_u8(f, (uint8_t)e->content_type);
            write_u8(f, (uint8_t)e->frame_type);
            write_u16(f, (uint16_t)e->nalu_count);
            uint32_t pad = 0;
            fwrite(&pad, 4, 1, f); /* reserved */
        }
    }

    fclose(f);
    return 0;
}

ts_index_t *indexer_load(const char *path)
{
    FILE *f = fopen(path, "rb");
    if (!f)
        return NULL;

    /* Read header */
    char magic[4];
    size_t mr = fread(magic, 1, 4, f); (void)mr;
    if (memcmp(magic, INDEX_MAGIC, 4) != 0) {
        fclose(f);
        return NULL;
    }

    uint32_t version = read_u32(f);
    if (version != INDEX_VERSION) {
        fclose(f);
        return NULL;
    }

    ts_index_t *idx = calloc(1, sizeof(*idx));
    if (!idx) { fclose(f); return NULL; }

    idx->file_size = read_u64(f);
    idx->total_packets = read_u64(f);

    /* Read PID table */
    typedef struct { uint8_t st; uint32_t count; uint64_t offset; } pid_entry_t;
    pid_entry_t pid_table[8192];

    int active_pids = 0;
    for (int pid = 0; pid < 8192; pid++) {
        pid_table[pid].st = read_u8(f);
        pid_table[pid].count = read_u32(f);
        pid_table[pid].offset = read_u64(f);
        if (pid_table[pid].count > 0 || pid_table[pid].st != 0)
            active_pids++;
    }

    idx->pids = malloc(active_pids * sizeof(pid_index_t));
    idx->pid_count = 0;

    for (int pid = 0; pid < 8192; pid++) {
        if (pid_table[pid].count == 0 && pid_table[pid].st == 0)
            continue;

        pid_index_t *p = &idx->pids[idx->pid_count++];
        p->pid = pid;
        p->stream_type = pid_table[pid].st;
        p->count = pid_table[pid].count;
        p->capacity = p->count;
        p->entries = malloc(p->count * sizeof(index_entry_t));

        fseek(f, pid_table[pid].offset, SEEK_SET);
        for (int j = 0; j < p->count; j++) {
            index_entry_t *e = &p->entries[j];
            e->file_offset = read_u64(f);
            e->file_end = read_u64(f);
            e->pes_size = (size_t)read_u64(f);
            e->pts = read_i64(f);
            e->content_type = read_u8(f);
            e->frame_type = read_u8(f);
            e->nalu_count = read_u16(f);
            read_u32(f); /* reserved */
        }
    }

    fclose(f);
    return idx;
}

int indexer_lookup(const char *index_path, uint16_t pid, int seq,
                   index_entry_t *entry)
{
    if (pid >= 8192 || seq < 0)
        return -1;

    FILE *f = fopen(index_path, "rb");
    if (!f)
        return -1;

    /* Read PID table entry */
    long pid_table_offset = HEADER_SIZE + (long)pid * PID_ENTRY_SIZE;
    fseek(f, pid_table_offset, SEEK_SET);

    read_u8(f); /* stream_type */
    uint32_t count = read_u32(f);
    uint64_t data_offset = read_u64(f);

    if ((uint32_t)seq >= count || data_offset == 0) {
        fclose(f);
        return -1;
    }

    /* Seek to the specific entry */
    fseek(f, data_offset + (long)seq * PES_ENTRY_SIZE, SEEK_SET);
    entry->file_offset = read_u64(f);
    entry->file_end = read_u64(f);
    entry->pes_size = (size_t)read_u64(f);
    entry->pts = read_i64(f);
    entry->content_type = read_u8(f);
    entry->frame_type = read_u8(f);
    entry->nalu_count = read_u16(f);

    fclose(f);
    return 0;
}

void indexer_print_summary(const ts_index_t *idx)
{
    printf("File size:     %.2f GB\n",
           idx->file_size / (1024.0 * 1024.0 * 1024.0));
    printf("Total packets: %lu\n", (unsigned long)idx->total_packets);
    printf("Indexed PIDs:  %d\n\n", idx->pid_count);

    for (int i = 0; i < idx->pid_count; i++) {
        const pid_index_t *p = &idx->pids[i];
        printf("PID 0x%04X (%s) — %d PES packets\n",
               p->pid, demuxer_stream_type_name(p->stream_type), p->count);

        if (p->count == 0)
            continue;

        /* Count frame types */
        int i_frames = 0, delta_frames = 0;
        for (int j = 0; j < p->count; j++) {
            if (p->entries[j].frame_type == PES_FRAME_I)
                i_frames++;
            else if (p->entries[j].frame_type == PES_FRAME_DELTA)
                delta_frames++;
        }

        printf("  Content: %s\n",
               pes_content_type_name(p->entries[0].content_type));

        if (i_frames > 0 || delta_frames > 0)
            printf("  I-frames: %d  Delta: %d\n", i_frames, delta_frames);

        /* Show first and last PTS */
        int64_t first_pts = -1, last_pts = -1;
        for (int j = 0; j < p->count; j++) {
            if (p->entries[j].pts >= 0) {
                if (first_pts < 0)
                    first_pts = p->entries[j].pts;
                last_pts = p->entries[j].pts;
            }
        }
        if (first_pts >= 0) {
            printf("  PTS range: %.3f — %.3f s\n",
                   first_pts / 90000.0, last_pts / 90000.0);
        }
        printf("\n");
    }
}
