#ifndef NIRO_ENGINE_INTERNAL_H
#define NIRO_ENGINE_INTERNAL_H

#include "pdf_engine.h"
#include "niro_core.h"
#include "niro_search.h"
#include "niro_render.h"
#include "fallback_client.h"
#include <emmintrin.h>

typedef struct CachedChar {
    uint32_t cp;
    NiroRectF rect;
    uint8_t newline_after;
} CachedChar;

struct PdfEngineState {
    CRITICAL_SECTION lock;
    volatile LONG ui_priority;

    wchar_t path_w[MAX_PATH * 2];
    int32_t page_count;
    bool is_open;
    bool auto_crop;
    bool smart_dark_mode;

    NiroCoreDoc *core;
    NiroRenderState *renderer;
    NiroSearchScratch search_scratch;

    FallbackClient *fallback;
    bool fallback_doc_open;
    ULONGLONG fallback_last_use_tick;

    int32_t nirocore_pages_rendered;
    int32_t fallback_pages_rendered;

    HBITMAP band_bmp;
    HDC band_dc;
    uint8_t *band_bits;
    int band_w;
    int band_h;

    int32_t crop_cache_page[2];
    NiroRectF crop_cache_rect[2];

    int32_t cache_page_index;
    bool cache_has_text;
    bool cache_has_links;
    NiroRectF cache_bounds;
    CachedChar *cache_chars;
    int32_t cache_char_count;
    NiroCoreLink *cache_links;
    int32_t cache_link_count;

    PdfStudyHighlight *study_hl;
    int32_t study_hl_count;
};

#define UI_LOCK(eng)   do { InterlockedIncrement(&(eng)->ui_priority); EnterCriticalSection(&(eng)->lock); } while (0)
#define UI_UNLOCK(eng) do { LeaveCriticalSection(&(eng)->lock); InterlockedDecrement(&(eng)->ui_priority); } while (0)

typedef struct GeoMat {
    float a, b, c, d, e, f;
} GeoMat;

/* engine_cache.c */
GeoMat eng_geo_mul(GeoMat m1, GeoMat m2);
GeoMat eng_compute_page_geo_matrix(NiroRectF bounds, int rot_steps, double px_per_pt, float origin_x, float origin_y);
void eng_geo_pt(GeoMat m, float x, float y, float *ox, float *oy);
NiroRectF eng_geo_rect(NiroRectF r, GeoMat m);
void eng_geo_inv_pt(GeoMat m, float sx, float sy, float *ox, float *oy);

void eng_apply_theme_filter_sse2(uint8_t *bgra, int pixel_count, ReadingTheme theme);
void eng_apply_theme_filter_sse2_ex(uint8_t *bgra, int pixel_count, ReadingTheme theme, bool smart_dark);
bool eng_is_dark_page_slice(const uint8_t *bgra, int stride_px, int x0, int y0, int x1, int y1);
void eng_fill_rect_bgra(uint8_t *bits, int bw, int bh, int x0, int y0, int x1, int y1, uint32_t bgra);
void eng_blend_rect_bgra(uint8_t *bits, int bw, int bh, int x0, int y0, int x1, int y1,
                         uint8_t r, uint8_t g, uint8_t b, uint8_t alpha);
uint32_t eng_colorref_to_bgra(COLORREF c);
void eng_free_band_dib(PdfEngineState *eng);
bool eng_ensure_band_dib(PdfEngineState *eng, HDC hdc_ref, int w, int h);
void eng_clear_crop_cache_unlocked(PdfEngineState *eng);
void eng_clear_interaction_cache_unlocked(PdfEngineState *eng);
bool eng_ensure_fallback_open_unlocked(PdfEngineState *eng);
bool eng_get_effective_bounds_unlocked(PdfEngineState *eng, int32_t page_index, NiroRectF *out_bounds);
void eng_ensure_cache_page(PdfEngineState *eng, int32_t page_index, bool need_text, bool need_links);

#endif /* NIRO_ENGINE_INTERNAL_H */