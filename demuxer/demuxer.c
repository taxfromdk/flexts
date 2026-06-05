#include "demuxer.h"
#include "../ringbuffer/ringbuffer.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

#define TS_PACKET_SIZE  188
#define TS_SYNC_BYTE    0x47
#define PAT_PID         0x0000
#define MAX_PROGRAMS    32
#define MAX_STREAMS     64

typedef struct {
    uint16_t program_number;
    uint16_t pmt_pid;
} pat_entry_t;

struct demuxer {
    ringbuffer_t *rb;
    int           synced;

    /* PAT state */
    pat_entry_t   programs[MAX_PROGRAMS];
    int           program_count;
    int           pat_version;  /* -1 = not yet received */

    /* Known PMT PIDs */
    uint16_t      pmt_pids[MAX_PROGRAMS];
    int           pmt_pid_count;

    /* Discovered elementary streams */
    demuxer_stream_info_t streams[MAX_STREAMS];
    int                   stream_count;

    /* Callbacks */
    demuxer_packet_cb  packet_cb;
    void              *packet_ud;
    demuxer_stream_cb  stream_cb;
    void              *stream_ud;

    /* Stats */
    demuxer_stats_t    stats;
};

demuxer_t *demuxer_create(size_t rb_capacity)
{
    demuxer_t *dmx = calloc(1, sizeof(*dmx));
    if (!dmx)
        return NULL;

    dmx->rb = ringbuffer_create(rb_capacity);
    if (!dmx->rb) {
        free(dmx);
        return NULL;
    }

    dmx->pat_version = -1;
    return dmx;
}

void demuxer_free(demuxer_t *dmx)
{
    if (dmx) {
        ringbuffer_free(dmx->rb);
        free(dmx);
    }
}

void demuxer_set_packet_cb(demuxer_t *dmx, demuxer_packet_cb cb, void *ud)
{
    dmx->packet_cb = cb;
    dmx->packet_ud = ud;
}

void demuxer_set_stream_cb(demuxer_t *dmx, demuxer_stream_cb cb, void *ud)
{
    dmx->stream_cb = cb;
    dmx->stream_ud = ud;
}

void demuxer_get_stats(const demuxer_t *dmx, demuxer_stats_t *stats)
{
    *stats = dmx->stats;
}

const char *demuxer_stream_type_name(uint8_t stream_type)
{
    switch (stream_type) {
    case 0x01: return "MPEG-1 Video";
    case 0x02: return "MPEG-2 Video";
    case 0x03: return "MPEG-1 Audio";
    case 0x04: return "MPEG-2 Audio";
    case 0x06: return "PES private data";
    case 0x0F: return "AAC Audio";
    case 0x11: return "AAC-LATM Audio";
    case 0x1B: return "H.264/AVC Video";
    case 0x24: return "H.265/HEVC Video";
    case 0x81: return "AC-3 Audio";
    case 0x87: return "E-AC-3 Audio";
    default:   return "Unknown";
    }
}

/* Check if a PID is a known PMT PID */
static int is_pmt_pid(const demuxer_t *dmx, uint16_t pid)
{
    for (int i = 0; i < dmx->pmt_pid_count; i++) {
        if (dmx->pmt_pids[i] == pid)
            return 1;
    }
    return 0;
}

/* Check if we already know about a stream on this PID */
static int stream_known(const demuxer_t *dmx, uint16_t pid)
{
    for (int i = 0; i < dmx->stream_count; i++) {
        if (dmx->streams[i].pid == pid)
            return 1;
    }
    return 0;
}

/* Get the payload start within a TS packet, returns NULL if no payload */
static const uint8_t *ts_payload(const uint8_t *pkt, int *payload_len)
{
    int afc = (pkt[3] >> 4) & 0x03;
    int offset = 4;

    if (afc == 0 || afc == 2) {
        /* No payload */
        *payload_len = 0;
        return NULL;
    }

    if (afc == 3) {
        /* Adaptation field + payload */
        int af_len = pkt[4];
        offset = 5 + af_len;
    }

    if (offset >= TS_PACKET_SIZE) {
        *payload_len = 0;
        return NULL;
    }

    *payload_len = TS_PACKET_SIZE - offset;
    return pkt + offset;
}

/* Parse PAT (PID 0) */
static void parse_pat(demuxer_t *dmx, const uint8_t *pkt)
{
    int pusi = (pkt[1] >> 6) & 1;
    int plen;
    const uint8_t *payload = ts_payload(pkt, &plen);
    if (!payload || plen < 1)
        return;

    /* Only handle single-packet PATs starting here */
    if (!pusi)
        return;

    /* Skip pointer field */
    int pointer = payload[0];
    const uint8_t *p = payload + 1 + pointer;
    int remaining = plen - 1 - pointer;

    if (remaining < 8)
        return;

    uint8_t table_id = p[0];
    if (table_id != 0x00)
        return;

    int section_length = ((p[1] & 0x0F) << 8) | p[2];
    int version = (p[5] >> 1) & 0x1F;
    int current_next = p[5] & 0x01;

    if (!current_next)
        return;
    if (version == dmx->pat_version)
        return;

    dmx->pat_version = version;

    /* Entries start at p+8, end at p+3+section_length-4 (exclude CRC) */
    int entries_start = 8;
    int entries_end = 3 + section_length - 4;

    if (entries_end > remaining)
        entries_end = remaining;

    dmx->program_count = 0;
    dmx->pmt_pid_count = 0;

    for (int i = entries_start; i + 3 < entries_end; i += 4) {
        uint16_t prog_num = (p[i] << 8) | p[i + 1];
        uint16_t pid = ((p[i + 2] & 0x1F) << 8) | p[i + 3];

        if (prog_num == 0)
            continue; /* NIT PID, skip */

        if (dmx->program_count < MAX_PROGRAMS) {
            dmx->programs[dmx->program_count].program_number = prog_num;
            dmx->programs[dmx->program_count].pmt_pid = pid;
            dmx->program_count++;
        }

        /* Register as PMT PID if not already known */
        int found = 0;
        for (int j = 0; j < dmx->pmt_pid_count; j++) {
            if (dmx->pmt_pids[j] == pid) { found = 1; break; }
        }
        if (!found && dmx->pmt_pid_count < MAX_PROGRAMS) {
            dmx->pmt_pids[dmx->pmt_pid_count++] = pid;
        }
    }
}

/* Find program number for a given PMT PID */
static uint16_t program_for_pmt(const demuxer_t *dmx, uint16_t pmt_pid)
{
    for (int i = 0; i < dmx->program_count; i++) {
        if (dmx->programs[i].pmt_pid == pmt_pid)
            return dmx->programs[i].program_number;
    }
    return 0;
}

/* Parse PMT */
static void parse_pmt(demuxer_t *dmx, const uint8_t *pkt, uint16_t pid)
{
    int pusi = (pkt[1] >> 6) & 1;
    int plen;
    const uint8_t *payload = ts_payload(pkt, &plen);
    if (!payload || plen < 1)
        return;

    if (!pusi)
        return;

    int pointer = payload[0];
    const uint8_t *p = payload + 1 + pointer;
    int remaining = plen - 1 - pointer;

    if (remaining < 12)
        return;

    uint8_t table_id = p[0];
    if (table_id != 0x02)
        return;

    int section_length = ((p[1] & 0x0F) << 8) | p[2];
    int current_next = p[5] & 0x01;
    if (!current_next)
        return;

    /* program_info_length */
    int prog_info_len = ((p[10] & 0x0F) << 8) | p[11];

    int es_start = 12 + prog_info_len;
    int es_end = 3 + section_length - 4; /* exclude CRC */

    if (es_end > remaining)
        es_end = remaining;

    uint16_t prog_num = program_for_pmt(dmx, pid);

    int i = es_start;
    while (i + 4 < es_end) {
        uint8_t stream_type = p[i];
        uint16_t es_pid = ((p[i + 1] & 0x1F) << 8) | p[i + 2];
        int es_info_len = ((p[i + 3] & 0x0F) << 8) | p[i + 4];

        if (!stream_known(dmx, es_pid) && dmx->stream_count < MAX_STREAMS) {
            demuxer_stream_info_t *s = &dmx->streams[dmx->stream_count++];
            s->pid = es_pid;
            s->stream_type = stream_type;
            s->program_number = prog_num;

            if (dmx->stream_cb)
                dmx->stream_cb(s, dmx->stream_ud);
        }

        i += 5 + es_info_len;
    }
}

/* Process a single 188-byte packet */
static void process_packet(demuxer_t *dmx, const uint8_t *pkt)
{
    uint16_t pid = ((pkt[1] & 0x1F) << 8) | pkt[2];

    dmx->stats.total_packets++;

    if (dmx->packet_cb)
        dmx->packet_cb(pkt, pid, dmx->packet_ud);

    if (pid == PAT_PID)
        parse_pat(dmx, pkt);
    else if (is_pmt_pid(dmx, pid))
        parse_pmt(dmx, pkt, pid);
}

size_t demuxer_feed(demuxer_t *dmx, const void *data, size_t len)
{
    size_t consumed = ringbuffer_write(dmx->rb, data, len);
    dmx->stats.total_bytes += consumed;

    while (ringbuffer_available(dmx->rb) >= TS_PACKET_SIZE) {
        if (!dmx->synced) {
            /* Scan for sync byte */
            size_t chunk;
            const uint8_t *p = ringbuffer_read_ptr(dmx->rb, &chunk);

            if (p[0] == TS_SYNC_BYTE) {
                /* Check if we can verify with next packet's sync byte */
                if (ringbuffer_available(dmx->rb) > TS_PACKET_SIZE && chunk > TS_PACKET_SIZE) {
                    if (p[TS_PACKET_SIZE] == TS_SYNC_BYTE) {
                        dmx->synced = 1;
                    } else {
                        /* False sync, skip this byte */
                        ringbuffer_commit_read(dmx->rb, 1);
                        dmx->stats.sync_bytes_skipped++;
                        continue;
                    }
                } else {
                    /* Can't verify, trust it */
                    dmx->synced = 1;
                }
            } else {
                ringbuffer_commit_read(dmx->rb, 1);
                dmx->stats.sync_bytes_skipped++;
                continue;
            }
        }

        if (ringbuffer_available(dmx->rb) < TS_PACKET_SIZE)
            break;

        /* Read one TS packet */
        uint8_t pkt[TS_PACKET_SIZE];
        size_t chunk;
        const uint8_t *p = ringbuffer_read_ptr(dmx->rb, &chunk);

        if (chunk >= TS_PACKET_SIZE) {
            /* Fast path: contiguous */
            if (p[0] != TS_SYNC_BYTE) {
                dmx->synced = 0;
                dmx->stats.sync_losses++;
                ringbuffer_commit_read(dmx->rb, 1);
                dmx->stats.sync_bytes_skipped++;
                continue;
            }
            process_packet(dmx, p);
            ringbuffer_commit_read(dmx->rb, TS_PACKET_SIZE);
        } else {
            /* Slow path: wraps around, copy out */
            ringbuffer_read(dmx->rb, pkt, TS_PACKET_SIZE);
            if (pkt[0] != TS_SYNC_BYTE) {
                /* Lost sync — we already consumed the bytes, so just mark
                 * loss and the next iteration will re-sync. We lose up to
                 * one packet worth of data here, which is acceptable. */
                dmx->synced = 0;
                dmx->stats.sync_losses++;
                continue;
            }
            process_packet(dmx, pkt);
        }
    }

    return consumed;
}
