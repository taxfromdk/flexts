#ifndef INDEXER_H
#define INDEXER_H

#include <stddef.h>
#include <stdint.h>
#include "../pes_classifier/pes_classifier.h"

/* Index entry for a single PES packet */
typedef struct {
    uint64_t            file_offset;   /* byte offset of first TS packet in file */
    uint64_t            file_end;      /* byte offset past last TS packet */
    size_t              pes_size;      /* total PES packet size */
    int64_t             pts;           /* PTS in 90kHz ticks, -1 if absent */
    pes_content_type_t  content_type;
    pes_frame_type_t    frame_type;
    int                 nalu_count;
} index_entry_t;

/* Per-PID index: sequential list of PES packets */
typedef struct {
    uint16_t        pid;
    uint8_t         stream_type;
    index_entry_t  *entries;
    int             count;
    int             capacity;
} pid_index_t;

/* Full index for a TS file */
typedef struct {
    pid_index_t    *pids;
    int             pid_count;
    uint64_t        file_size;
    uint64_t        total_packets;
} ts_index_t;

/*
 * Build an index for a TS file.
 * path is the file to index.
 * Returns a ts_index_t on success, or NULL on failure.
 */
ts_index_t *indexer_build(const char *path);

/* Free the index. */
void indexer_free(ts_index_t *idx);

/* Print a summary of the index to stdout. */
void indexer_print_summary(const ts_index_t *idx);

/*
 * Serialize the index to a file.
 * Format allows random access: fixed-size PID table at start,
 * fixed-size PES entries per PID. To look up PES packet N of a PID:
 *   1. Read PID table entry (13 bytes at offset 24 + pid*13)
 *   2. Compute entry offset = pid_data_offset + N * 40
 *   3. Read the 40-byte entry to get file_offset, file_end, etc.
 * Returns 0 on success, -1 on failure.
 */
int indexer_save(const ts_index_t *idx, const char *path);

/*
 * Deserialize an index from a file.
 * Returns a ts_index_t on success, or NULL on failure.
 */
ts_index_t *indexer_load(const char *path);

/*
 * Look up a single PES entry by PID and sequence number directly
 * from the index file, without loading the full index.
 * Returns 0 on success, -1 on failure.
 */
int indexer_lookup(const char *index_path, uint16_t pid, int seq,
                   index_entry_t *entry);

#endif
