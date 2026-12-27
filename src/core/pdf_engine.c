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

    /* Primary zero-copy NiroCore backend (0 MB MuPDF!) */
    NiroCoreDoc *core;
    NiroRenderState *renderer;
    NiroSearchScratch search_scratch;

    /* Sandboxed out-of-process MuPDF fallback (lazy, killed on close or idle!) */
    FallbackClient *fallback;
    bool fallback_doc_open;
    ULONGLONG fallback_last_use_tick;

    /* Telemetry counters */
    int32_t nirocore_pages_rendered;
    int32_t fallback_pages_rendered;

    /* Single reusable top-down BGRA32 DIBSection band (viewport height or NIRO_BAND_HEIGHT) */
    HBITMAP band_bmp;
    HDC band_dc;
    uint8_t *band_bits;
    int band_w;
    int band_h;

    /* 2-slot crop bounds cache (for single & two-page spread) */
    int32_t crop_cache_page[2];
    NiroRectF crop_cache_rect[2];

    /* Lazy 1-page interaction cache (links + chars for selection/copy) */
    int32_t cache_page_index;
    bool cache_has_text;
    bool cache_has_links;
    NiroRectF cache_bounds;
    CachedChar *cache_chars;
    int32_t cache_char_count;
    NiroCoreLink *cache_links;
    int32_t cache_link_count;

    /* Lazy study highlights (0 bytes allocated when no notes exist) */
    PdfStudyHighlight *study_hl;
    int32_t study_hl_count;
};

#define UI_LOCK(eng)   do { InterlockedIncrement(&(eng)->ui_priority); EnterCriticalSection(&(eng)->lock); } while (0)
#define UI_UNLOCK(eng) do { LeaveCriticalSection(&(eng)->lock); InterlockedDecrement(&(eng)->ui_priority); } while (0)

/* --- Shared geometry matrix (same contract as previous MuPDF engine) --- */

typedef struct GeoMat {
    float a, b, c, d, e, f;
} GeoMat;

static GeoMat geo_mul(GeoMat m1, GeoMat m2) {
    GeoMat r;
    r.a = m1.a * m2.a + m1.b * m2.c;
    r.b = m1.a * m2.b + m1.b * m2.d;
    r.c = m1.c * m2.a + m1.d * m2.c;
    r.d = m1.c * m2.b + m1.d * m2.d;
    r.e = m1.e * m2.a + m1.f * m2.c + m2.e;
    r.f = m1.e * m2.b + m1.f * m2.d + m2.f;
    return r;
}

static GeoMat compute_page_geo_matrix(NiroRectF bounds, int rot_steps, double px_per_pt, float origin_x, float origin_y) {
    int nr = ((rot_steps % 4) + 4) % 4;
    float w = bounds.x1 - bounds.x0;
    float h = bounds.y1 - bounds.y0;
    GeoMat m = { 1, 0, 0, 1, -bounds.x0, -bounds.y0 };
    if (nr == 1)      m = geo_mul(m, (GeoMat){  0,  1, -1,  0, h, 0 });
    else if (nr == 2) m = geo_mul(m, (GeoMat){ -1,  0,  0, -1, w, h });
    else if (nr == 3) m = geo_mul(m, (GeoMat){  0, -1,  1,  0, 0, w });
    m = geo_mul(m, (GeoMat){ (float)px_per_pt, 0, 0, (float)px_per_pt, origin_x, origin_y });
    return m;
}

static void geo_pt(GeoMat m, float x, float y, float *ox, float *oy) {
    *ox = x * m.a + y * m.c + m.e;
    *oy = x * m.b + y * m.d + m.f;
}

static NiroRectF geo_rect(NiroRectF r, GeoMat m) {
    float x0, y0, x1, y1, x2, y2, x3, y3;
    geo_pt(m, r.x0, r.y0, &x0, &y0);
    geo_pt(m, r.x1, r.y0, &x1, &y1);
    geo_pt(m, r.x0, r.y1, &x2, &y2);
    geo_pt(m, r.x1, r.y1, &x3, &y3);
    NiroRectF o;
    o.x0 = fminf(fminf(x0, x1), fminf(x2, x3));
    o.y0 = fminf(fminf(y0, y1), fminf(y2, y3));
    o.x1 = fmaxf(fmaxf(x0, x1), fmaxf(x2, x3));
    o.y1 = fmaxf(fmaxf(y0, y1), fmaxf(y2, y3));
    return o;
}

static void geo_inv_pt(GeoMat m, float sx, float sy, float *ox, float *oy) {
    float det = m.a * m.d - m.b * m.c;
    if (fabsf(det) < 1e-8f) { *ox = 0; *oy = 0; return; }
    float id = 1.0f / det;
    float dx = sx - m.e;
    float dy = sy - m.f;
    *ox = (dx * m.d - dy * m.c) * id;
    *oy = (dy * m.a - dx * m.b) * id;
}

/* --- SSE2 color filters & BGRA32 buffer helpers --- */

static void apply_theme_filter_sse2(uint8_t *bgra, int pixel_count, ReadingTheme theme) {
    if (theme == THEME_LIGHT || pixel_count <= 0) return;
    int total_bytes = pixel_count * 4;
    if (theme == THEME_SEPIA) {
        const __m128i zero = _mm_setzero_si128();
        const __m128i mult = _mm_setr_epi16(210, 238, 250, 256, 210, 238, 250, 256);
        int i = 0;
        for (; i + 16 <= total_bytes; i += 16) {
            __m128i v = _mm_loadu_si128((const __m128i *)(bgra + i));
            __m128i lo = _mm_srli_epi16(_mm_mullo_epi16(_mm_unpacklo_epi8(v, zero), mult), 8);
            __m128i hi = _mm_srli_epi16(_mm_mullo_epi16(_mm_unpackhi_epi8(v, zero), mult), 8);
            _mm_storeu_si128((__m128i *)(bgra + i), _mm_packus_epi16(lo, hi));
        }
        for (; i < total_bytes; i += 4) {
            bgra[i + 0] = (uint8_t)((bgra[i + 0] * 210) >> 8);
            bgra[i + 1] = (uint8_t)((bgra[i + 1] * 238) >> 8);
            bgra[i + 2] = (uint8_t)((bgra[i + 2] * 250) >> 8);
        }
    } else if (theme == THEME_DARK) {
        const __m128i zero = _mm_setzero_si128();
        const __m128i ff   = _mm_set1_epi16(255);
        const __m128i mult = _mm_setr_epi16(202, 200, 200, 0, 202, 200, 200, 0);
        const __m128i addc = _mm_setr_epi16(36, 31, 28, 255, 36, 31, 28, 255);
        int i = 0;
        for (; i + 16 <= total_bytes; i += 16) {
            __m128i v = _mm_loadu_si128((const __m128i *)(bgra + i));
            __m128i lo = _mm_sub_epi16(ff, _mm_unpacklo_epi8(v, zero));
            __m128i hi = _mm_sub_epi16(ff, _mm_unpackhi_epi8(v, zero));
            lo = _mm_add_epi16(addc, _mm_srli_epi16(_mm_mullo_epi16(lo, mult), 8));
            hi = _mm_add_epi16(addc, _mm_srli_epi16(_mm_mullo_epi16(hi, mult), 8));
            _mm_storeu_si128((__m128i *)(bgra + i), _mm_packus_epi16(lo, hi));
        }
        for (; i < total_bytes; i += 4) {
            bgra[i + 0] = (uint8_t)(36 + (((255 - bgra[i + 0]) * 202) >> 8));
            bgra[i + 1] = (uint8_t)(31 + (((255 - bgra[i + 1]) * 200) >> 8));
            bgra[i + 2] = (uint8_t)(28 + (((255 - bgra[i + 2]) * 200) >> 8));
            bgra[i + 3] = 255;
        }
    }
}

static void fill_rect_bgra(uint8_t *bits, int bw, int bh, int x0, int y0, int x1, int y1, uint32_t bgra) {
    if (x0 < 0) x0 = 0; if (y0 < 0) y0 = 0;
    if (x1 > bw) x1 = bw; if (y1 > bh) y1 = bh;
    if (x0 >= x1 || y0 >= y1) return;
    for (int y = y0; y < y1; y++) {
        uint32_t *row = (uint32_t *)(bits + (size_t)y * (size_t)bw * 4);
        for (int x = x0; x < x1; x++) row[x] = bgra;
    }
}

static void blend_rect_bgra(uint8_t *bits, int bw, int bh, int x0, int y0, int x1, int y1,
                            uint8_t r, uint8_t g, uint8_t b, uint8_t alpha) {
    if (x0 < 0) x0 = 0; if (y0 < 0) y0 = 0;
    if (x1 > bw) x1 = bw; if (y1 > bh) y1 = bh;
    if (x0 >= x1 || y0 >= y1) return;
    uint32_t inv = 255u - (uint32_t)alpha;
    uint32_t a = (uint32_t)alpha;
    for (int y = y0; y < y1; y++) {
        uint8_t *p = bits + ((size_t)y * (size_t)bw + (size_t)x0) * 4;
        for (int x = x0; x < x1; x++, p += 4) {
            p[0] = (uint8_t)((p[0] * inv + b * a) >> 8);
            p[1] = (uint8_t)((p[1] * inv + g * a) >> 8);
            p[2] = (uint8_t)((p[2] * inv + r * a) >> 8);
            p[3] = 255;
        }
    }
}

static uint32_t colorref_to_bgra(COLORREF c) {
    return 0xFF000000u | ((uint32_t)GetRValue(c) << 16) | ((uint32_t)GetGValue(c) << 8) | (uint32_t)GetBValue(c);
}

static void free_band_dib(PdfEngineState *eng) {
    if (eng->band_dc)  { DeleteDC(eng->band_dc); eng->band_dc = NULL; }
    if (eng->band_bmp) { DeleteObject(eng->band_bmp); eng->band_bmp = NULL; }
    eng->band_bits = NULL;
    eng->band_w = 0;
    eng->band_h = 0;
}

static bool ensure_band_dib(PdfEngineState *eng, HDC hdc_ref, int w, int h) {
    if (w < 1) w = 1;
    if (h < 1) h = 1;
    if (eng->band_bmp && eng->band_w == w && eng->band_h == h) return true;
    free_band_dib(eng);
    BITMAPINFO bmi; memset(&bmi, 0, sizeof(bmi));
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = w;
    bmi.bmiHeader.biHeight = -h;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;
    void *bits = NULL;
    HBITMAP bmp = CreateDIBSection(hdc_ref, &bmi, DIB_RGB_COLORS, &bits, NULL, 0);
    if (!bmp || !bits) { if (bmp) DeleteObject(bmp); return false; }
    HDC dc = CreateCompatibleDC(hdc_ref);
    if (!dc) { DeleteObject(bmp); return false; }
    SelectObject(dc, bmp);
    eng->band_bmp = bmp;
    eng->band_dc = dc;
    eng->band_bits = (uint8_t *)bits;
    eng->band_w = w;
    eng->band_h = h;
    return true;
}

static void clear_crop_cache_unlocked(PdfEngineState *eng) {
    eng->crop_cache_page[0] = -1;
    eng->crop_cache_page[1] = -1;
    memset(eng->crop_cache_rect, 0, sizeof(eng->crop_cache_rect));
}

static void clear_interaction_cache_unlocked(PdfEngineState *eng) {
    free(eng->cache_chars); eng->cache_chars = NULL; eng->cache_char_count = 0;
    free(eng->cache_links); eng->cache_links = NULL; eng->cache_link_count = 0;
    eng->cache_has_text = false;
    eng->cache_has_links = false;
    eng->cache_page_index = -1;
}

static bool ensure_fallback_open_unlocked(PdfEngineState *eng) {
    if (eng->fallback_doc_open && fallback_client_is_running(eng->fallback)) {
        eng->fallback_last_use_tick = GetTickCount64();
        return true;
    }
    if (!eng->path_w[0]) return false;
    if (!eng->fallback) eng->fallback = fallback_client_create();
    if (!eng->fallback) return false;
    int32_t pc = 0; float w = 0, h = 0; bool npw = false;
    if (fallback_client_open(eng->fallback, eng->path_w, NULL, &pc, &w, &h, &npw)) {
        eng->fallback_doc_open = true;
        eng->fallback_last_use_tick = GetTickCount64();
        return true;
    }
    eng->fallback_doc_open = false;
    return false;
}

static bool get_effective_bounds_unlocked(PdfEngineState *eng, int32_t page_index, NiroRectF *out_bounds) {
    if (!eng->is_open || page_index < 0 || page_index >= eng->page_count) return false;

    if (eng->auto_crop) {
        if (eng->crop_cache_page[0] == page_index) { *out_bounds = eng->crop_cache_rect[0]; return true; }
        if (eng->crop_cache_page[1] == page_index) { *out_bounds = eng->crop_cache_rect[1]; return true; }
    }

    NiroRectF raw = { 0, 0, 612.0f, 792.0f };
    NiroRectF eff = raw;
    if (eng->core) {
        NiroPageInfo pi;
        if (niro_core_get_page_info(eng->core, page_index, &pi)) {
            float cw = pi.crop_box.x1 - pi.crop_box.x0;
            float ch = pi.crop_box.y1 - pi.crop_box.y0;
            raw = (NiroRectF){ 0.0f, 0.0f, cw, ch };
            eff = raw;
            if (eng->auto_crop) {
                NiroRectF ink = {0};
                if (eng->renderer && niro_render_compute_ink_bbox(eng->renderer, eng->core, page_index, &ink) == NIRO_RENDER_OK) {
                    if (ink.x0 < 0) ink.x0 = 0; if (ink.y0 < 0) ink.y0 = 0;
                    if (ink.x1 > cw) ink.x1 = cw; if (ink.y1 > ch) ink.y1 = ch;
                    if ((ink.x1 - ink.x0) >= 8.0f && (ink.y1 - ink.y0) >= 8.0f) {
                        const float pad = 10.0f;
                        eff.x0 = fmaxf(0.0f, ink.x0 - pad);
                        eff.y0 = fmaxf(0.0f, ink.y0 - pad);
                        eff.x1 = fminf(cw, ink.x1 + pad);
                        eff.y1 = fminf(ch, ink.y1 + pad);
                    }
                } else if (ensure_fallback_open_unlocked(eng)) {
                    fallback_client_get_page_bounds(eng->fallback, page_index, true, &eff.x0, &eff.y0, &eff.x1, &eff.y1);
                }
            }
        }
    } else if (eng->fallback_doc_open) {
        if (!fallback_client_get_page_bounds(eng->fallback, page_index, eng->auto_crop, &eff.x0, &eff.y0, &eff.x1, &eff.y1))
            return false;
    } else {
        return false;
    }

    if (eng->auto_crop) {
        eng->crop_cache_page[1] = eng->crop_cache_page[0];
        eng->crop_cache_rect[1] = eng->crop_cache_rect[0];
        eng->crop_cache_page[0] = page_index;
        eng->crop_cache_rect[0] = eff;
    }
    *out_bounds = eff;
    return true;
}

static void ensure_cache_page(PdfEngineState *eng, int32_t page_index, bool need_text, bool need_links) {
    if (!eng->is_open || page_index < 0 || page_index >= eng->page_count) return;
    if (eng->cache_page_index != page_index) {
        clear_interaction_cache_unlocked(eng);
        eng->cache_page_index = page_index;
        get_effective_bounds_unlocked(eng, page_index, &eng->cache_bounds);
    }
    if (need_links && !eng->cache_has_links) {
        if (eng->core) {
            NiroCoreLink tmp[128];
            int32_t cnt = niro_core_load_page_links(eng->core, page_index, tmp, 128);
            if (cnt > 0) {
                eng->cache_links = (NiroCoreLink *)malloc((size_t)cnt * sizeof(NiroCoreLink));
                if (eng->cache_links) {
                    memcpy(eng->cache_links, tmp, (size_t)cnt * sizeof(NiroCoreLink));
                    eng->cache_link_count = cnt;
                }
            }
        } else if (ensure_fallback_open_unlocked(eng)) {
            int32_t cnt = 0;
            FbLinkRec *recs = fallback_client_load_links(eng->fallback, page_index, &cnt);
            if (recs && cnt > 0) {
                eng->cache_links = (NiroCoreLink *)calloc((size_t)cnt, sizeof(NiroCoreLink));
                if (eng->cache_links) {
                    for (int32_t i = 0; i < cnt; i++) {
                        eng->cache_links[i].rect = (NiroRectF){ recs[i].x0, recs[i].y0, recs[i].x1, recs[i].y1 };
                        eng->cache_links[i].is_internal = recs[i].is_internal != 0;
                        eng->cache_links[i].target_page = recs[i].target_page;
                        strncpy_s(eng->cache_links[i].uri, sizeof(eng->cache_links[i].uri), recs[i].uri, _TRUNCATE);
                    }
                    eng->cache_link_count = cnt;
                }
            }
            free(recs);
        }
        eng->cache_has_links = true;
    }
    if (need_text && !eng->cache_has_text) {
        if (eng->core) {
            NiroCharVec vec = {0};
            if (niro_search_extract_page(eng->core, page_index, false, false, &eng->search_scratch, &vec) && vec.len > 0) {
                eng->cache_chars = (CachedChar *)malloc(vec.len * sizeof(CachedChar));
                if (eng->cache_chars) {
                    for (size_t i = 0; i < vec.len; i++) {
                        eng->cache_chars[i].cp = vec.items[i].orig_cp;
                        eng->cache_chars[i].rect = (NiroRectF){ vec.items[i].x0, vec.items[i].y0, vec.items[i].x1, vec.items[i].y1 };
                        eng->cache_chars[i].newline_after = vec.items[i].newline_after;
                    }
                    eng->cache_char_count = (int32_t)vec.len;
                }
            }
            niro_char_vec_free(&vec);
        } else if (ensure_fallback_open_unlocked(eng)) {
            int32_t cnt = 0;
            FbTextChar *fc = fallback_client_extract_text(eng->fallback, page_index, &cnt);
            if (fc && cnt > 0) {
                eng->cache_chars = (CachedChar *)malloc((size_t)cnt * sizeof(CachedChar));
                if (eng->cache_chars) {
                    for (int32_t i = 0; i < cnt; i++) {
                        eng->cache_chars[i].cp = fc[i].cp;
                        eng->cache_chars[i].rect = (NiroRectF){ fc[i].x0, fc[i].y0, fc[i].x1, fc[i].y1 };
                        eng->cache_chars[i].newline_after = fc[i].newline_after;
                    }
                    eng->cache_char_count = cnt;
                }
            }
            free(fc);
        }
        eng->cache_has_text = true;
    }
}

/* --- Public lifecycle --- */

PdfEngineState *pdf_engine_create(size_t store_limit_bytes) {
    (void)store_limit_bytes;
    PdfEngineState *eng = (PdfEngineState *)calloc(1, sizeof(PdfEngineState));
    if (!eng) return NULL;
    InitializeCriticalSection(&eng->lock);
    eng->cache_page_index = -1;
    clear_crop_cache_unlocked(eng);
    eng->renderer = niro_render_create();
    niro_search_scratch_init(&eng->search_scratch);
    return eng;
}

static void close_unlocked(PdfEngineState *eng) {
    clear_interaction_cache_unlocked(eng);
    clear_crop_cache_unlocked(eng);
    free(eng->study_hl);
    eng->study_hl = NULL;
    eng->study_hl_count = 0;
    if (eng->renderer) niro_render_clear_cache(eng->renderer);
    niro_search_scratch_free(&eng->search_scratch);
    niro_search_scratch_init(&eng->search_scratch);
    if (eng->core) { niro_core_close(eng->core); eng->core = NULL; }
    if (eng->fallback) {
        fallback_client_shutdown(eng->fallback); /* Kills niro_fallback.exe -> 0 MB RAM! */
    }
    eng->fallback_doc_open = false;
    eng->page_count = 0;
    eng->is_open = false;
    eng->path_w[0] = L'\0';
    eng->nirocore_pages_rendered = 0;
    eng->fallback_pages_rendered = 0;
}

void pdf_engine_destroy(PdfEngineState *eng) {
    if (!eng) return;
    UI_LOCK(eng);
    close_unlocked(eng);
    free_band_dib(eng);
    niro_search_scratch_free(&eng->search_scratch);
    if (eng->renderer) { niro_render_destroy(eng->renderer); eng->renderer = NULL; }
    if (eng->fallback) { fallback_client_destroy(eng->fallback); eng->fallback = NULL; }
    UI_UNLOCK(eng);
    DeleteCriticalSection(&eng->lock);
    free(eng);
}

bool pdf_engine_open_ex(
    PdfEngineState *eng,
    const wchar_t *path_w,
    const char *password_utf8,
    int32_t *out_page_count,
    float *out_p0_w,
    float *out_p0_h,
    bool *out_needs_password,
    wchar_t *err_buf,
    size_t err_cap)
{
    if (out_needs_password) *out_needs_password = false;
    if (!eng || !path_w || !*path_w) return false;

    UI_LOCK(eng);
    close_unlocked(eng);

    /* 1. Try zero-copy NiroCore FIRST (0 MB MuPDF!) */
    bool encrypted = false;
    NiroCoreDoc *core = niro_core_open(path_w, &encrypted);
    if (core && !encrypted) {
        eng->core = core;
        eng->is_open = true;
        eng->page_count = niro_core_page_count(core);
        wcsncpy_s(eng->path_w, MAX_PATH * 2, path_w, _TRUNCATE);

        NiroRectF b0 = { 0, 0, 612.0f, 792.0f };
        get_effective_bounds_unlocked(eng, 0, &b0);
        if (out_page_count) *out_page_count = eng->page_count;
        if (out_p0_w) *out_p0_w = b0.x1 - b0.x0;
        if (out_p0_h) *out_p0_h = b0.y1 - b0.y0;
        UI_UNLOCK(eng);
        return true;
    }

    /* 2. Encrypted or corrupt/non-standard PDF -> launch sandboxed niro_fallback.exe! */
    if (!eng->fallback) eng->fallback = fallback_client_create();
    int32_t pc = 0; float p0w = 612.0f, p0h = 792.0f; bool npw = false;
    if (eng->fallback && fallback_client_open(eng->fallback, path_w, password_utf8, &pc, &p0w, &p0h, &npw)) {
        eng->fallback_doc_open = true;
        eng->is_open = true;
        eng->page_count = pc;
        wcsncpy_s(eng->path_w, MAX_PATH * 2, path_w, _TRUNCATE);
        if (out_page_count) *out_page_count = pc;
        if (out_p0_w) *out_p0_w = p0w;
        if (out_p0_h) *out_p0_h = p0h;
        UI_UNLOCK(eng);
        return true;
    }

    if (out_needs_password) *out_needs_password = npw || encrypted;
    if (err_buf && err_cap) {
        swprintf(err_buf, err_cap, (npw || encrypted) ? L"PDF protegido con contraseña." : L"No se pudo abrir el PDF.");
    }
    if (!npw && !encrypted && eng->fallback) fallback_client_shutdown(eng->fallback);
    UI_UNLOCK(eng);
    return false;
}

bool pdf_engine_open(PdfEngineState *eng, const wchar_t *path_w, int32_t *out_page_count,
                     float *out_p0_w, float *out_p0_h, wchar_t *err_buf, size_t err_cap) {
    return pdf_engine_open_ex(eng, path_w, NULL, out_page_count, out_p0_w, out_p0_h, NULL, err_buf, err_cap);
}

void pdf_engine_close(PdfEngineState *eng) {
    if (!eng) return;
    UI_LOCK(eng);
    close_unlocked(eng);
    UI_UNLOCK(eng);
}

bool pdf_engine_is_open(const PdfEngineState *eng) { return eng && eng->is_open; }
int32_t pdf_engine_page_count(const PdfEngineState *eng) { return eng ? eng->page_count : 0; }
const wchar_t *pdf_engine_path(const PdfEngineState *eng) { return eng ? eng->path_w : L""; }

bool pdf_engine_get_page_size(PdfEngineState *eng, int32_t page_index, float *out_w, float *out_h) {
    if (!eng) return false;
    UI_LOCK(eng);
    NiroRectF b = {0};
    bool ok = get_effective_bounds_unlocked(eng, page_index, &b);
    if (ok) {
        if (out_w) *out_w = b.x1 - b.x0;
        if (out_h) *out_h = b.y1 - b.y0;
    }
    UI_UNLOCK(eng);
    return ok;
}

void pdf_engine_empty_store(PdfEngineState *eng) {
    if (!eng) return;
    UI_LOCK(eng);
    if (eng->fallback_doc_open) fallback_client_trim(eng->fallback);
    UI_UNLOCK(eng);
}

void pdf_engine_trim_memory(PdfEngineState *eng) {
    if (!eng) return;
    UI_LOCK(eng);
    free_band_dib(eng);
    if (eng->renderer) niro_render_trim(eng->renderer);
    if (eng->core) niro_core_trim_caches(eng->core);
    niro_search_scratch_free(&eng->search_scratch);
    niro_search_scratch_init(&eng->search_scratch);
    if (eng->fallback_doc_open) fallback_client_trim(eng->fallback);
    HeapCompact(GetProcessHeap(), 0);
    EmptyWorkingSet(GetCurrentProcess());
    UI_UNLOCK(eng);
}

void pdf_engine_check_fallback_idle(PdfEngineState *eng, uint32_t idle_ms) {
    if (!eng) return;
    UI_LOCK(eng);
    if (eng->core && eng->fallback && fallback_client_is_running(eng->fallback)) {
        ULONGLONG now = GetTickCount64();
        if (now >= eng->fallback_last_use_tick && (now - eng->fallback_last_use_tick) >= (ULONGLONG)idle_ms) {
            fallback_client_shutdown(eng->fallback);
            eng->fallback_doc_open = false;
        }
    }
    UI_UNLOCK(eng);
}

void pdf_engine_get_mupdf_mem(const PdfEngineState *eng, size_t *live_kb, size_t *peak_kb) {
    if (!eng || !eng->fallback || !fallback_client_is_running(eng->fallback)) {
        if (live_kb) *live_kb = 0;
        if (peak_kb) *peak_kb = 0;
        return;
    }
    fallback_client_get_mem(eng->fallback, live_kb, peak_kb);
}

void pdf_engine_clear_interaction_cache(PdfEngineState *eng) {
    if (!eng) return;
    UI_LOCK(eng);
    clear_interaction_cache_unlocked(eng);
    UI_UNLOCK(eng);
}

void pdf_engine_set_auto_crop(PdfEngineState *eng, bool enabled) {
    if (!eng) return;
    UI_LOCK(eng);
    if (eng->auto_crop != enabled) {
        eng->auto_crop = enabled;
        clear_crop_cache_unlocked(eng);
        clear_interaction_cache_unlocked(eng);
    }
    UI_UNLOCK(eng);
}

bool pdf_engine_get_auto_crop(const PdfEngineState *eng) { return eng && eng->auto_crop; }

void pdf_engine_get_stats(const PdfEngineState *eng, PdfEngineStats *out) {
    if (!out) return;
    memset(out, 0, sizeof(*out));
    if (!eng) return;
    out->nirocore_active = (eng->core != NULL);
    out->fallback_active = (eng->fallback && fallback_client_is_running(eng->fallback));
    out->fallback_low_integrity = (eng->fallback && fallback_client_is_low_integrity(eng->fallback));
    out->fallback_job_sandbox = (eng->fallback && fallback_client_has_job_sandbox(eng->fallback));
    if (eng->core) {
        out->xref_count = niro_core_xref_count(eng->core);
        out->xref_kb = niro_core_xref_bytes(eng->core) / 1024;
    }
    out->nirocore_pages_rendered = eng->nirocore_pages_rendered;
    out->fallback_pages_rendered = eng->fallback_pages_rendered;
}

const struct NiroCoreDoc *pdf_engine_get_nirocore(const PdfEngineState *eng) {
    return eng ? eng->core : NULL;
}

/* --- Highlight & selection overlays --- */

static void draw_overlays_on_band(
    PdfEngineState *eng,
    int32_t pidx,
    NiroRectF bounds,
    int32_t rot_steps,
    double px_per_pt,
    int px0, int py0_band,
    int cx0, int cy0, int cx1, int cy1,
    const SearchMatch *matches, int32_t match_count, int32_t active_match_index,
    const PdfTextSelection *selection)
{
    GeoMat ctm = compute_page_geo_matrix(bounds, rot_steps, px_per_pt, (float)px0, (float)py0_band);

    if (eng->study_hl && eng->study_hl_count > 0) {
        static const uint8_t k_hl_rgb[4][3] = {
            { 0xFF, 0xE6, 0x33 }, /* yellow */
            { 0x6E, 0xE7, 0x7A }, /* green */
            { 0x60, 0xB5, 0xFF }, /* blue */
            { 0xFF, 0x8F, 0xC3 }  /* pink */
        };
        for (int32_t hi = 0; hi < eng->study_hl_count; hi++) {
            const PdfStudyHighlight *h = &eng->study_hl[hi];
            if (h->page_index != pidx) continue;
            NiroRectF mr = { h->x0, h->y0, h->x1, h->y1 };
            NiroRectF pr = geo_rect(mr, ctm);
            int hx0 = (int)floorf(pr.x0) - 1, hy0 = (int)floorf(pr.y0) - 1;
            int hx1 = (int)ceilf(pr.x1) + 1,  hy1 = (int)ceilf(pr.y1) + 1;
            if (hy1 <= cy0 || hy0 >= cy1 || hx1 <= cx0 || hx0 >= cx1) continue;
            if (hx0 < cx0) hx0 = cx0; if (hy0 < cy0) hy0 = cy0;
            if (hx1 > cx1) hx1 = cx1; if (hy1 > cy1) hy1 = cy1;
            const uint8_t *rgb = k_hl_rgb[h->color_id & 3];
            blend_rect_bgra(eng->band_bits, eng->band_w, eng->band_h, hx0, hy0, hx1, hy1, rgb[0], rgb[1], rgb[2], 95);
        }
    }

    if (selection && selection->char_count > 0 && selection->page_index == pidx) {
        ensure_cache_page(eng, pidx, true, false);
        if (eng->cache_chars && eng->cache_char_count > 0) {
            int32_t s = selection->start_char < 0 ? 0 : selection->start_char;
            int32_t e = s + selection->char_count;
            if (e > eng->cache_char_count) e = eng->cache_char_count;
            for (int32_t i = s; i < e; i++) {
                NiroRectF pr = geo_rect(eng->cache_chars[i].rect, ctm);
                int hx0 = (int)floorf(pr.x0), hy0 = (int)floorf(pr.y0);
                int hx1 = (int)ceilf(pr.x1),  hy1 = (int)ceilf(pr.y1);
                if (hy1 > cy0 && hy0 < cy1 && hx1 > cx0 && hx0 < cx1) {
                    if (hx0 < cx0) hx0 = cx0; if (hy0 < cy0) hy0 = cy0;
                    if (hx1 > cx1) hx1 = cx1; if (hy1 > cy1) hy1 = cy1;
                    blend_rect_bgra(eng->band_bits, eng->band_w, eng->band_h, hx0, hy0, hx1, hy1, 0x2B, 0x7D, 0xE9, 90);
                }
            }
        }
    }

    if (matches && match_count > 0) {
        /* Linear scan works for ANY wrap-around order [start..N-1, 0..start-1] */
        for (int32_t mi = 0; mi < match_count; mi++) {
            if (matches[mi].page_index != pidx) continue;
            NiroRectF mr = { matches[mi].x0, matches[mi].y0, matches[mi].x1, matches[mi].y1 };
            NiroRectF pr = geo_rect(mr, ctm);
            int hx0 = (int)floorf(pr.x0) - 1, hy0 = (int)floorf(pr.y0) - 1;
            int hx1 = (int)ceilf(pr.x1) + 1,  hy1 = (int)ceilf(pr.y1) + 2;
            if (hy1 <= cy0 || hy0 >= cy1 || hx1 <= cx0 || hx0 >= cx1) continue;
            if (hx0 < cx0) hx0 = cx0; if (hy0 < cy0) hy0 = cy0;
            if (hx1 > cx1) hx1 = cx1; if (hy1 > cy1) hy1 = cy1;
            if (mi == active_match_index) {
                /* Bright vivid yellow fill + crisp golden-amber 1px outline */
                blend_rect_bgra(eng->band_bits, eng->band_w, eng->band_h, hx0, hy0, hx1, hy1, 0xFF, 0xD8, 0x00, 175);
                blend_rect_bgra(eng->band_bits, eng->band_w, eng->band_h, hx0, hy0, hx1, hy0 + 1, 0xD9, 0x77, 0x00, 230);
                blend_rect_bgra(eng->band_bits, eng->band_w, eng->band_h, hx0, hy1 - 1, hx1, hy1, 0xD9, 0x77, 0x00, 230);
                blend_rect_bgra(eng->band_bits, eng->band_w, eng->band_h, hx0, hy0, hx0 + 1, hy1, 0xD9, 0x77, 0x00, 230);
                blend_rect_bgra(eng->band_bits, eng->band_w, eng->band_h, hx1 - 1, hy0, hx1, hy1, 0xD9, 0x77, 0x00, 230);
            } else {
                /* Classic highlighter yellow */
                blend_rect_bgra(eng->band_bits, eng->band_w, eng->band_h, hx0, hy0, hx1, hy1, 0xFF, 0xF0, 0x33, 130);
            }
        }
    }
}

/* Paints one page slice into eng->band_bits (buf_h rows covering viewport y=[vy0 .. vy0+buf_h]).
 * Uses NiroRender Fast-Path first (0 MB MuPDF); delegates ONLY complex pages to sandboxed niro_fallback.exe! */
static void paint_page_slice(
    PdfEngineState *eng,
    int32_t pidx,
    NiroRectF bounds,
    int32_t rot_steps,
    double px_per_pt,
    int px0, int py0_band, int px1, int py1_band,
    int view_w, int bh,
    ReadingTheme theme,
    bool placeholder_only,
    const SearchMatch *matches, int32_t match_count, int32_t active_match_index,
    const PdfTextSelection *selection)
{
    ThemePalette pal = niro_get_palette(theme);
    uint32_t border_bgra = colorref_to_bgra(pal.page_border);
    uint32_t page_bg_bgra = (theme == THEME_DARK) ? 0xFF202228u : (theme == THEME_SEPIA ? 0xFFF4ECDAu : 0xFFFFFFFFu);

    int cx0 = px0 < 0 ? 0 : px0;
    int cx1 = px1 > view_w ? view_w : px1;
    int cy0 = py0_band < 0 ? 0 : py0_band;
    int cy1 = py1_band > bh ? bh : py1_band;
    if (cx0 >= cx1 || cy0 >= cy1) return;

    fill_rect_bgra(eng->band_bits, eng->band_w, eng->band_h, px0 - 1, py0_band - 1, px1 + 1, py1_band + 1, border_bgra);

    if (placeholder_only) {
        fill_rect_bgra(eng->band_bits, eng->band_w, eng->band_h, cx0, cy0, cx1, cy1, page_bg_bgra);
        return;
    }

    bool rendered = false;
    if (eng->core && eng->renderer) {
        NiroPageInfo pi;
        if (niro_core_get_page_info(eng->core, pidx, &pi)) {
            NiroRectF pdf_crop;
            pdf_crop.x0 = pi.crop_box.x0 + bounds.x0;
            pdf_crop.x1 = pi.crop_box.x0 + bounds.x1;
            pdf_crop.y1 = pi.crop_box.y1 - bounds.y0;
            pdf_crop.y0 = pi.crop_box.y1 - bounds.y1;
            if (niro_render_page_to_bgra(
                    eng->renderer, eng->core, pidx,
                    eng->band_bits, view_w, bh,
                    rot_steps, px_per_pt,
                    px0, py0_band,
                    pdf_crop, true,
                    cy0, cy1) == NIRO_RENDER_OK)
            {
                rendered = true;
                eng->nirocore_pages_rendered++;
                if (theme != THEME_LIGHT) {
                    int sw = cx1 - cx0;
                    for (int y = cy0; y < cy1; y++) {
                        apply_theme_filter_sse2(eng->band_bits + ((size_t)y * (size_t)eng->band_w + (size_t)cx0) * 4, sw, theme);
                    }
                }
            }
        }
    }

    if (!rendered && ensure_fallback_open_unlocked(eng)) {
        float bx0 = 0, by0 = 0, bx1 = 0, by1 = 0;
        const uint8_t *shm = fallback_client_render_band(
            eng->fallback, pidx, view_w, -py0_band, bh,
            rot_steps, (int)theme, eng->auto_crop, px_per_pt, (float)px0,
            &bx0, &by0, &bx1, &by1);
        if (shm) {
            eng->fallback_last_use_tick = GetTickCount64();
            int sw = cx1 - cx0;
            for (int y = cy0; y < cy1; y++) {
                memcpy(eng->band_bits + ((size_t)y * (size_t)eng->band_w + (size_t)cx0) * 4,
                       shm + ((size_t)y * (size_t)view_w + (size_t)cx0) * 4,
                       (size_t)sw * 4);
            }
            rendered = true;
            eng->fallback_pages_rendered++;
        } else if (!fallback_client_is_running(eng->fallback)) {
            eng->fallback_doc_open = false;
        }
    }

    if (!rendered) {
        fill_rect_bgra(eng->band_bits, eng->band_w, eng->band_h, cx0, cy0, cx1, cy1, page_bg_bgra);
    }

    draw_overlays_on_band(eng, pidx, bounds, rot_steps, px_per_pt, px0, py0_band, cx0, cy0, cx1, cy1,
                          matches, match_count, active_match_index, selection);

    /* Crisp 1px page border */
    fill_rect_bgra(eng->band_bits, eng->band_w, eng->band_h, px0 - 1, cy0, px0, cy1, border_bgra);
    fill_rect_bgra(eng->band_bits, eng->band_w, eng->band_h, px1, cy0, px1 + 1, cy1, border_bgra);
    if (py0_band >= 0 && py0_band < bh)
        fill_rect_bgra(eng->band_bits, eng->band_w, eng->band_h, px0 - 1, py0_band - 1, px1 + 1, py0_band, border_bgra);
    if (py1_band >= 0 && py1_band < bh)
        fill_rect_bgra(eng->band_bits, eng->band_w, eng->band_h, px0 - 1, py1_band, px1 + 1, py1_band + 1, border_bgra);
}

/* --- Layout & Painting APIs --- */

void pdf_engine_single_page_layout(
    const ViewportLayout *vp, int32_t page_index, int view_w, int view_h,
    double px_per_pt, double margin_px, double scroll_x_px, double scroll_y_px,
    int *out_left, int *out_top, int *out_w, int *out_h,
    double *out_total_w, double *out_total_h)
{
    float dw = 612.0f, dh = 792.0f;
    viewport_get_page_display_size(vp, page_index, &dw, &dh);
    int pw = (int)ceil((double)dw * px_per_pt);
    int ph = (int)ceil((double)dh * px_per_pt);
    double tw = (double)pw + margin_px * 2.0;
    double th = (double)ph + margin_px * 2.0;
    double left = ((double)view_w > tw ? ((double)view_w - (double)pw) * 0.5 : margin_px) - scroll_x_px;
    double top  = ((double)view_h > th ? ((double)view_h - (double)ph) * 0.5 : margin_px) - scroll_y_px;
    if (out_left) *out_left = (int)floor(left);
    if (out_top)  *out_top  = (int)floor(top);
    if (out_w)    *out_w    = pw;
    if (out_h)    *out_h    = ph;
    if (out_total_w) *out_total_w = tw;
    if (out_total_h) *out_total_h = th;
}

void pdf_engine_two_page_spread(int32_t page_index, int32_t page_count, int32_t *out_left, int32_t *out_right) {
    if (page_count <= 0) { if (out_left) *out_left = -1; if (out_right) *out_right = -1; return; }
    if (page_index < 0) page_index = 0;
    if (page_index >= page_count) page_index = page_count - 1;
    int32_t left = (page_index / 2) * 2;
    int32_t right = (left + 1 < page_count) ? (left + 1) : -1;
    if (out_left) *out_left = left;
    if (out_right) *out_right = right;
}

void pdf_engine_two_page_layout(
    const ViewportLayout *vp, int32_t page_index, int view_w, int view_h,
    double px_per_pt, double margin_px, double gap_px,
    double scroll_x_px, double scroll_y_px,
    int32_t *out_left_idx, int32_t *out_right_idx,
    int *out_lx, int *out_ly, int *out_lw, int *out_lh,
    int *out_rx, int *out_ry, int *out_rw, int *out_rh,
    double *out_total_w, double *out_total_h)
{
    int32_t lidx = -1, ridx = -1;
    pdf_engine_two_page_spread(page_index, vp ? vp->page_count : 0, &lidx, &ridx);
    float ldw = 612.0f, ldh = 792.0f, rdw = 0.0f, rdh = 0.0f;
    if (vp && lidx >= 0) viewport_get_page_display_size(vp, lidx, &ldw, &ldh);
    if (vp && ridx >= 0) viewport_get_page_display_size(vp, ridx, &rdw, &rdh);
    int lw = (lidx >= 0) ? (int)ceil((double)ldw * px_per_pt) : 0;
    int lh = (lidx >= 0) ? (int)ceil((double)ldh * px_per_pt) : 0;
    int rw = (ridx >= 0) ? (int)ceil((double)rdw * px_per_pt) : 0;
    int rh = (ridx >= 0) ? (int)ceil((double)rdh * px_per_pt) : 0;
    int gap = (ridx >= 0) ? (int)lround(gap_px) : 0;
    int sw = lw + gap + rw;
    int sh = lh > rh ? lh : rh;
    double tw = (double)sw + margin_px * 2.0;
    double th = (double)sh + margin_px * 2.0;
    double sx = ((double)view_w > tw ? ((double)view_w - (double)sw) * 0.5 : margin_px) - scroll_x_px;
    double sy = ((double)view_h > th ? ((double)view_h - (double)sh) * 0.5 : margin_px) - scroll_y_px;
    int lx = (int)floor(sx);
    int ly = (int)floor(sy + (double)(sh - lh) * 0.5);
    int rx = lx + lw + gap;
    int ry = (int)floor(sy + (double)(sh - rh) * 0.5);
    if (out_left_idx) *out_left_idx = lidx; if (out_right_idx) *out_right_idx = ridx;
    if (out_lx) *out_lx = lx; if (out_ly) *out_ly = ly; if (out_lw) *out_lw = lw; if (out_lh) *out_lh = lh;
    if (out_rx) *out_rx = rx; if (out_ry) *out_ry = ry; if (out_rw) *out_rw = rw; if (out_rh) *out_rh = rh;
    if (out_total_w) *out_total_w = tw; if (out_total_h) *out_total_h = th;
}

void pdf_engine_paint_single_page(
    PdfEngineState *eng, HDC hdc_dest, int dest_y_offset, int view_w, int view_h,
    ViewportLayout *vp, int32_t page_index, double scroll_x_px, double scroll_y_px,
    double px_per_pt, ReadingTheme theme,
    const SearchMatch *matches, int32_t match_count, int32_t active_match_index,
    const PdfTextSelection *selection)
{
    if (!eng || !hdc_dest || view_w <= 0 || view_h <= 0) return;
    UI_LOCK(eng);
    ThemePalette pal = niro_get_palette(theme);
    uint32_t bg_bgra = colorref_to_bgra(pal.viewport_bg);

    if (!eng->is_open || !vp || vp->page_count <= 0) {
        HBRUSH br = CreateSolidBrush(pal.viewport_bg);
        RECT rc = { 0, dest_y_offset, view_w, dest_y_offset + view_h };
        FillRect(hdc_dest, &rc, br);
        DeleteObject(br);
        UI_UNLOCK(eng);
        return;
    }
    if (page_index < 0) page_index = 0;
    if (page_index >= vp->page_count) page_index = vp->page_count - 1;

    NiroRectF bounds = { 0, 0, 612.0f, 792.0f };
    if (get_effective_bounds_unlocked(eng, page_index, &bounds)) {
        viewport_update_page_size(vp, page_index, bounds.x1 - bounds.x0, bounds.y1 - bounds.y0);
    }

    int px0 = 0, py0 = 0, pw = 0, ph = 0;
    pdf_engine_single_page_layout(vp, page_index, view_w, view_h, px_per_pt, 24.0, scroll_x_px, scroll_y_px,
                                  &px0, &py0, &pw, &ph, NULL, NULL);

    /* For NiroCore single-page: fill viewport margins directly on hdc_dest and allocate
     * band_dib ONLY for the visible page rectangle (no full-screen duplicate bitmap!). */
    if (eng->core) {
        int bx0 = (px0 - 1) < 0 ? 0 : (px0 - 1);
        int by0 = (py0 - 1) < 0 ? 0 : (py0 - 1);
        int bx1 = (px0 + pw + 1) > view_w ? view_w : (px0 + pw + 1);
        int by1 = (py0 + ph + 1) > view_h ? view_h : (py0 + ph + 1);
        HBRUSH mbr = CreateSolidBrush(pal.viewport_bg);
        if (bx0 >= bx1 || by0 >= by1) {
            RECT full = { 0, dest_y_offset, view_w, dest_y_offset + view_h };
            FillRect(hdc_dest, &full, mbr);
            DeleteObject(mbr);
            UI_UNLOCK(eng);
            return;
        }
        if (by0 > 0)      { RECT r = { 0, dest_y_offset, view_w, dest_y_offset + by0 }; FillRect(hdc_dest, &r, mbr); }
        if (by1 < view_h) { RECT r = { 0, dest_y_offset + by1, view_w, dest_y_offset + view_h }; FillRect(hdc_dest, &r, mbr); }
        if (bx0 > 0)      { RECT r = { 0, dest_y_offset + by0, bx0, dest_y_offset + by1 }; FillRect(hdc_dest, &r, mbr); }
        if (bx1 < view_w) { RECT r = { bx1, dest_y_offset + by0, view_w, dest_y_offset + by1 }; FillRect(hdc_dest, &r, mbr); }
        DeleteObject(mbr);

        int bw = bx1 - bx0;
        int bh = by1 - by0;
        if (!ensure_band_dib(eng, hdc_dest, bw, bh)) { UI_UNLOCK(eng); return; }
        fill_rect_bgra(eng->band_bits, eng->band_w, eng->band_h, 0, 0, bw, bh, bg_bgra);
        paint_page_slice(eng, page_index, bounds, vp->rotation_steps, px_per_pt,
                         px0 - bx0, py0 - by0, px0 + pw - bx0, py0 + ph - by0,
                         bw, bh, theme, false,
                         matches, match_count, active_match_index, selection);
        BitBlt(hdc_dest, bx0, dest_y_offset + by0, bw, bh, eng->band_dc, 0, 0, SRCCOPY);
        UI_UNLOCK(eng);
        return;
    }

    int band_h = NIRO_BAND_HEIGHT;
    if (!ensure_band_dib(eng, hdc_dest, view_w, band_h)) { UI_UNLOCK(eng); return; }

    for (int by = 0; by < view_h; by += band_h) {
        int bh = view_h - by;
        if (bh > band_h) bh = band_h;
        fill_rect_bgra(eng->band_bits, eng->band_w, eng->band_h, 0, 0, view_w, bh, bg_bgra);
        paint_page_slice(eng, page_index, bounds, vp->rotation_steps, px_per_pt,
                         px0, py0 - by, px0 + pw, py0 + ph - by,
                         view_w, bh, theme, false,
                         matches, match_count, active_match_index, selection);
        BitBlt(hdc_dest, 0, dest_y_offset + by, view_w, bh, eng->band_dc, 0, 0, SRCCOPY);
    }
    UI_UNLOCK(eng);
}

void pdf_engine_paint_two_page(
    PdfEngineState *eng, HDC hdc_dest, int dest_y_offset, int view_w, int view_h,
    ViewportLayout *vp, int32_t page_index, double scroll_x_px, double scroll_y_px,
    double px_per_pt, ReadingTheme theme,
    const SearchMatch *matches, int32_t match_count, int32_t active_match_index,
    const PdfTextSelection *selection)
{
    if (!eng || !hdc_dest || view_w <= 0 || view_h <= 0) return;
    UI_LOCK(eng);
    ThemePalette pal = niro_get_palette(theme);
    uint32_t bg_bgra = colorref_to_bgra(pal.viewport_bg);

    if (!eng->is_open || !vp || vp->page_count <= 0) {
        HBRUSH br = CreateSolidBrush(pal.viewport_bg);
        RECT rc = { 0, dest_y_offset, view_w, dest_y_offset + view_h };
        FillRect(hdc_dest, &rc, br);
        DeleteObject(br);
        UI_UNLOCK(eng);
        return;
    }

    int32_t lidx = -1, ridx = -1;
    pdf_engine_two_page_spread(page_index, vp->page_count, &lidx, &ridx);
    NiroRectF bounds[2] = { {0,0,612,792}, {0,0,612,792} };
    int32_t pidxs[2] = { lidx, ridx };
    for (int k = 0; k < 2; k++) {
        if (pidxs[k] >= 0 && get_effective_bounds_unlocked(eng, pidxs[k], &bounds[k])) {
            viewport_update_page_size(vp, pidxs[k], bounds[k].x1 - bounds[k].x0, bounds[k].y1 - bounds[k].y0);
        }
    }

    int lx = 0, ly = 0, lw = 0, lh = 0, rx = 0, ry = 0, rw = 0, rh = 0;
    pdf_engine_two_page_layout(vp, page_index, view_w, view_h, px_per_pt, 24.0, 12.0, scroll_x_px, scroll_y_px,
                               &lidx, &ridx, &lx, &ly, &lw, &lh, &rx, &ry, &rw, &rh, NULL, NULL);

    int band_h = eng->core ? view_h : NIRO_BAND_HEIGHT;
    if (!ensure_band_dib(eng, hdc_dest, view_w, band_h)) { UI_UNLOCK(eng); return; }

    int px0[2] = { lx, rx }, py0[2] = { ly, ry };
    int px1[2] = { lx + lw, rx + rw }, py1[2] = { ly + lh, ry + rh };
    for (int by = 0; by < view_h; by += band_h) {
        int bh = view_h - by;
        if (bh > band_h) bh = band_h;
        fill_rect_bgra(eng->band_bits, eng->band_w, eng->band_h, 0, 0, view_w, bh, bg_bgra);
        for (int k = 0; k < 2; k++) {
            if (pidxs[k] < 0) continue;
            paint_page_slice(eng, pidxs[k], bounds[k], vp->rotation_steps, px_per_pt,
                             px0[k], py0[k] - by, px1[k], py1[k] - by,
                             view_w, bh, theme, false,
                             matches, match_count, active_match_index, selection);
        }
        BitBlt(hdc_dest, 0, dest_y_offset + by, view_w, bh, eng->band_dc, 0, 0, SRCCOPY);
    }
    UI_UNLOCK(eng);
}

void pdf_engine_render_page_to_hdc(
    PdfEngineState *eng, HDC hdc_dest, int dest_y_offset, int view_w, int view_h,
    int32_t page_index, int32_t rot_steps, double scroll_x_px, double scroll_y_px,
    double px_per_pt, ReadingTheme theme)
{
    if (!eng || !hdc_dest || view_w <= 0 || view_h <= 0) return;
    UI_LOCK(eng);
    ThemePalette pal = niro_get_palette(theme);
    uint32_t bg_bgra = colorref_to_bgra(pal.viewport_bg);
    if (!eng->is_open || page_index < 0 || page_index >= eng->page_count) {
        HBRUSH br = CreateSolidBrush(pal.viewport_bg);
        RECT rc = { 0, dest_y_offset, view_w, dest_y_offset + view_h };
        FillRect(hdc_dest, &rc, br);
        DeleteObject(br);
        UI_UNLOCK(eng);
        return;
    }
    NiroRectF bounds = { 0, 0, 612.0f, 792.0f };
    get_effective_bounds_unlocked(eng, page_index, &bounds);
    int nr = ((rot_steps % 4) + 4) % 4;
    bool swap = (nr == 1 || nr == 3);
    int pw = (int)ceil((double)(swap ? (bounds.y1 - bounds.y0) : (bounds.x1 - bounds.x0)) * px_per_pt);
    int ph = (int)ceil((double)(swap ? (bounds.x1 - bounds.x0) : (bounds.y1 - bounds.y0)) * px_per_pt);
    double margin = 18.0;
    double tw = (double)pw + margin * 2.0, th = (double)ph + margin * 2.0;
    int px0 = (int)floor(((double)view_w > tw ? ((double)view_w - (double)pw) * 0.5 : margin) - scroll_x_px);
    int py0 = (int)floor(((double)view_h > th ? ((double)view_h - (double)ph) * 0.5 : margin) - scroll_y_px);

    int band_h = eng->core ? view_h : NIRO_BAND_HEIGHT;
    if (!ensure_band_dib(eng, hdc_dest, view_w, band_h)) { UI_UNLOCK(eng); return; }
    for (int by = 0; by < view_h; by += band_h) {
        int bh = view_h - by;
        if (bh > band_h) bh = band_h;
        fill_rect_bgra(eng->band_bits, eng->band_w, eng->band_h, 0, 0, view_w, bh, bg_bgra);
        paint_page_slice(eng, page_index, bounds, nr, px_per_pt,
                         px0, py0 - by, px0 + pw, py0 + ph - by,
                         view_w, bh, theme, false, NULL, 0, -1, NULL);
        BitBlt(hdc_dest, 0, dest_y_offset + by, view_w, bh, eng->band_dc, 0, 0, SRCCOPY);
    }
    UI_UNLOCK(eng);
}

void pdf_engine_paint_viewport(
    PdfEngineState *eng, HDC hdc_dest, int dest_y_offset, int view_w, int view_h,
    ViewportLayout *vp, double scroll_x_px, double scroll_y_px,
    double px_per_pt, ReadingTheme theme, bool placeholder_only,
    const SearchMatch *matches, int32_t match_count, int32_t active_match_index,
    const PdfTextSelection *selection)
{
    if (!eng || !hdc_dest || view_w <= 0 || view_h <= 0) return;
    UI_LOCK(eng);
    ThemePalette pal = niro_get_palette(theme);
    uint32_t bg_bgra = colorref_to_bgra(pal.viewport_bg);

    if (!eng->is_open || !vp || vp->page_count <= 0) {
        HBRUSH br = CreateSolidBrush(pal.viewport_bg);
        RECT rc = { 0, dest_y_offset, view_w, dest_y_offset + view_h };
        FillRect(hdc_dest, &rc, br);
        DeleteObject(br);
        UI_UNLOCK(eng);
        return;
    }

    int32_t first_page = 0, last_page = -1;
    viewport_find_visible_range(vp, scroll_y_px, view_h, px_per_pt, &first_page, &last_page);
    if (last_page < first_page) { UI_UNLOCK(eng); return; }
    int32_t vis_count = last_page - first_page + 1;
    if (vis_count > 16) vis_count = 16;

    NiroRectF bounds[16] = {0};
    int page_x0[16] = {0}, page_x1[16] = {0}, page_y0[16] = {0}, page_y1[16] = {0};
    for (int32_t k = 0; k < vis_count; k++) {
        int32_t pidx = first_page + k;
        if (!placeholder_only && get_effective_bounds_unlocked(eng, pidx, &bounds[k])) {
            viewport_update_page_size(vp, pidx, bounds[k].x1 - bounds[k].x0, bounds[k].y1 - bounds[k].y0);
        }
        float dw = 612.0f, dh = 792.0f;
        viewport_get_page_display_size(vp, pidx, &dw, &dh);
        int pw_px = (int)ceil((double)dw * px_per_pt);
        int ph_px = (int)ceil((double)dh * px_per_pt);
        double max_w_px = viewport_max_width_px(vp, px_per_pt);
        page_x0[k] = (int)floor(((double)view_w > max_w_px ? ((double)view_w - pw_px) * 0.5 : (max_w_px - pw_px) * 0.5) - scroll_x_px);
        page_x1[k] = page_x0[k] + pw_px;
        page_y0[k] = (int)floor(viewport_get_page_y_px(vp, pidx, px_per_pt) - scroll_y_px);
        page_y1[k] = page_y0[k] + ph_px;
    }

    int band_h = eng->core ? view_h : NIRO_BAND_HEIGHT;
    if (!ensure_band_dib(eng, hdc_dest, view_w, band_h)) { UI_UNLOCK(eng); return; }

    for (int by = 0; by < view_h; by += band_h) {
        int bh = view_h - by;
        if (bh > band_h) bh = band_h;
        fill_rect_bgra(eng->band_bits, eng->band_w, eng->band_h, 0, 0, view_w, bh, bg_bgra);
        for (int32_t k = 0; k < vis_count; k++) {
            paint_page_slice(eng, first_page + k, bounds[k], vp->rotation_steps, px_per_pt,
                             page_x0[k], page_y0[k] - by, page_x1[k], page_y1[k] - by,
                             view_w, bh, theme, placeholder_only,
                             matches, match_count, active_match_index, selection);
        }
        BitBlt(hdc_dest, 0, dest_y_offset + by, view_w, bh, eng->band_dc, 0, 0, SRCCOPY);
    }
    UI_UNLOCK(eng);
}

/* --- Fallback single-page text extraction (multi-threaded search uses NiroCore directly!) --- */

bool pdf_engine_extract_page_search_text(
    PdfEngineState *eng, int32_t page_index, bool match_case, bool purge_after, PdfSearchTextBuf *buf)
{
    (void)purge_after;
    if (!eng || !buf) return false;
    buf->len = 0;
    while (InterlockedCompareExchange(&eng->ui_priority, 0, 0) > 0) Sleep(1);

    EnterCriticalSection(&eng->lock);
    if (!eng->is_open || page_index < 0 || page_index >= eng->page_count) {
        LeaveCriticalSection(&eng->lock);
        return false;
    }

    if (eng->core) {
        NiroCharVec vec = {0};
        bool ok = niro_search_extract_page(eng->core, page_index, match_case, true, &eng->search_scratch, &vec);
        if (ok && vec.len > 0) {
            if (vec.len > buf->cap) {
                PdfPageChar *nc = (PdfPageChar *)realloc(buf->chars, vec.len * sizeof(PdfPageChar));
                if (nc) { buf->chars = nc; buf->cap = vec.len; }
            }
            size_t n = vec.len <= buf->cap ? vec.len : buf->cap;
            for (size_t i = 0; i < n; i++) {
                buf->chars[i].norm_cp = vec.items[i].norm_cp;
                buf->chars[i].orig_cp = vec.items[i].orig_cp;
                buf->chars[i].x0 = vec.items[i].x0;
                buf->chars[i].y0 = vec.items[i].y0;
                buf->chars[i].x1 = vec.items[i].x1;
                buf->chars[i].y1 = vec.items[i].y1;
            }
            buf->len = n;
        }
        niro_char_vec_free(&vec);
        LeaveCriticalSection(&eng->lock);
        return ok;
    }

    if (ensure_fallback_open_unlocked(eng)) {
        int32_t cnt = 0;
        FbTextChar *fc = fallback_client_extract_text(eng->fallback, page_index, &cnt);
        if (fc && cnt > 0) {
            if ((size_t)cnt > buf->cap) {
                PdfPageChar *nc = (PdfPageChar *)realloc(buf->chars, (size_t)cnt * sizeof(PdfPageChar));
                if (nc) { buf->chars = nc; buf->cap = (size_t)cnt; }
            }
            bool last_sp = true;
            for (int32_t i = 0; i < cnt && buf->len < buf->cap; i++) {
                uint32_t cp = fc[i].cp;
                if (cp == 0 || cp == 0x00AD) continue;
                if (niro_is_space(cp)) {
                    if (!last_sp) {
                        buf->chars[buf->len++] = (PdfPageChar){ ' ', ' ', fc[i].x0, fc[i].y0, fc[i].x1, fc[i].y1 };
                        last_sp = true;
                    }
                    continue;
                }
                last_sp = false;
                buf->chars[buf->len++] = (PdfPageChar){
                    niro_normalize_char(cp, match_case), cp, fc[i].x0, fc[i].y0, fc[i].x1, fc[i].y1
                };
                if (fc[i].newline_after && !last_sp && buf->len < buf->cap) {
                    buf->chars[buf->len++] = (PdfPageChar){ ' ', ' ', 0, 0, 0, 0 };
                    last_sp = true;
                }
            }
        }
        free(fc);
        LeaveCriticalSection(&eng->lock);
        return true;
    }
    LeaveCriticalSection(&eng->lock);
    return false;
}

/* --- Thumbnail rendering --- */

HBITMAP pdf_engine_render_thumbnail(
    PdfEngineState *eng, int32_t page_index, int max_w, int max_h,
    ReadingTheme theme, int *out_w, int *out_h)
{
    if (!eng || !eng->is_open || page_index < 0 || page_index >= eng->page_count) return NULL;
    if (max_w < 8) max_w = 120;
    if (max_h < 8) max_h = 160;

    UI_LOCK(eng);
    HBITMAP hbmp = NULL;
    if (eng->core && eng->renderer) {
        NiroPageInfo pi;
        if (niro_core_get_page_info(eng->core, page_index, &pi)) {
            float pw = pi.crop_box.x1 - pi.crop_box.x0;
            float ph = pi.crop_box.y1 - pi.crop_box.y0;
            if (pw > 1.0f && ph > 1.0f) {
                float sx = (float)max_w / pw, sy = (float)max_h / ph;
                float scale = sx < sy ? sx : sy;
                int tw = (int)floorf(pw * scale + 0.5f), th = (int)floorf(ph * scale + 0.5f);
                if (tw < 1) tw = 1; if (th < 1) th = 1;
                BITMAPINFO bmi; memset(&bmi, 0, sizeof(bmi));
                bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
                bmi.bmiHeader.biWidth = tw; bmi.bmiHeader.biHeight = -th;
                bmi.bmiHeader.biPlanes = 1; bmi.bmiHeader.biBitCount = 32;
                bmi.bmiHeader.biCompression = BI_RGB;
                void *bits = NULL;
                HDC sdc = GetDC(NULL);
                hbmp = CreateDIBSection(sdc, &bmi, DIB_RGB_COLORS, &bits, NULL, 0);
                ReleaseDC(NULL, sdc);
                if (hbmp && bits) {
                    if (niro_render_page_to_bgra(
                            eng->renderer, eng->core, page_index,
                            (uint8_t *)bits, tw, th, 0, (double)scale, 0, 0,
                            pi.crop_box, false, 0, th) == NIRO_RENDER_OK) {
                        if (theme != THEME_LIGHT) apply_theme_filter_sse2((uint8_t *)bits, tw * th, theme);
                        if (out_w) *out_w = tw;
                        if (out_h) *out_h = th;
                    } else {
                        DeleteObject(hbmp);
                        hbmp = NULL;
                    }
                }
            }
        }
    }
    if (!hbmp && ensure_fallback_open_unlocked(eng)) {
        int tw = 0, th = 0;
        const uint8_t *shm = fallback_client_render_thumb(eng->fallback, page_index, max_w, max_h, (int)theme, &tw, &th);
        if (shm && tw > 0 && th > 0) {
            eng->fallback_last_use_tick = GetTickCount64();
            BITMAPINFO bmi; memset(&bmi, 0, sizeof(bmi));
            bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
            bmi.bmiHeader.biWidth = tw; bmi.bmiHeader.biHeight = -th;
            bmi.bmiHeader.biPlanes = 1; bmi.bmiHeader.biBitCount = 32;
            bmi.bmiHeader.biCompression = BI_RGB;
            void *bits = NULL;
            HDC sdc = GetDC(NULL);
            hbmp = CreateDIBSection(sdc, &bmi, DIB_RGB_COLORS, &bits, NULL, 0);
            ReleaseDC(NULL, sdc);
            if (hbmp && bits) {
                memcpy(bits, shm, (size_t)tw * (size_t)th * 4);
                if (out_w) *out_w = tw;
                if (out_h) *out_h = th;
            }
        } else if (!fallback_client_is_running(eng->fallback)) {
            eng->fallback_doc_open = false;
        }
    }
    UI_UNLOCK(eng);
    return hbmp;
}

/* --- Outline (bookmarks) --- */

PdfOutlineNode *pdf_engine_load_outline(PdfEngineState *eng) {
    if (!eng) return NULL;
    UI_LOCK(eng);
    if (!eng->is_open) { UI_UNLOCK(eng); return NULL; }
    PdfOutlineNode *root = NULL;
    if (eng->core) root = niro_core_load_outline(eng->core);
    else if (ensure_fallback_open_unlocked(eng)) root = fallback_client_load_outline(eng->fallback);
    UI_UNLOCK(eng);
    return root;
}

void pdf_engine_free_outline(PdfOutlineNode *root) {
    while (root) {
        PdfOutlineNode *next = root->next_sibling;
        if (root->first_child) pdf_engine_free_outline(root->first_child);
        free(root->title);
        free(root);
        root = next;
    }
}

/* --- Viewport <-> PDF coordinate mapping & interaction --- */

bool pdf_engine_viewport_to_page_pt(
    PdfEngineState *eng, const ViewportLayout *vp, ViewMode mode, int32_t current_page,
    int view_w, int view_h, double scroll_x_px, double scroll_y_px, double px_per_pt,
    int pt_x, int pt_y, int32_t *out_page_index, float *out_page_x, float *out_page_y)
{
    if (!eng || !eng->is_open || !vp || vp->page_count <= 0 || px_per_pt <= 0.0) return false;
    int32_t pidx = current_page;
    int px0 = 0, py0 = 0, pw = 0, ph = 0;

    if (mode == VIEW_SINGLE_PAGE) {
        if (pidx < 0 || pidx >= vp->page_count) return false;
        pdf_engine_single_page_layout(vp, pidx, view_w, view_h, px_per_pt, 24.0, scroll_x_px, scroll_y_px,
                                      &px0, &py0, &pw, &ph, NULL, NULL);
        if (pt_x < px0 || pt_x >= px0 + pw || pt_y < py0 || pt_y >= py0 + ph) return false;
    } else if (mode == VIEW_TWO_PAGE) {
        int32_t lidx = -1, ridx = -1;
        int lx = 0, ly = 0, lw = 0, lh = 0, rx = 0, ry = 0, rw = 0, rh = 0;
        pdf_engine_two_page_layout(vp, current_page, view_w, view_h, px_per_pt, 24.0, 12.0,
                                   scroll_x_px, scroll_y_px, &lidx, &ridx,
                                   &lx, &ly, &lw, &lh, &rx, &ry, &rw, &rh, NULL, NULL);
        if (lidx >= 0 && pt_x >= lx && pt_x < lx + lw && pt_y >= ly && pt_y < ly + lh) {
            pidx = lidx; px0 = lx; py0 = ly; pw = lw; ph = lh;
        } else if (ridx >= 0 && pt_x >= rx && pt_x < rx + rw && pt_y >= ry && pt_y < ry + rh) {
            pidx = ridx; px0 = rx; py0 = ry; pw = rw; ph = rh;
        } else return false;
    } else {
        double abs_y = scroll_y_px + (double)pt_y;
        pidx = viewport_page_at_y_pts(vp, (float)(abs_y / px_per_pt));
        float dw = 612.0f, dh = 792.0f;
        viewport_get_page_display_size(vp, pidx, &dw, &dh);
        pw = (int)ceil((double)dw * px_per_pt); ph = (int)ceil((double)dh * px_per_pt);
        double max_w_px = viewport_max_width_px(vp, px_per_pt);
        px0 = (int)floor(((double)view_w > max_w_px ? ((double)view_w - pw) * 0.5 : (max_w_px - pw) * 0.5) - scroll_x_px);
        py0 = (int)floor(viewport_get_page_y_px(vp, pidx, px_per_pt) - scroll_y_px);
        if (pt_x < px0 || pt_x >= px0 + pw || pt_y < py0 || pt_y >= py0 + ph) return false;
    }

    UI_LOCK(eng);
    NiroRectF bounds = { 0, 0, 612.0f, 792.0f };
    get_effective_bounds_unlocked(eng, pidx, &bounds);
    UI_UNLOCK(eng);

    GeoMat ctm = compute_page_geo_matrix(bounds, vp->rotation_steps, px_per_pt, (float)px0, (float)py0);
    float px = 0, py = 0;
    geo_inv_pt(ctm, (float)pt_x, (float)pt_y, &px, &py);
    if (out_page_index) *out_page_index = pidx;
    if (out_page_x) *out_page_x = px;
    if (out_page_y) *out_page_y = py;
    return true;
}

bool pdf_engine_hit_test_link(PdfEngineState *eng, int32_t page_index, float page_x, float page_y, PdfLinkTarget *out_link) {
    if (!eng || !out_link) return false;
    UI_LOCK(eng);
    if (!eng->is_open) { UI_UNLOCK(eng); return false; }
    ensure_cache_page(eng, page_index, false, true);
    for (int32_t i = 0; i < eng->cache_link_count; i++) {
        const NiroCoreLink *l = &eng->cache_links[i];
        if (page_x >= l->rect.x0 && page_x <= l->rect.x1 && page_y >= l->rect.y0 && page_y <= l->rect.y1) {
            memset(out_link, 0, sizeof(*out_link));
            out_link->is_internal = l->is_internal;
            out_link->target_page = l->target_page;
            strncpy_s(out_link->uri, sizeof(out_link->uri), l->uri, _TRUNCATE);
            UI_UNLOCK(eng);
            return true;
        }
    }
    UI_UNLOCK(eng);
    return false;
}

int32_t pdf_engine_hit_test_char(PdfEngineState *eng, int32_t page_index, float page_x, float page_y, float tolerance_pts) {
    if (!eng) return -1;
    UI_LOCK(eng);
    if (!eng->is_open) { UI_UNLOCK(eng); return -1; }
    ensure_cache_page(eng, page_index, true, false);
    if (!eng->cache_chars || eng->cache_char_count <= 0) { UI_UNLOCK(eng); return -1; }
    int32_t best = -1;
    float best_d2 = tolerance_pts * tolerance_pts;
    for (int32_t i = 0; i < eng->cache_char_count; i++) {
        NiroRectF r = eng->cache_chars[i].rect;
        if (page_x >= r.x0 && page_x <= r.x1 && page_y >= r.y0 && page_y <= r.y1) {
            UI_UNLOCK(eng);
            return i;
        }
        float cx = (r.x0 + r.x1) * 0.5f, cy = (r.y0 + r.y1) * 0.5f;
        float d2 = (page_x - cx) * (page_x - cx) + (page_y - cy) * (page_y - cy);
        if (d2 < best_d2) { best_d2 = d2; best = i; }
    }
    UI_UNLOCK(eng);
    return best;
}

bool pdf_engine_get_word_bounds(PdfEngineState *eng, int32_t page_index, int32_t char_index, int32_t *out_start, int32_t *out_count) {
    if (!eng || char_index < 0) return false;
    UI_LOCK(eng);
    if (!eng->is_open) { UI_UNLOCK(eng); return false; }
    ensure_cache_page(eng, page_index, true, false);
    if (!eng->cache_chars || char_index >= eng->cache_char_count) { UI_UNLOCK(eng); return false; }
    if (!niro_is_word_char(eng->cache_chars[char_index].cp)) {
        if (out_start) *out_start = char_index;
        if (out_count) *out_count = 1;
        UI_UNLOCK(eng);
        return true;
    }
    int32_t s = char_index;
    while (s > 0 && niro_is_word_char(eng->cache_chars[s - 1].cp)) s--;
    int32_t e = char_index;
    while (e + 1 < eng->cache_char_count && niro_is_word_char(eng->cache_chars[e + 1].cp)) e++;
    if (out_start) *out_start = s;
    if (out_count) *out_count = e - s + 1;
    UI_UNLOCK(eng);
    return true;
}

void pdf_engine_set_study_highlights(PdfEngineState *eng, const PdfStudyHighlight *items, int32_t count) {
    if (!eng) return;
    UI_LOCK(eng);
    free(eng->study_hl);
    eng->study_hl = NULL;
    eng->study_hl_count = 0;
    if (items && count > 0) {
        eng->study_hl = (PdfStudyHighlight *)malloc((size_t)count * sizeof(PdfStudyHighlight));
        if (eng->study_hl) {
            memcpy(eng->study_hl, items, (size_t)count * sizeof(PdfStudyHighlight));
            eng->study_hl_count = count;
        }
    }
    UI_UNLOCK(eng);
}

bool pdf_engine_get_selection_bounds(PdfEngineState *eng, const PdfTextSelection *sel, float *x0, float *y0, float *x1, float *y1) {
    if (!eng || !sel || sel->char_count <= 0 || sel->page_index < 0) return false;
    UI_LOCK(eng);
    if (!eng->is_open) { UI_UNLOCK(eng); return false; }
    ensure_cache_page(eng, sel->page_index, true, false);
    if (!eng->cache_chars || eng->cache_char_count <= 0) { UI_UNLOCK(eng); return false; }
    int32_t s = sel->start_char < 0 ? 0 : sel->start_char;
    int32_t e = s + sel->char_count;
    if (e > eng->cache_char_count) e = eng->cache_char_count;
    if (s >= e) { UI_UNLOCK(eng); return false; }
    float bx0 = 1e9f, by0 = 1e9f, bx1 = -1e9f, by1 = -1e9f;
    for (int32_t i = s; i < e; i++) {
        NiroRectF r = eng->cache_chars[i].rect;
        if (r.x1 <= r.x0 && r.y1 <= r.y0) continue;
        if (r.x0 < bx0) bx0 = r.x0;
        if (r.y0 < by0) by0 = r.y0;
        if (r.x1 > bx1) bx1 = r.x1;
        if (r.y1 > by1) by1 = r.y1;
    }
    UI_UNLOCK(eng);
    if (bx1 <= bx0 || by1 <= by0) return false;
    if (x0) *x0 = bx0; if (y0) *y0 = by0; if (x1) *x1 = bx1; if (y1) *y1 = by1;
    return true;
}

wchar_t *pdf_engine_copy_selection_text(PdfEngineState *eng, int32_t page_index, int32_t start_char, int32_t char_count) {
    if (!eng || start_char < 0 || char_count <= 0) return NULL;
    UI_LOCK(eng);
    if (!eng->is_open) { UI_UNLOCK(eng); return NULL; }
    ensure_cache_page(eng, page_index, true, false);
    if (!eng->cache_chars || start_char >= eng->cache_char_count) { UI_UNLOCK(eng); return NULL; }
    int32_t end = start_char + char_count;
    if (end > eng->cache_char_count) end = eng->cache_char_count;
    wchar_t *buf = (wchar_t *)malloc(((size_t)(end - start_char) * 2 + 4) * sizeof(wchar_t));
    if (!buf) { UI_UNLOCK(eng); return NULL; }
    size_t len = 0;
    for (int32_t i = start_char; i < end; i++) {
        uint32_t cp = eng->cache_chars[i].cp;
        if (cp == 0) continue;
        if (cp <= 0xFFFF) buf[len++] = (wchar_t)cp;
        else if (cp <= 0x10FFFF) {
            uint32_t u = cp - 0x10000;
            buf[len++] = (wchar_t)(0xD800 + (u >> 10));
            buf[len++] = (wchar_t)(0xDC00 + (u & 0x3FF));
        }
        if (eng->cache_chars[i].newline_after && i + 1 < end) { buf[len++] = L'\r'; buf[len++] = L'\n'; }
    }
    buf[len] = L'\0';
    UI_UNLOCK(eng);
    return buf;
}

/* --- Banded printing (uses NiroRender Fast-Path or sandboxed fallback at <= 300 DPI) --- */

bool pdf_engine_render_page_for_print(PdfEngineState *eng, HDC printer_dc, int32_t page_index, int32_t rot_steps) {
    if (!eng || !printer_dc || page_index < 0) return false;
    UI_LOCK(eng);
    if (!eng->is_open || page_index >= eng->page_count) { UI_UNLOCK(eng); return false; }

    int pr_w = GetDeviceCaps(printer_dc, HORZRES);
    int pr_h = GetDeviceCaps(printer_dc, VERTRES);
    int dpi_x = GetDeviceCaps(printer_dc, LOGPIXELSX);
    int dpi_y = GetDeviceCaps(printer_dc, LOGPIXELSY);
    if (pr_w <= 0 || pr_h <= 0) { UI_UNLOCK(eng); return false; }
    if (dpi_x <= 0) dpi_x = 300;
    if (dpi_y <= 0) dpi_y = 300;

    NiroRectF bounds = { 0, 0, 612.0f, 792.0f };
    get_effective_bounds_unlocked(eng, page_index, &bounds);
    float raw_w = bounds.x1 - bounds.x0, raw_h = bounds.y1 - bounds.y0;
    int nr = ((rot_steps % 4) + 4) % 4;
    bool swap = (nr == 1 || nr == 3);
    double page_w_pt = swap ? raw_h : raw_w;
    double page_h_pt = swap ? raw_w : raw_h;
    double dest_scale = fmin((double)pr_w / page_w_pt, (double)pr_h / page_h_pt);
    int dest_w = (int)floor(page_w_pt * dest_scale), dest_h = (int)floor(page_h_pt * dest_scale);
    if (dest_w < 1) dest_w = 1; if (dest_h < 1) dest_h = 1;
    int dest_x0 = (pr_w - dest_w) / 2, dest_y0 = (pr_h - dest_h) / 2;

    double eff_dpi = fmin(300.0, fmax((double)dpi_x, (double)dpi_y));
    double rast_ppp = eff_dpi / 72.0;
    int rast_w = (int)ceil(page_w_pt * rast_ppp), rast_h = (int)ceil(page_h_pt * rast_ppp);
    if (rast_w > dest_w) { rast_w = dest_w; rast_h = dest_h; rast_ppp = dest_scale; }
    if (rast_w < 1) rast_w = 1; if (rast_h < 1) rast_h = 1;

    const int BAND_H = 256;
    uint8_t *band = (uint8_t *)malloc((size_t)rast_w * (size_t)BAND_H * 4);
    if (!band) { UI_UNLOCK(eng); return false; }

    BITMAPINFO bmi; memset(&bmi, 0, sizeof(bmi));
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = rast_w;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    bool ok = true;
    for (int by = 0; by < rast_h; by += BAND_H) {
        int bh = rast_h - by;
        if (bh > BAND_H) bh = BAND_H;
        bool drew = false;
        if (eng->core && eng->renderer) {
            NiroPageInfo pi;
            if (niro_core_get_page_info(eng->core, page_index, &pi)) {
                NiroRectF pdf_crop = { pi.crop_box.x0 + bounds.x0, pi.crop_box.y1 - bounds.y1,
                                       pi.crop_box.x0 + bounds.x1, pi.crop_box.y1 - bounds.y0 };
                drew = (niro_render_page_to_bgra(eng->renderer, eng->core, page_index,
                        band, rast_w, bh, nr, rast_ppp, 0, -by, pdf_crop, true, 0, bh) == NIRO_RENDER_OK);
            }
        }
        if (!drew && ensure_fallback_open_unlocked(eng)) {
            float x0, y0, x1, y1;
            const uint8_t *shm = fallback_client_render_band(
                eng->fallback, page_index, rast_w, by, bh, nr, 0, eng->auto_crop, rast_ppp, 0.0f, &x0, &y0, &x1, &y1);
            if (shm) { memcpy(band, shm, (size_t)rast_w * (size_t)bh * 4); drew = true; }
        }
        if (!drew) { ok = false; break; }
        bmi.bmiHeader.biHeight = -bh;
        int dy0 = dest_y0 + (int)lround(((double)by / (double)rast_h) * (double)dest_h);
        int dy1 = dest_y0 + (int)lround(((double)(by + bh) / (double)rast_h) * (double)dest_h);
        StretchDIBits(printer_dc, dest_x0, dy0, dest_w, (dy1 - dy0 > 0 ? dy1 - dy0 : 1), 0, 0, rast_w, bh, band, &bmi, DIB_RGB_COLORS, SRCCOPY);
    }
    free(band);
    UI_UNLOCK(eng);
    return ok;
}

bool pdf_engine_create_encrypted_test_pdf(const wchar_t *src_pdf, const wchar_t *dst_pdf, const char *user_pw) {
    FallbackClient *fc = fallback_client_create();
    if (!fc) return false;
    bool ok = fallback_client_create_encrypted_test_pdf(fc, src_pdf, dst_pdf, user_pw);
    fallback_client_destroy(fc);
    return ok;
}
