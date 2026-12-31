#ifndef NIRO_SEARCH_H
#define NIRO_SEARCH_H

#include "niro_core.h"
#include "niro_font.h"

/* Reusable per-thread text extraction scratch state (0 malloc per glyph!) */
typedef struct NiroSearchScratch {
    HANDLE heap;
    NiroInflateCtx *ic;
    NiroBuf content_buf;
    NiroBuf tmp_buf;
    NiroBuf res_buf;
    NiroBuf str_buf;
    NiroFontCache fonts;
} NiroSearchScratch;

void niro_search_scratch_init(NiroSearchScratch *sc);
void niro_search_scratch_init_heap(NiroSearchScratch *sc, HANDLE heap);
void niro_search_scratch_free(NiroSearchScratch *sc);

typedef struct NiroExtractedChar {
    uint32_t norm_cp;
    uint32_t orig_cp;
    float x0, y0, x1, y1; /* MuPDF top-down crop-relative coords */
    uint8_t newline_after;
} NiroExtractedChar;

typedef struct NiroCharVec {
    NiroExtractedChar *items;
    size_t len;
    size_t cap;
    HANDLE heap;
} NiroCharVec;

static inline void niro_char_vec_init_heap(NiroCharVec *v, HANDLE heap) {
    if (!v) return;
    v->items = NULL;
    v->len = 0;
    v->cap = 0;
    v->heap = heap;
}
static inline void niro_char_vec_reset(NiroCharVec *v) { if (v) v->len = 0; }
static inline void niro_char_vec_free(NiroCharVec *v) {
    if (!v) return;
    if (v->items) {
        if (v->heap) HeapFree(v->heap, 0, v->items);
        else free(v->items);
    }
    v->items = NULL;
    v->len = 0;
    v->cap = 0;
}

/* Extracts normalized & original text + exact top-down bboxes from a page's content stream.
 * If `collapse_ws` is true (search mode), collapses whitespace and inserts spaces on line breaks.
 * Returns false if the page uses an unsupported filter or fails parsing (caller may fall back). */
bool niro_search_extract_page(
    const NiroCoreDoc *doc,
    int32_t page_index,
    bool match_case,
    bool collapse_ws,
    NiroSearchScratch *scratch,
    NiroCharVec *out_chars);

#endif /* NIRO_SEARCH_H */
