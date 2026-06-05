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
 */
typedef void (*demuxer_stream_cb)(const demuxer_stream_info_t *info,
                                  void *userdata);

/* Create a demuxer with the given internal ring buffer capacity.
 * Returns NULL on failure. */
demuxer_t *demuxer_create(size_t rb_capacity);

/* Free the demuxer. */
void demuxer_free(demuxer_t *dmx);

/* Set callback for every TS packet. */
void demuxer_set_packet_cb(demuxer_t *dmx, demuxer_packet_cb cb,
                           void *userdata);

/* Set callback for newly discovered elementary streams. */
void demuxer_set_stream_cb(demuxer_t *dmx, demuxer_stream_cb cb,
                           void *userdata);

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
} demuxer_stats_t;

void demuxer_get_stats(const demuxer_t *dmx, demuxer_stats_t *stats);

/* Return the stream type as a human-readable string. */
const char *demuxer_stream_type_name(uint8_t stream_type);

#endif
