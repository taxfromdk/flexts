#include "pes_classifier.h"
#include <string.h>

/* Skip PES header to get to the elementary stream payload.
 * Returns pointer to ES data and sets *es_len. */
static const uint8_t *pes_es_payload(const uint8_t *data, size_t len,
                                     size_t *es_len)
{
    if (len < 9)
        return NULL;

    /* PES header: 3 bytes start code + 1 stream_id + 2 length + 2 flags + 1 header_data_length */
    size_t header_data_len = data[8];
    size_t header_total = 9 + header_data_len;

    if (header_total >= len)
        return NULL;

    *es_len = len - header_total;
    return data + header_total;
}

/* Find start codes (0x00 0x00 0x01) or Annex B start codes (0x00 0x00 0x00 0x01)
 * in H.264/H.265 bitstream and extract NALUs */
static int find_nalus(const uint8_t *es, size_t es_len,
                      pes_nalu_info_t *nalus, int max_nalus)
{
    int count = 0;
    size_t i = 0;

    while (i + 3 < es_len && count < max_nalus) {
        /* Look for start code */
        int sc_len = 0;
        if (i + 3 < es_len && es[i] == 0 && es[i+1] == 0 && es[i+2] == 1) {
            sc_len = 3;
        } else if (i + 4 <= es_len && es[i] == 0 && es[i+1] == 0 &&
                   es[i+2] == 0 && es[i+3] == 1) {
            sc_len = 4;
        }

        if (sc_len == 0) {
            i++;
            continue;
        }

        size_t nalu_start = i + sc_len;
        if (nalu_start >= es_len)
            break;

        /* Find next start code to determine NALU size */
        size_t nalu_end = es_len;
        for (size_t j = nalu_start + 1; j + 2 < es_len; j++) {
            if (es[j] == 0 && es[j+1] == 0 &&
                (es[j+2] == 1 || (j + 3 < es_len && es[j+2] == 0 && es[j+3] == 1))) {
                nalu_end = j;
                break;
            }
        }

        nalus[count].type = es[nalu_start];
        nalus[count].offset = nalu_start;
        nalus[count].size = nalu_end - nalu_start;
        count++;

        i = nalu_end;
    }

    return count;
}

/* Classify H.264 NALUs to determine frame type */
static pes_frame_type_t classify_h264_frame(const pes_nalu_info_t *nalus,
                                            int nalu_count)
{
    for (int i = 0; i < nalu_count; i++) {
        uint8_t nal_type = nalus[i].type & 0x1F;
        switch (nal_type) {
        case 5:  /* IDR slice */
            return PES_FRAME_I;
        case 1:  /* Non-IDR slice */
            return PES_FRAME_DELTA;
        }
    }
    return PES_FRAME_UNKNOWN;
}

/* Classify H.265 NALUs to determine frame type */
static pes_frame_type_t classify_h265_frame(const pes_nalu_info_t *nalus,
                                            int nalu_count)
{
    for (int i = 0; i < nalu_count; i++) {
        uint8_t nal_type = (nalus[i].type >> 1) & 0x3F;
        switch (nal_type) {
        case 19: /* IDR_W_RADL */
        case 20: /* IDR_N_LP */
        case 16: /* BLA_W_LP */
        case 17: /* BLA_W_RADL */
        case 18: /* BLA_N_LP */
        case 21: /* CRA_NUT */
            return PES_FRAME_I;
        case 0:  /* TRAIL_N */
        case 1:  /* TRAIL_R */
        case 2:  /* TSA_N */
        case 3:  /* TSA_R */
        case 4:  /* STSA_N */
        case 5:  /* STSA_R */
        case 6:  /* RADL_N */
        case 7:  /* RADL_R */
        case 8:  /* RASL_N */
        case 9:  /* RASL_R */
            return PES_FRAME_DELTA;
        }
    }
    return PES_FRAME_UNKNOWN;
}

void pes_classify(const uint8_t *data, size_t len, uint8_t stream_type,
                  pes_classify_result_t *result)
{
    memset(result, 0, sizeof(*result));

    /* Map stream type to content type */
    switch (stream_type) {
    case 0x1B:
        result->content_type = PES_CONTENT_H264_VIDEO;
        break;
    case 0x24:
        result->content_type = PES_CONTENT_H265_VIDEO;
        break;
    case 0x02:
        result->content_type = PES_CONTENT_MPEG2_VIDEO;
        break;
    case 0x0F:
        result->content_type = PES_CONTENT_AAC_AUDIO;
        return; /* no NALU parsing for audio */
    case 0x03:
    case 0x04:
        result->content_type = PES_CONTENT_MPEG_AUDIO;
        return;
    case 0x81:
        result->content_type = PES_CONTENT_AC3_AUDIO;
        return;
    case 0x06:
        result->content_type = PES_CONTENT_PRIVATE_DATA;
        return;
    default:
        result->content_type = PES_CONTENT_UNKNOWN;
        return;
    }

    /* For video types, parse NALUs */
    size_t es_len;
    const uint8_t *es = pes_es_payload(data, len, &es_len);
    if (!es || es_len == 0)
        return;

    result->nalu_count = find_nalus(es, es_len, result->nalus, PES_MAX_NALUS);

    if (result->content_type == PES_CONTENT_H264_VIDEO)
        result->frame_type = classify_h264_frame(result->nalus, result->nalu_count);
    else if (result->content_type == PES_CONTENT_H265_VIDEO)
        result->frame_type = classify_h265_frame(result->nalus, result->nalu_count);
}

const char *pes_content_type_name(pes_content_type_t type)
{
    switch (type) {
    case PES_CONTENT_UNKNOWN:      return "Unknown";
    case PES_CONTENT_H264_VIDEO:   return "H.264 Video";
    case PES_CONTENT_H265_VIDEO:   return "H.265 Video";
    case PES_CONTENT_MPEG2_VIDEO:  return "MPEG-2 Video";
    case PES_CONTENT_AAC_AUDIO:    return "AAC Audio";
    case PES_CONTENT_MPEG_AUDIO:   return "MPEG Audio";
    case PES_CONTENT_AC3_AUDIO:    return "AC-3 Audio";
    case PES_CONTENT_PRIVATE_DATA: return "Private Data";
    default:                       return "Unknown";
    }
}

const char *pes_frame_type_name(pes_frame_type_t type)
{
    switch (type) {
    case PES_FRAME_UNKNOWN: return "Unknown";
    case PES_FRAME_I:       return "I-frame";
    case PES_FRAME_DELTA:   return "Delta";
    default:                return "Unknown";
    }
}
