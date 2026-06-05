#ifndef DEMUXER_H
#define DEMUXER_H

#include <stddef.h>
#include <stdint.h>

typedef struct demuxer demuxer_t;

/* Common stream types (ISO 13818-1 Table 2-36) */
#define STREAM_TYPE_MPEG1_VIDEO  0x01
#define STREAM_TYPE_MPEG2_VIDEO  0x02
#define STREAM_TYPE_MPEG1_AUDIO  0x03
#define STREAM_TYPE_MPEG2_AUDIO  0x04
#define STREAM_TYPE_AAC          0x0F
#define STREAM_TYPE_H264         0x1B
#define STREAM_TYPE_H265         0x24
#define STREAM_TYPE_AC3          0x81

/* Info about a discovered elementary stream */
typedef struct {
    uint16_t pid;
    uint8_t  stream_type;
    uint16_t program_number;
} demuxer_stream_info_t;

/*
 * Callback: fired for each complete 188-byte TS packet.
 * pkt points to 188 bytes. pid is pre-parsed for convenience.
 */
typedef void (*demuxer_packet_cb)(const uint8_t *pkt, uint16_t pid,
                                  void *userdata);

/*
 * Callback: fired when a new elementary stream is discovered via PAT/PMT.
 * Return 1 to have the demuxer accumulate this PID's data and assemble
 * PES packets. Return 0 to ignore.
 */
typedef int (*demuxer_stream_cb)(const demuxer_stream_info_t *info,
                                 void *userdata);

/*
 * Callback: fired the first time a PID is encountered in the stream.
 */
typedef void (*demuxer_pid_cb)(uint16_t pid, void *userdata);

/*
 * Callback: fired when a complete PES packet has been assembled.
 * data points to the full PES packet (including PES header).
 * len is the total length. pid identifies the stream.
 * pts is the presentation timestamp in 90kHz ticks, or -1 if not present.
 */
typedef void (*demuxer_pes_cb)(uint16_t pid, const uint8_t *data,
                               size_t len, int64_t pts, void *userdata);

/* Configuration passed to demuxer_create. All callbacks are registered here. */
typedef struct {
    size_t           rb_capacity;     /* internal ring buffer size in bytes */
    size_t           pes_rb_capacity; /* ring buffer size per tracked PID (0 = 1MB default) */
    demuxer_packet_cb packet_cb;      /* called for each TS packet (may be NULL) */
    demuxer_stream_cb stream_cb;      /* called on new elementary stream; return 1 to track (may be NULL) */
    demuxer_pid_cb    pid_cb;         /* called on first encounter of a PID (may be NULL) */
    demuxer_pes_cb    pes_cb;         /* called when a full PES packet is assembled (may be NULL) */
    void             *userdata;       /* passed to all callbacks */
} demuxer_config_t;

/* Create a demuxer. All callbacks are registered via the config.
 * Returns NULL on failure. */
demuxer_t *demuxer_create(const demuxer_config_t *cfg);

/* Free the demuxer. */
void demuxer_free(demuxer_t *dmx);

/*
 * Feed raw data into the demuxer. Buffers internally, finds sync,
 * parses packets, and invokes callbacks.
 * Returns the number of bytes consumed.
 */
size_t demuxer_feed(demuxer_t *dmx, const void *data, size_t len);

/* Demuxer statistics */
typedef struct {
    uint64_t total_bytes;
    uint64_t total_packets;
    uint64_t sync_losses;
    uint64_t sync_bytes_skipped;
    uint64_t pes_packets;
    uint64_t pes_discarded;
} demuxer_stats_t;

void demuxer_get_stats(const demuxer_t *dmx, demuxer_stats_t *stats);

/* Return the stream type as a human-readable string. */
const char *demuxer_stream_type_name(uint8_t stream_type);

#endif
