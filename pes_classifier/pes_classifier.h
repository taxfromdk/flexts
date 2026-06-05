#ifndef PES_CLASSIFIER_H
#define PES_CLASSIFIER_H

#include <stddef.h>
#include <stdint.h>

/* Content type of the PES payload */
typedef enum {
    PES_CONTENT_UNKNOWN = 0,
    PES_CONTENT_H264_VIDEO,
    PES_CONTENT_H265_VIDEO,
    PES_CONTENT_MPEG2_VIDEO,
    PES_CONTENT_AAC_AUDIO,
    PES_CONTENT_MPEG_AUDIO,
    PES_CONTENT_AC3_AUDIO,
    PES_CONTENT_PRIVATE_DATA,
} pes_content_type_t;

/* Frame type for video */
typedef enum {
    PES_FRAME_UNKNOWN = 0,
    PES_FRAME_I,       /* Intra / keyframe */
    PES_FRAME_DELTA,   /* P or B frame */
} pes_frame_type_t;

/* NALU info (for H.264/H.265) */
#define PES_MAX_NALUS  64

typedef struct {
    uint8_t  type;     /* NALU type byte */
    size_t   offset;   /* offset within PES payload */
    size_t   size;     /* size of the NALU */
} pes_nalu_info_t;

/* Result of classifying a PES packet */
typedef struct {
    pes_content_type_t content_type;
    pes_frame_type_t   frame_type;

    /* NALU details (video only) */
    pes_nalu_info_t    nalus[PES_MAX_NALUS];
    int                nalu_count;
} pes_classify_result_t;

/*
 * Classify a PES packet payload.
 * data points to the full PES packet (including PES header).
 * len is the total PES packet length.
 * stream_type is the MPEG-TS stream type from the PMT.
 * Result is written to *result.
 */
void pes_classify(const uint8_t *data, size_t len, uint8_t stream_type,
                  pes_classify_result_t *result);

/* Return human-readable name for content type */
const char *pes_content_type_name(pes_content_type_t type);

/* Return human-readable name for frame type */
const char *pes_frame_type_name(pes_frame_type_t type);

#endif
