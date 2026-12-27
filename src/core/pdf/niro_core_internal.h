#ifndef NIRO_CORE_INTERNAL_H
#define NIRO_CORE_INTERNAL_H

#include "niro_core.h"
#include "zlib.h"

/* Compact 8-byte XRef entry layout (uint64_t):
 *   type = entry & 3
 *     0: free
 *     1: uncompressed object at file byte offset = (entry >> 2)
 *     2: compressed object inside ObjStm = (entry >> 24), index = ((entry >> 2) & 0x3FFFFFULL)
 */
#define XREF_TYPE_MASK  3ULL
#define XREF_FREE       0ULL
#define XREF_OFFSET     1ULL
#define XREF_OBJSTM     2ULL

#define OBJSTM_CACHE_SLOTS 2
#define MAX_RECURSION_DEPTH 16

typedef struct ObjStmSlot {
    uint32_t obj_num;
    uint32_t first;
    uint32_t count;
    uint32_t last_use;
    NiroBuf data;
    uint32_t *obj_ids;
    uint32_t *obj_offs;
} ObjStmSlot;

typedef struct PageObjHashSlot {
    uint32_t obj_num; /* 0 = empty */
    int32_t page_index;
} PageObjHashSlot;

typedef struct NiroPageLabelRange {
    int32_t start_page;
    int32_t start_num;
    char style;      /* 0=none, 'D', 'R', 'r', 'A', 'a' */
    char prefix[24]; /* UTF-8 prefix */
} NiroPageLabelRange;

struct NiroCoreDoc {
    wchar_t path_w[MAX_PATH * 2];
    HANDLE h_file;
    HANDLE h_map;
    const uint8_t *base;
    size_t file_size;

    uint64_t *xref;
    uint32_t xref_count;
    uint32_t root_obj;
    bool is_encrypted;
    bool has_xfa;
    bool has_sig;

    NiroPageInfo *pages;
    int32_t page_count;
    int32_t page_cap;

    NiroPageLabelRange *label_ranges; /* NULL when PDF has no /PageLabels (0 bytes!) */
    int32_t label_range_count;

    PageObjHashSlot *page_hash;
    uint32_t page_hash_mask;

    CRITICAL_SECTION objstm_cs;
    ObjStmSlot objstm_cache[OBJSTM_CACHE_SLOTS];
    uint32_t objstm_tick;
};

/* Shared inline character predicates */
static inline bool is_pdf_ws(uint8_t c) {
    return c == 0 || c == '\t' || c == '\n' || c == '\f' || c == '\r' || c == ' ';
}
static inline int hex_val(uint8_t c) {
    if (c >= '0' && c <= '9') return (int)(c - '0');
    if (c >= 'a' && c <= 'f') return (int)(c - 'a' + 10);
    if (c >= 'A' && c <= 'F') return (int)(c - 'A' + 10);
    return -1;
}

/* Internal helpers shared across src/core/pdf/ */
bool niro_stream_inflate_z(const uint8_t *src, size_t src_len, NiroBuf *out, NiroInflateCtx *ic);
bool niro_stream_apply_predictor(NiroBuf *buf, int predictor, int cols, int colors, int bpc);
bool niro_stream_decode_ascii_hex(const uint8_t *src, size_t len, NiroBuf *out);
bool niro_stream_decode_ascii85(const uint8_t *src, size_t len, NiroBuf *out);
bool niro_stream_decode_lzw(const uint8_t *src, size_t len, NiroBuf *out, int early_change);
bool niro_stream_decode_ccitt_g4(const uint8_t *src, size_t len, int cols, int rows, bool black_is_1, NiroBuf *out);

bool niro_xref_find_startxref(const uint8_t *base, size_t size, uint64_t *out_off);
bool niro_xref_parse_classic(NiroCoreDoc *doc, uint64_t offset, int depth);
bool niro_xref_parse_stream(NiroCoreDoc *doc, uint64_t offset, int depth);
bool niro_xref_extract_stream(NiroSpan obj_body, const uint8_t *file_base, size_t file_size,
                              NiroSpan *out_dict, NiroSpan *out_raw);

#endif /* NIRO_CORE_INTERNAL_H */