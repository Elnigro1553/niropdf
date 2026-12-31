#ifndef NIRO_CORE_H
#define NIRO_CORE_H

#include "common.h"

/* Compact reusable byte buffer (caller owns and reuses across pages).
 * If `heap` is non-NULL, all allocations route through that private Win32 Heap. */
typedef struct NiroBuf {
    uint8_t *data;
    size_t len;
    size_t cap;
    HANDLE heap;
} NiroBuf;

static inline void niro_buf_init_heap(NiroBuf *b, HANDLE heap) {
    if (!b) return;
    b->data = NULL;
    b->len = 0;
    b->cap = 0;
    b->heap = heap;
}
static inline void niro_buf_reset(NiroBuf *b) { if (b) b->len = 0; }
static inline void niro_buf_free(NiroBuf *b) {
    if (!b) return;
    if (b->data) {
        if (b->heap) HeapFree(b->heap, 0, b->data);
        else free(b->data);
    }
    b->data = NULL;
    b->len = 0;
    b->cap = 0;
}
bool niro_buf_reserve(NiroBuf *b, size_t need);
bool niro_buf_append(NiroBuf *b, const void *src, size_t n);

/* Reusable zlib inflate context (avoids repeated ~72 KB inflateInit/inflateEnd LFH churn) */
typedef struct NiroInflateCtx NiroInflateCtx;
NiroInflateCtx *niro_inflate_ctx_create(HANDLE heap); /* heap may be NULL */
void niro_inflate_ctx_destroy(NiroInflateCtx *ic);

/* Zero-copy slice into mmap'd PDF or scratch buffer */
typedef struct NiroSpan {
    const uint8_t *ptr;
    size_t len;
} NiroSpan;

typedef struct NiroRectF {
    float x0, y0, x1, y1;
} NiroRectF;

typedef struct NiroPageInfo {
    uint32_t obj_num;
    NiroRectF media_box;
    NiroRectF crop_box;
    int32_t rotate; /* normalized 0, 90, 180, 270 */
} NiroPageInfo;

typedef struct NiroCoreLink {
    NiroRectF rect;      /* MuPDF top-down page coords relative to crop_box */
    bool is_internal;
    int32_t target_page; /* 0-based page index if internal */
    char uri[512];
} NiroCoreLink;

typedef struct NiroCoreDoc NiroCoreDoc;

/* Open PDF via read-only memory mapping + 8-byte/object compact XRef.
 * Returns NULL if file is invalid, 0-byte, corrupt, or unparseable.
 * Sets *out_encrypted = true if /Encrypt exists in trailer (caller should route to fallback). */
NiroCoreDoc *niro_core_open(const wchar_t *path_w, bool *out_encrypted);
void niro_core_close(NiroCoreDoc *doc);
void niro_core_trim_caches(NiroCoreDoc *doc);

typedef struct NiroSigMeta {
    int64_t br[4];
    wchar_t reason[128];
    wchar_t location[128];
    wchar_t date[48];
} NiroSigMeta;

bool niro_core_is_encrypted(const NiroCoreDoc *doc);
bool niro_core_has_xfa(const NiroCoreDoc *doc);
bool niro_core_has_sig(const NiroCoreDoc *doc);
int32_t niro_core_count_sigs(const NiroCoreDoc *doc);
bool niro_core_get_sig_at(const NiroCoreDoc *doc, int32_t idx, NiroSigMeta *out_meta, NiroBuf *out_der);
bool niro_core_get_first_sig(const NiroCoreDoc *doc, int64_t out_br[4], NiroBuf *out_der);
const wchar_t *niro_core_path(const NiroCoreDoc *doc);
uint64_t niro_core_file_size(const NiroCoreDoc *doc);
uint32_t niro_core_xref_count(const NiroCoreDoc *doc);
size_t niro_core_xref_bytes(const NiroCoreDoc *doc);
int32_t niro_core_page_count(const NiroCoreDoc *doc);
int32_t niro_core_find_page_index(const NiroCoreDoc *doc, uint32_t page_obj_num);

/* Thread-safe page geometry & inherited resource lookups */
bool niro_core_get_page_info(const NiroCoreDoc *doc, int32_t page_index, NiroPageInfo *out);
bool niro_core_get_page_size(const NiroCoreDoc *doc, int32_t page_index, float *out_w, float *out_h);

/* Thread-safe object resolution (direct or inside /ObjStm).
 * Returns body span (between `N G obj` and `endobj`).
 * If resolved from an /ObjStm, data is copied into `scratch` so it remains valid after unlock. */
bool niro_core_get_obj(const NiroCoreDoc *doc, uint32_t obj_num, NiroBuf *scratch, NiroSpan *out_body);

/* If `val` starts with an indirect ref `N G R`, resolves it into `scratch` and returns true.
 * Otherwise sets `*out_val = val` and returns true if non-empty. */
bool niro_core_resolve_val(const NiroCoreDoc *doc, NiroSpan val, NiroBuf *scratch, NiroSpan *out_val);

/* Stream reading & decompression (handles FlateDecode + PNG/TIFF predictors + ASCIIHexDecode + ASCII85Decode).
 * Returns raw stream bytes if uncompressed or decompressed bytes in `out_buf`.
 * Sets *out_filter_span if caller wants raw bytes (e.g. DCTDecode JPEG). */
bool niro_core_read_stream(
    const NiroCoreDoc *doc,
    NiroSpan obj_body,
    NiroSpan *out_dict,
    NiroSpan *out_raw_stream,
    NiroSpan *out_filter);

bool niro_core_decompress_stream(
    const NiroCoreDoc *doc,
    NiroSpan dict,
    NiroSpan raw_stream,
    NiroBuf *out_buf);

bool niro_core_decompress_stream_z(
    const NiroCoreDoc *doc,
    NiroSpan dict,
    NiroSpan raw_stream,
    NiroBuf *out_buf,
    NiroInflateCtx *ic);

/* Low-level zero-copy PDF parser helpers (used by niro_search & niro_render) */
NiroSpan niro_pdf_skip_ws(NiroSpan s);
bool niro_pdf_parse_name(NiroSpan s, char *out, size_t cap, NiroSpan *rest);
bool niro_pdf_parse_number(NiroSpan s, double *out, NiroSpan *rest);
bool niro_pdf_parse_int(NiroSpan s, int64_t *out, NiroSpan *rest);
bool niro_pdf_parse_ref(NiroSpan s, uint32_t *out_obj, uint32_t *out_gen, NiroSpan *rest);
bool niro_pdf_parse_string(NiroSpan s, NiroBuf *out, NiroSpan *rest);
bool niro_pdf_parse_hex_string(NiroSpan s, NiroBuf *out, NiroSpan *rest);
NiroSpan niro_pdf_skip_value(NiroSpan s);
bool niro_pdf_dict_get(NiroSpan dict, const char *key, NiroSpan *out_val);
bool niro_pdf_array_next(NiroSpan *arr_cursor, NiroSpan *out_elem);
bool niro_pdf_parse_rect(NiroSpan arr, NiroRectF *out_r);
bool niro_pdf_decode_text_string(NiroSpan raw_bytes, wchar_t *out_w, size_t cap);

/* Collects concatenated decompressed /Contents bytes of a page into `out_buf`.
 * Sets *out_unsupported_filter = true if any stream uses an unsupported filter (e.g. LZW). */
bool niro_core_get_page_contents(
    const NiroCoreDoc *doc,
    int32_t page_index,
    NiroBuf *out_buf,
    NiroBuf *tmp_buf,
    bool *out_unsupported_filter);

bool niro_core_get_page_contents_z(
    const NiroCoreDoc *doc,
    int32_t page_index,
    NiroBuf *out_buf,
    NiroBuf *tmp_buf,
    bool *out_unsupported_filter,
    NiroInflateCtx *ic);

/* Gets effective inherited /Resources dictionary for a page (copies into `out_buf` if indirect/ObjStm). */
bool niro_core_get_page_resources(const NiroCoreDoc *doc, int32_t page_index, NiroBuf *out_buf, NiroSpan *out_dict);

/* Native outline (bookmarks), /PageLabels formatting & page link annotations */
PdfOutlineNode *niro_core_load_outline(const NiroCoreDoc *doc);
bool niro_core_format_page_label(const NiroCoreDoc *doc, int32_t page_index, wchar_t *out, size_t cap);
int32_t niro_core_find_page_by_label(const NiroCoreDoc *doc, const wchar_t *label_w);
int32_t niro_core_load_page_links(const NiroCoreDoc *doc, int32_t page_index, NiroCoreLink *out, int32_t max_links);

#endif /* NIRO_CORE_H */
