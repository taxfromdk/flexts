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
#define DEFAULT_PES_RB  (1 * 1024 * 1024)

typedef struct {
    uint16_t program_number;
    uint16_t pmt_pid;
} pat_entry_t;

/* Per-PID PES accumulator */
typedef struct {
    uint16_t       pid;
    ringbuffer_t  *rb;
    int            synced;     /* have we seen a PES start? */
    size_t         pes_len;    /* expected PES packet length (0 = unbounded) */
    size_t         accumulated;/* bytes accumulated so far */
    int64_t        pts;        /* PTS for current PES, -1 if not present */
    uint8_t        cc;         /* expected continuity counter */
    int            cc_valid;   /* is cc initialized? */
} pes_accum_t;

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

    /* PID tracking — bitmap for 8192 possible PIDs */
    uint32_t          pid_seen[8192 / 32];

    /* PES accumulators for tracked PIDs */
    pes_accum_t      *accum;
    int               accum_count;
    size_t            pes_rb_capacity;

    /* Callbacks */
    demuxer_packet_cb  packet_cb;
    demuxer_stream_cb  stream_cb;
    demuxer_pid_cb     pid_cb;
    demuxer_pes_cb     pes_cb;
    void              *userdata;

    /* Stats */
    demuxer_stats_t    stats;
};

demuxer_t *demuxer_create(const demuxer_config_t *cfg)
{
    if (!cfg || cfg->rb_capacity == 0)
        return NULL;

    demuxer_t *dmx = calloc(1, sizeof(*dmx));
    if (!dmx)
        return NULL;

    dmx->rb = ringbuffer_create(cfg->rb_capacity);
    if (!dmx->rb) {
        free(dmx);
        return NULL;
    }

    dmx->pes_rb_capacity = cfg->pes_rb_capacity ? cfg->pes_rb_capacity : DEFAULT_PES_RB;
    dmx->packet_cb = cfg->packet_cb;
    dmx->stream_cb = cfg->stream_cb;
    dmx->pid_cb    = cfg->pid_cb;
    dmx->pes_cb    = cfg->pes_cb;
    dmx->userdata  = cfg->userdata;
    dmx->pat_version = -1;
    return dmx;
}

void demuxer_free(demuxer_t *dmx)
{
    if (dmx) {
        for (int i = 0; i < dmx->accum_count; i++)
            ringbuffer_free(dmx->accum[i].rb);
        free(dmx->accum);
        ringbuffer_free(dmx->rb);
        free(dmx);
    }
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

/* Find PES accumulator for a PID, or NULL */
static pes_accum_t *find_accum(demuxer_t *dmx, uint16_t pid)
{
    for (int i = 0; i < dmx->accum_count; i++) {
        if (dmx->accum[i].pid == pid)
            return &dmx->accum[i];
    }
    return NULL;
}

/* Create a PES accumulator for a PID */
static pes_accum_t *create_accum(demuxer_t *dmx, uint16_t pid)
{
    pes_accum_t *new = realloc(dmx->accum,
                               (dmx->accum_count + 1) * sizeof(pes_accum_t));
    if (!new)
        return NULL;
    dmx->accum = new;

    pes_accum_t *a = &dmx->accum[dmx->accum_count];
    memset(a, 0, sizeof(*a));
    a->pid = pid;
    a->rb = ringbuffer_create(dmx->pes_rb_capacity);
    if (!a->rb)
        return NULL;

    dmx->accum_count++;
    return a;
}

/* Get the payload start within a TS packet, returns NULL if no payload */
static const uint8_t *ts_payload(const uint8_t *pkt, int *payload_len)
{
    int afc = (pkt[3] >> 4) & 0x03;
    int offset = 4;

    if (afc == 0 || afc == 2) {
        *payload_len = 0;
        return NULL;
    }

    if (afc == 3) {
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

/* Deliver a completed PES packet from the accumulator */
static void deliver_pes(demuxer_t *dmx, pes_accum_t *a)
{
    size_t avail = ringbuffer_available(a->rb);
    if (avail == 0)
        return;

    uint8_t *buf = malloc(avail);
    if (!buf) {
        ringbuffer_reset(a->rb);
        return;
    }

    ringbuffer_read(a->rb, buf, avail);
    dmx->stats.pes_packets++;

    if (dmx->pes_cb)
        dmx->pes_cb(a->pid, buf, avail, a->pts, dmx->userdata);

    free(buf);
}

/* Feed TS payload into PES accumulator */
static void accum_feed(demuxer_t *dmx, pes_accum_t *a,
                       const uint8_t *pkt, const uint8_t *payload, int plen)
{
    int pusi = (pkt[1] >> 6) & 1;

    if (pusi) {
        /* Payload Unit Start — new PES packet begins here */

        /* Deliver previous PES if we had one */
        if (a->synced && ringbuffer_available(a->rb) > 0)
            deliver_pes(dmx, a);

        /* Reset for new PES */
        ringbuffer_reset(a->rb);
        a->accumulated = 0;

        /* Verify PES start code: 0x00 0x00 0x01 */
        if (plen < 6 || payload[0] != 0x00 || payload[1] != 0x00 ||
            payload[2] != 0x01) {
            a->synced = 0;
            return;
        }

        a->synced = 1;
        a->pts = -1;

        /* PES packet length (bytes 4-5), 0 means unbounded (video) */
        a->pes_len = (payload[4] << 8) | payload[5];
        if (a->pes_len > 0)
            a->pes_len += 6; /* include the 6-byte PES header */

        /* Extract PTS if present (optional PES header, bytes 6+) */
        if (plen >= 14) {
            int pts_dts_flags = (payload[7] >> 6) & 0x03;
            if (pts_dts_flags >= 2) {
                /* PTS present */
                a->pts = ((int64_t)(payload[9] & 0x0E) << 29) |
                         ((int64_t) payload[10]         << 22) |
                         ((int64_t)(payload[11] & 0xFE) << 14) |
                         ((int64_t) payload[12]         <<  7) |
                         ((int64_t)(payload[13] >> 1));
            }
        }
    }

    if (!a->synced) {
        /* Haven't seen a PES start yet — discard */
        dmx->stats.pes_discarded++;
        return;
    }

    /* Write payload into accumulator ringbuffer */
    size_t to_write = plen;
    if (a->pes_len > 0 && a->accumulated + to_write > a->pes_len)
        to_write = a->pes_len - a->accumulated;

    ringbuffer_write(a->rb, payload, to_write);
    a->accumulated += to_write;

    /* If we know the length and have it all, deliver */
    if (a->pes_len > 0 && a->accumulated >= a->pes_len) {
        deliver_pes(dmx, a);
        ringbuffer_reset(a->rb);
        a->accumulated = 0;
        a->synced = 0; /* wait for next PUSI */
    }
}

/* Parse PAT (PID 0) */
static void parse_pat(demuxer_t *dmx, const uint8_t *pkt)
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
            continue;

        if (dmx->program_count < MAX_PROGRAMS) {
            dmx->programs[dmx->program_count].program_number = prog_num;
            dmx->programs[dmx->program_count].pmt_pid = pid;
            dmx->program_count++;
        }

        int found = 0;
        for (int j = 0; j < dmx->pmt_pid_count; j++) {
            if (dmx->pmt_pids[j] == pid) { found = 1; break; }
        }
        if (!found && dmx->pmt_pid_count < MAX_PROGRAMS) {
            dmx->pmt_pids[dmx->pmt_pid_count++] = pid;
        }
    }
}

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

    int prog_info_len = ((p[10] & 0x0F) << 8) | p[11];

    int es_start = 12 + prog_info_len;
    int es_end = 3 + section_length - 4;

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

            int track = 0;
            if (dmx->stream_cb)
                track = dmx->stream_cb(s, dmx->userdata);

            if (track)
                create_accum(dmx, es_pid);
        }

        i += 5 + es_info_len;
    }
}

/* Process a single 188-byte packet */
static void process_packet(demuxer_t *dmx, const uint8_t *pkt)
{
    uint16_t pid = ((pkt[1] & 0x1F) << 8) | pkt[2];

    dmx->stats.total_packets++;

    /* Notify on first encounter of this PID */
    uint32_t word = pid / 32;
    uint32_t bit = 1u << (pid % 32);
    if (!(dmx->pid_seen[word] & bit)) {
        dmx->pid_seen[word] |= bit;
        if (dmx->pid_cb)
            dmx->pid_cb(pid, dmx->userdata);
    }

    if (dmx->packet_cb)
        dmx->packet_cb(pkt, pid, dmx->userdata);

    if (pid == PAT_PID)
        parse_pat(dmx, pkt);
    else if (is_pmt_pid(dmx, pid))
        parse_pmt(dmx, pkt, pid);

    /* Feed into PES accumulator if tracked */
    pes_accum_t *a = find_accum(dmx, pid);
    if (a) {
        int plen;
        const uint8_t *payload = ts_payload(pkt, &plen);
        if (payload && plen > 0)
            accum_feed(dmx, a, pkt, payload, plen);
    }
}

size_t demuxer_feed(demuxer_t *dmx, const void *data, size_t len)
{
    size_t consumed = ringbuffer_write(dmx->rb, data, len);
    dmx->stats.total_bytes += consumed;

    while (ringbuffer_available(dmx->rb) >= TS_PACKET_SIZE) {
        if (!dmx->synced) {
            size_t chunk;
            const uint8_t *p = ringbuffer_read_ptr(dmx->rb, &chunk);

            if (p[0] == TS_SYNC_BYTE) {
                if (ringbuffer_available(dmx->rb) > TS_PACKET_SIZE && chunk > TS_PACKET_SIZE) {
                    if (p[TS_PACKET_SIZE] == TS_SYNC_BYTE) {
                        dmx->synced = 1;
                    } else {
                        ringbuffer_commit_read(dmx->rb, 1);
                        dmx->stats.sync_bytes_skipped++;
                        continue;
                    }
                } else {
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

        uint8_t pkt[TS_PACKET_SIZE];
        size_t chunk;
        const uint8_t *p = ringbuffer_read_ptr(dmx->rb, &chunk);

        if (chunk >= TS_PACKET_SIZE) {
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
            ringbuffer_read(dmx->rb, pkt, TS_PACKET_SIZE);
            if (pkt[0] != TS_SYNC_BYTE) {
                dmx->synced = 0;
                dmx->stats.sync_losses++;
                continue;
            }
            process_packet(dmx, pkt);
        }
    }

    return consumed;
}
