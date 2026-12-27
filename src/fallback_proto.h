#ifndef NIRO_FALLBACK_PROTO_H
#define NIRO_FALLBACK_PROTO_H

#include <stdint.h>

#define FB_PROTO_MAGIC 0x4E464231u /* "NFB1" */

typedef enum FbCmd {
    FB_CMD_QUIT            = 0,
    FB_CMD_OPEN            = 1,
    FB_CMD_CLOSE           = 2,
    FB_CMD_PAGE_BOUNDS     = 3,
    FB_CMD_RENDER_BAND     = 4,
    FB_CMD_RENDER_THUMB    = 5,
    FB_CMD_EXTRACT_TEXT    = 6,
    FB_CMD_LOAD_LINKS      = 7,
    FB_CMD_LOAD_OUTLINE    = 8,
    FB_CMD_CREATE_ENC_TEST = 9,
    FB_CMD_TRIM            = 10,
    FB_CMD_MEM_INFO        = 11
} FbCmd;

typedef struct FbReqHdr {
    uint32_t magic;
    uint32_t cmd;
    uint32_t payload_len;
    int32_t  page_index;
    int32_t  a; /* rot_steps / view_w / max_w / auto_crop */
    int32_t  b; /* theme / view_h / max_h / match_case */
    int32_t  c; /* band_y / flag */
    int32_t  d; /* band_h / flag */
    float    f0; /* px_per_pt or px0 */
    float    f1; /* py0 or margin */
    uint64_t handle_val; /* inherited file handle or shm handle */
} FbReqHdr;

typedef struct FbRespHdr {
    uint32_t magic;
    int32_t  status; /* 0=ok, -1=err, -2=needs_password */
    uint32_t payload_len;
    int32_t  a; /* page_count / out_w / char_count / live_kb */
    int32_t  b; /* out_h / link_count / node_count / peak_kb */
    float    f0; /* x0 / p0_w */
    float    f1; /* y0 / p0_h */
    float    f2; /* x1 */
    float    f3; /* y1 */
} FbRespHdr;

typedef struct FbTextChar {
    uint32_t cp;
    float x0, y0, x1, y1;
    uint8_t newline_after;
    uint8_t pad[3];
} FbTextChar;

typedef struct FbLinkRec {
    float x0, y0, x1, y1;
    int32_t is_internal;
    int32_t target_page;
    char uri[512];
} FbLinkRec;

/* Serialized outline node header followed by UTF-16LE title bytes (title_chars * 2) */
typedef struct FbOutlineRec {
    int32_t page_index;
    uint16_t depth;
    uint16_t title_chars;
} FbOutlineRec;

#endif /* NIRO_FALLBACK_PROTO_H */
