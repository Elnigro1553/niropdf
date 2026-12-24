#include "pdf_engine.h"
#include "mupdf/fitz.h"
#include "mupdf/pdf.h"
#include <emmintrin.h>

/* Stubs for optional libarchive support disabled in stripped MuPDF build */
int fz_is_libarchive_archive(fz_context *ctx, fz_stream *file) { (void)ctx; (void)file; return 0; }
fz_archive *fz_open_libarchive_archive_with_stream(fz_context *ctx, fz_stream *file) { (void)ctx; (void)file; return NULL; }

typedef struct CachedChar {
    uint32_t cp;
    fz_rect rect;
    uint8_t newline_after;
} CachedChar;

struct PdfEngineState {
    CRITICAL_SECTION lock;
    volatile LONG ui_priority;

    NiroMuHeap mu_heap;
    fz_alloc_context mu_alloc;
    fz_context *ctx;
    fz_document *doc;
    wchar_t path_w[MAX_PATH * 2];
    int32_t page_count;
    size_t store_limit;

    /* Single reusable top-down BGRA32 DIBSection band (width x NIRO_BAND_HEIGHT) */
    HBITMAP band_bmp;
    HDC band_dc;
    uint8_t *band_bits;
    int band_w;
    int band_h;
    int paint_counter;

    /* Lazy 1-page interaction cache (freed on page change / doc close) */
    int32_t cache_page_index;
    bool cache_has_text;
    bool cache_has_links;
    fz_rect cache_bounds;
    CachedChar *cache_chars;
    int32_t cache_char_count;
    fz_link *cache_links;

    /* Non-destructive white-margin auto-crop (2-slot cache for book spreads) */
    bool auto_crop;
    int32_t crop_cache_page[2];
    fz_rect crop_cache_rect[2];
};

#define UI_LOCK(eng)   do { InterlockedIncrement(&(eng)->ui_priority); EnterCriticalSection(&(eng)->lock); } while (0)
#define UI_UNLOCK(eng) do { LeaveCriticalSection(&(eng)->lock); InterlockedDecrement(&(eng)->ui_priority); } while (0)

/* --- Windows system font fallback (keeps binary tiny without Noto/CJK bloat) --- */

static fz_font *win_load_font_file(fz_context *ctx, const char *name, const wchar_t *file_name, int index) {
    wchar_t win_dir[MAX_PATH];
    UINT n = GetWindowsDirectoryW(win_dir, MAX_PATH);
    if (n == 0 || n >= MAX_PATH - 32) return NULL;

    wchar_t full_w[MAX_PATH];
    swprintf(full_w, MAX_PATH, L"%s\\Fonts\\%s", win_dir, file_name);
    if (GetFileAttributesW(full_w) == INVALID_FILE_ATTRIBUTES)
        return NULL;

    char *full_u8 = niro_wide_to_utf8(full_w);
    if (!full_u8) return NULL;

    fz_font *font = NULL;
    fz_try(ctx) {
        font = fz_new_font_from_file(ctx, name, full_u8, index, 0);
    }
    fz_catch(ctx) {
        font = NULL;
    }
    free(full_u8);
    return font;
}

static fz_font *win_load_system_font(fz_context *ctx, const char *name, int bold, int italic, int needs_exact_metrics) {
    (void)needs_exact_metrics;
    const wchar_t *candidate = NULL;
    if (name && (strstr(name, "Courier") || strstr(name, "Mono") || strstr(name, "Consolas"))) {
        if (bold && italic) candidate = L"courbi.ttf";
        else if (bold) candidate = L"courbd.ttf";
        else if (italic) candidate = L"couri.ttf";
        else candidate = L"cour.ttf";
    } else if (name && (strstr(name, "Times") || strstr(name, "Serif") || strstr(name, "Georgia") || strstr(name, "Cambria"))) {
        if (bold && italic) candidate = L"timesbi.ttf";
        else if (bold) candidate = L"timesbd.ttf";
        else if (italic) candidate = L"timesi.ttf";
        else candidate = L"times.ttf";
    } else {
        if (bold && italic) candidate = L"arialbi.ttf";
        else if (bold) candidate = L"arialbd.ttf";
        else if (italic) candidate = L"ariali.ttf";
        else candidate = L"arial.ttf";
    }
    return win_load_font_file(ctx, name ? name : "SystemFallback", candidate, 0);
}

static fz_font *win_load_system_cjk_font(fz_context *ctx, const char *name, int ordering, int serif) {
    (void)serif;
    const wchar_t *c = L"msyh.ttc";
    if (ordering == FZ_ADOBE_JAPAN) c = L"YuGothR.ttc";
    else if (ordering == FZ_ADOBE_KOREA) c = L"malgun.ttf";
    else if (ordering == FZ_ADOBE_CNS) c = L"msjh.ttc";
    fz_font *f = win_load_font_file(ctx, name ? name : "SystemCJK", c, 0);
    if (!f && wcscmp(c, L"msgothic.ttc") != 0)
        f = win_load_font_file(ctx, name ? name : "SystemCJK", L"msgothic.ttc", 0);
    return f;
}

static fz_font *win_load_system_fallback_font(fz_context *ctx, int script, int language, int serif, int bold, int italic) {
    (void)language;
    const wchar_t *candidate = NULL;
    switch (script) {
#ifdef UCDN_SCRIPT_ARABIC
        case UCDN_SCRIPT_ARABIC:
            candidate = bold ? L"tahomabd.ttf" : L"tahoma.ttf";
            break;
#endif
#ifdef UCDN_SCRIPT_HEBREW
        case UCDN_SCRIPT_HEBREW:
            candidate = bold ? L"arialbd.ttf" : L"arial.ttf";
            break;
#endif
#ifdef UCDN_SCRIPT_THAI
        case UCDN_SCRIPT_THAI:
            candidate = bold ? L"leelawdb.ttf" : L"leelawui.ttf";
            break;
#endif
#ifdef UCDN_SCRIPT_DEVANAGARI
        case UCDN_SCRIPT_DEVANAGARI:
#ifdef UCDN_SCRIPT_BENGALI
        case UCDN_SCRIPT_BENGALI:
#endif
#ifdef UCDN_SCRIPT_GURMUKHI
        case UCDN_SCRIPT_GURMUKHI:
#endif
#ifdef UCDN_SCRIPT_GUJARATI
        case UCDN_SCRIPT_GUJARATI:
#endif
#ifdef UCDN_SCRIPT_TAMIL
        case UCDN_SCRIPT_TAMIL:
#endif
#ifdef UCDN_SCRIPT_TELUGU
        case UCDN_SCRIPT_TELUGU:
#endif
#ifdef UCDN_SCRIPT_KANNADA
        case UCDN_SCRIPT_KANNADA:
#endif
#ifdef UCDN_SCRIPT_MALAYALAM
        case UCDN_SCRIPT_MALAYALAM:
#endif
            candidate = bold ? L"NirmalaB.ttf" : L"Nirmala.ttf";
            break;
#endif
#ifdef UCDN_SCRIPT_ETHIOPIC
        case UCDN_SCRIPT_ETHIOPIC:
            candidate = bold ? L"ebrimabd.ttf" : L"ebrima.ttf";
            break;
#endif
#ifdef UCDN_SCRIPT_COMMON
        case UCDN_SCRIPT_COMMON:
            candidate = L"seguisym.ttf";
            break;
#endif
        default:
            break;
    }
    if (candidate) {
        fz_font *f = win_load_font_file(ctx, "SystemScriptFallback", candidate, 0);
        if (f) return f;
    }
    return win_load_system_font(ctx, serif ? "Times" : "Arial", bold, italic, 0);
}

/* --- Shared geometry matrix for render, highlights, selection and link hit-test --- */

static fz_matrix pdf_compute_page_matrix(fz_rect bounds, int rot_steps, double px_per_pt, float origin_x, float origin_y) {
    int norm_rot = ((rot_steps % 4) + 4) % 4;
    float w = bounds.x1 - bounds.x0;
    float h = bounds.y1 - bounds.y0;
    fz_matrix m = fz_pre_translate(fz_identity, -bounds.x0, -bounds.y0);
    if (norm_rot == 1) {
        m = fz_concat(m, fz_rotate(90.0f));
        m = fz_concat(m, fz_translate(h, 0.0f));
    } else if (norm_rot == 2) {
        m = fz_concat(m, fz_rotate(180.0f));
        m = fz_concat(m, fz_translate(w, h));
    } else if (norm_rot == 3) {
        m = fz_concat(m, fz_rotate(270.0f));
        m = fz_concat(m, fz_translate(0.0f, w));
    }
    m = fz_concat(m, fz_scale((float)px_per_pt, (float)px_per_pt));
    m.e += origin_x;
    m.f += origin_y;
    return m;
}

static fz_rect transform_pdf_rect_to_px(fz_rect r, fz_matrix m) {
    fz_point p0 = fz_transform_point(fz_make_point(r.x0, r.y0), m);
    fz_point p1 = fz_transform_point(fz_make_point(r.x1, r.y0), m);
    fz_point p2 = fz_transform_point(fz_make_point(r.x0, r.y1), m);
    fz_point p3 = fz_transform_point(fz_make_point(r.x1, r.y1), m);
    fz_rect out;
    out.x0 = fz_min(fz_min(p0.x, p1.x), fz_min(p2.x, p3.x));
    out.y0 = fz_min(fz_min(p0.y, p1.y), fz_min(p2.y, p3.y));
    out.x1 = fz_max(fz_max(p0.x, p1.x), fz_max(p2.x, p3.x));
    out.y1 = fz_max(fz_max(p0.y, p1.y), fz_max(p2.y, p3.y));
    return out;
}

static fz_rect quad_to_rect(fz_quad q) {
    fz_rect r;
    r.x0 = fz_min(fz_min(q.ul.x, q.ur.x), fz_min(q.ll.x, q.lr.x));
    r.y0 = fz_min(fz_min(q.ul.y, q.ur.y), fz_min(q.ll.y, q.lr.y));
    r.x1 = fz_max(fz_max(q.ul.x, q.ur.x), fz_max(q.ll.x, q.lr.x));
    r.y1 = fz_max(fz_max(q.ul.y, q.ur.y), fz_max(q.ll.y, q.lr.y));
    return r;
}

/* --- SSE2 color filters (Sepia / Dark) directly on BGRA32 DIBSection memory --- */

static void apply_theme_filter_sse2(uint8_t *bgra, int pixel_count, ReadingTheme theme) {
    if (theme == THEME_LIGHT || pixel_count <= 0)
        return;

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

static void fill_rect_bgra(uint8_t *bits, int band_w, int band_h, int x0, int y0, int x1, int y1, uint32_t bgra) {
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > band_w) x1 = band_w;
    if (y1 > band_h) y1 = band_h;
    if (x0 >= x1 || y0 >= y1) return;

    for (int y = y0; y < y1; y++) {
        uint32_t *row = (uint32_t *)(bits + (size_t)y * (size_t)band_w * 4);
        for (int x = x0; x < x1; x++) {
            row[x] = bgra;
        }
    }
}

static void blend_rect_bgra(uint8_t *bits, int band_w, int band_h, int x0, int y0, int x1, int y1, uint8_t r, uint8_t g, uint8_t b, uint8_t alpha) {
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > band_w) x1 = band_w;
    if (y1 > band_h) y1 = band_h;
    if (x0 >= x1 || y0 >= y1) return;

    uint32_t inv = 255u - (uint32_t)alpha;
    uint32_t a = (uint32_t)alpha;
    for (int y = y0; y < y1; y++) {
        uint8_t *p = bits + ((size_t)y * (size_t)band_w + (size_t)x0) * 4;
        for (int x = x0; x < x1; x++, p += 4) {
            p[0] = (uint8_t)((p[0] * inv + b * a) >> 8);
            p[1] = (uint8_t)((p[1] * inv + g * a) >> 8);
            p[2] = (uint8_t)((p[2] * inv + r * a) >> 8);
            p[3] = 255;
        }
    }
}

static void free_band_dib(PdfEngineState *eng) {
    if (eng->band_dc) { DeleteDC(eng->band_dc); eng->band_dc = NULL; }
    if (eng->band_bmp) { DeleteObject(eng->band_bmp); eng->band_bmp = NULL; }
    eng->band_bits = NULL;
    eng->band_w = 0;
    eng->band_h = 0;
}

static bool ensure_band_dib(PdfEngineState *eng, HDC hdc_ref, int w, int h) {
    if (w < 1) w = 1;
    if (h < 1) h = 1;
    if (eng->band_bmp && eng->band_w == w && eng->band_h == h)
        return true;

    free_band_dib(eng);

    BITMAPINFO bmi;
    memset(&bmi, 0, sizeof(bmi));
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = w;
    bmi.bmiHeader.biHeight = -h;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    void *bits = NULL;
    HBITMAP bmp = CreateDIBSection(hdc_ref, &bmi, DIB_RGB_COLORS, &bits, NULL, 0);
    if (!bmp || !bits) {
        if (bmp) DeleteObject(bmp);
        return false;
    }
    HDC dc = CreateCompatibleDC(hdc_ref);
    if (!dc) {
        DeleteObject(bmp);
        return false;
    }
    SelectObject(dc, bmp);

    eng->band_bmp = bmp;
    eng->band_dc = dc;
    eng->band_bits = (uint8_t *)bits;
    eng->band_w = w;
    eng->band_h = h;
    return true;
}

static uint32_t colorref_to_bgra(COLORREF c) {
    return 0xFF000000u | ((uint32_t)GetRValue(c) << 16) | ((uint32_t)GetGValue(c) << 8) | (uint32_t)GetBValue(c);
}

/* --- Interaction cache (1 active page max, freed on page change) --- */

static void clear_crop_cache_unlocked(PdfEngineState *eng) {
    if (!eng) return;
    eng->crop_cache_page[0] = -1;
    eng->crop_cache_page[1] = -1;
    eng->crop_cache_rect[0] = fz_empty_rect;
    eng->crop_cache_rect[1] = fz_empty_rect;
}

static fz_rect compute_effective_bounds_unlocked(
    PdfEngineState *eng,
    fz_page *page,
    fz_display_list *dl,
    int32_t page_index,
    fz_rect raw_bounds)
{
    if (!eng || !eng->auto_crop)
        return raw_bounds;
    if (eng->crop_cache_page[0] == page_index)
        return eng->crop_cache_rect[0];
    if (eng->crop_cache_page[1] == page_index)
        return eng->crop_cache_rect[1];

    fz_rect eff = raw_bounds;
    fz_rect ink = fz_empty_rect;
    fz_device *bdev = NULL;
    fz_try(eng->ctx) {
        bdev = fz_new_bbox_device(eng->ctx, &ink);
        if (dl) {
            fz_run_display_list(eng->ctx, dl, bdev, fz_identity, fz_infinite_rect, NULL);
        } else if (page) {
            fz_run_page_contents(eng->ctx, page, bdev, fz_identity, NULL);
            fz_run_page_annots(eng->ctx, page, bdev, fz_identity, NULL);
        }
        fz_close_device(eng->ctx, bdev);
    }
    fz_always(eng->ctx) {
        fz_drop_device(eng->ctx, bdev);
    }
    fz_catch(eng->ctx) {
        ink = fz_empty_rect;
    }

    if (!fz_is_empty_rect(ink) && !fz_is_infinite_rect(ink)) {
        ink = fz_intersect_rect(ink, raw_bounds);
        if (!fz_is_empty_rect(ink) && (ink.x1 - ink.x0) >= 16.0f && (ink.y1 - ink.y0) >= 16.0f) {
            const float pad = 10.0f;
            eff.x0 = fz_max(raw_bounds.x0, ink.x0 - pad);
            eff.y0 = fz_max(raw_bounds.y0, ink.y0 - pad);
            eff.x1 = fz_min(raw_bounds.x1, ink.x1 + pad);
            eff.y1 = fz_min(raw_bounds.y1, ink.y1 + pad);
        }
    }

    eng->crop_cache_page[1] = eng->crop_cache_page[0];
    eng->crop_cache_rect[1] = eng->crop_cache_rect[0];
    eng->crop_cache_page[0] = page_index;
    eng->crop_cache_rect[0] = eff;
    return eff;
}

static void clear_interaction_cache_unlocked(PdfEngineState *eng) {
    if (!eng) return;
    if (eng->cache_links && eng->ctx) {
        fz_drop_link(eng->ctx, eng->cache_links);
    }
    eng->cache_links = NULL;
    free(eng->cache_chars);
    eng->cache_chars = NULL;
    eng->cache_char_count = 0;
    eng->cache_has_text = false;
    eng->cache_has_links = false;
    eng->cache_page_index = -1;
}

void pdf_engine_clear_interaction_cache(PdfEngineState *eng) {
    if (!eng) return;
    UI_LOCK(eng);
    clear_interaction_cache_unlocked(eng);
    UI_UNLOCK(eng);
}

static void ensure_cache_page(PdfEngineState *eng, int32_t page_index, bool need_text, bool need_links) {
    if (!eng || !eng->doc || page_index < 0 || page_index >= eng->page_count)
        return;

    if (eng->cache_page_index != page_index) {
        clear_interaction_cache_unlocked(eng);
        eng->cache_page_index = page_index;
    }
    if ((!need_text || eng->cache_has_text) && (!need_links || eng->cache_has_links))
        return;

    fz_page *page = NULL;
    fz_stext_page *stext = NULL;
    fz_device *dev = NULL;
    fz_try(eng->ctx) {
        page = fz_load_page(eng->ctx, eng->doc, page_index);
        fz_rect raw_bounds = fz_bound_page(eng->ctx, page);
        eng->cache_bounds = compute_effective_bounds_unlocked(eng, page, NULL, page_index, raw_bounds);

        if (need_links && !eng->cache_has_links) {
            eng->cache_links = fz_load_links(eng->ctx, page);
            eng->cache_has_links = true;
        }

        if (need_text && !eng->cache_has_text) {
            fz_stext_options opts;
            memset(&opts, 0, sizeof(opts));
            opts.flags = FZ_STEXT_DEHYPHENATE;
            stext = fz_new_stext_page(eng->ctx, raw_bounds);
            dev = fz_new_stext_device(eng->ctx, stext, &opts);
            fz_run_page_contents(eng->ctx, page, dev, fz_identity, NULL);
            fz_close_device(eng->ctx, dev);

            int32_t cap = 1024;
            int32_t cnt = 0;
            CachedChar *arr = (CachedChar *)malloc((size_t)cap * sizeof(CachedChar));
            if (arr) {
                for (fz_stext_block *blk = stext->first_block; blk; blk = blk->next) {
                    if (blk->type != FZ_STEXT_BLOCK_TEXT) continue;
                    for (fz_stext_line *ln = blk->u.t.first_line; ln; ln = ln->next) {
                        for (fz_stext_char *ch = ln->first_char; ch; ch = ch->next) {
                            if (cnt >= cap) {
                                int32_t ncap = cap * 2;
                                CachedChar *na = (CachedChar *)realloc(arr, (size_t)ncap * sizeof(CachedChar));
                                if (!na) break;
                                arr = na;
                                cap = ncap;
                            }
                            arr[cnt].cp = (uint32_t)ch->c;
                            arr[cnt].rect = quad_to_rect(ch->quad);
                            arr[cnt].newline_after = (ch->next == NULL) ? 1 : 0;
                            cnt++;
                        }
                    }
                }
                eng->cache_chars = arr;
                eng->cache_char_count = cnt;
            }
            eng->cache_has_text = true;
        }
    }
    fz_always(eng->ctx) {
        fz_drop_device(eng->ctx, dev);
        fz_drop_stext_page(eng->ctx, stext);
        fz_drop_page(eng->ctx, page);
    }
    fz_catch(eng->ctx) {
        if (need_links) eng->cache_has_links = true;
        if (need_text) eng->cache_has_text = true;
    }
    fz_empty_store(eng->ctx);
}

static bool init_mu_context(PdfEngineState *eng) {
    eng->mu_heap.heap = HeapCreate(0, 0, 0);
    eng->mu_heap.live_bytes = 0;
    eng->mu_heap.peak_bytes = 0;
    if (!eng->mu_heap.heap)
        return false;

    eng->mu_alloc.user = &eng->mu_heap;
    eng->mu_alloc.malloc = niro_mu_malloc;
    eng->mu_alloc.realloc = niro_mu_realloc;
    eng->mu_alloc.free = niro_mu_free;

    eng->ctx = fz_new_context(&eng->mu_alloc, NULL, eng->store_limit);
    if (!eng->ctx) {
        HeapDestroy(eng->mu_heap.heap);
        eng->mu_heap.heap = NULL;
        return false;
    }
    fz_register_document_handlers(eng->ctx);
    fz_install_load_system_font_funcs(
        eng->ctx,
        win_load_system_font,
        win_load_system_cjk_font,
        win_load_system_fallback_font);
    return true;
}

static void destroy_mu_context(PdfEngineState *eng) {
    if (eng->ctx) {
        fz_drop_context(eng->ctx);
        eng->ctx = NULL;
    }
    if (eng->mu_heap.heap) {
        HeapDestroy(eng->mu_heap.heap);
        eng->mu_heap.heap = NULL;
    }
    eng->mu_heap.live_bytes = 0;
}

static void pdf_purge_all_caches(PdfEngineState *eng) {
    if (!eng || !eng->ctx) return;
    fz_empty_store(eng->ctx);
    fz_purge_glyph_cache(eng->ctx);
    if (eng->doc) {
        pdf_document *pdoc = pdf_specifics(eng->ctx, eng->doc);
        if (pdoc) {
            pdf_clear_xref(eng->ctx, pdoc);
            pdf_clear_xref(eng->ctx, pdoc);
        }
    }
    if (eng->mu_heap.heap) {
        HeapCompact(eng->mu_heap.heap, 0);
    }
}

/* --- Public lifecycle --- */

PdfEngineState *pdf_engine_create(size_t store_limit_bytes) {
    PdfEngineState *eng = (PdfEngineState *)calloc(1, sizeof(PdfEngineState));
    if (!eng) return NULL;
    InitializeCriticalSection(&eng->lock);
    eng->cache_page_index = -1;
    clear_crop_cache_unlocked(eng);
    eng->store_limit = store_limit_bytes > 0 ? store_limit_bytes : NIRO_MUPDF_STORE_BYTES;
    if (!init_mu_context(eng)) {
        DeleteCriticalSection(&eng->lock);
        free(eng);
        return NULL;
    }
    return eng;
}

void pdf_engine_destroy(PdfEngineState *eng) {
    if (!eng) return;
    pdf_engine_close(eng);
    free_band_dib(eng);
    destroy_mu_context(eng);
    DeleteCriticalSection(&eng->lock);
    free(eng);
}

static void close_unlocked(PdfEngineState *eng) {
    clear_interaction_cache_unlocked(eng);
    clear_crop_cache_unlocked(eng);
    if (eng->doc && eng->ctx) {
        fz_drop_document(eng->ctx, eng->doc);
        eng->doc = NULL;
    }
    eng->page_count = 0;
    eng->path_w[0] = L'\0';
    destroy_mu_context(eng);
    init_mu_context(eng);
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
    if (!eng || !path_w || !*path_w)
        return false;

    UI_LOCK(eng);
    close_unlocked(eng);

    char *path_u8 = niro_wide_to_utf8(path_w);
    if (!path_u8) {
        if (err_buf && err_cap) swprintf(err_buf, err_cap, L"No se pudo convertir la ruta UTF-8.");
        UI_UNLOCK(eng);
        return false;
    }

    fz_document *doc = NULL;
    int count = 0;
    float p0w = 612.0f, p0h = 792.0f;
    char err_u8[256] = {0};
    bool needs_pw = false;

    fz_try(eng->ctx) {
        doc = fz_open_document(eng->ctx, path_u8);
        if (fz_needs_password(eng->ctx, doc)) {
            if (!password_utf8 || !password_utf8[0] || !fz_authenticate_password(eng->ctx, doc, password_utf8)) {
                needs_pw = true;
                fz_throw(eng->ctx, FZ_ERROR_GENERIC, "PDF protegido con contraseña.");
            }
        }
        count = fz_count_pages(eng->ctx, doc);
        if (count <= 0) {
            fz_throw(eng->ctx, FZ_ERROR_GENERIC, "El documento PDF no contiene páginas.");
        }
        fz_page *p0 = fz_load_page(eng->ctx, doc, 0);
        fz_try(eng->ctx) {
            fz_rect raw = fz_bound_page(eng->ctx, p0);
            fz_document *prev_doc = eng->doc;
            eng->doc = doc;
            fz_rect r = compute_effective_bounds_unlocked(eng, p0, NULL, 0, raw);
            eng->doc = prev_doc;
            if (r.x1 > r.x0) p0w = r.x1 - r.x0;
            if (r.y1 > r.y0) p0h = r.y1 - r.y0;
        }
        fz_always(eng->ctx) {
            fz_drop_page(eng->ctx, p0);
        }
        fz_catch(eng->ctx) {
            fz_rethrow(eng->ctx);
        }
    }
    fz_catch(eng->ctx) {
        strncpy_s(err_u8, sizeof(err_u8), fz_caught_message(eng->ctx), _TRUNCATE);
        if (doc) fz_drop_document(eng->ctx, doc);
        doc = NULL;
    }
    free(path_u8);

    if (!doc) {
        if (out_needs_password) *out_needs_password = needs_pw;
        if (err_buf && err_cap) {
            wchar_t *ew = niro_utf8_to_wide(err_u8);
            swprintf(err_buf, err_cap, L"%s", ew ? ew : L"No se pudo abrir el PDF.");
            free(ew);
        }
        UI_UNLOCK(eng);
        return false;
    }

    eng->doc = doc;
    eng->page_count = count;
    wcsncpy_s(eng->path_w, MAX_PATH * 2, path_w, _TRUNCATE);
    if (out_page_count) *out_page_count = count;
    if (out_p0_w) *out_p0_w = p0w;
    if (out_p0_h) *out_p0_h = p0h;
    pdf_purge_all_caches(eng);
    UI_UNLOCK(eng);
    return true;
}

bool pdf_engine_open(
    PdfEngineState *eng,
    const wchar_t *path_w,
    int32_t *out_page_count,
    float *out_p0_w,
    float *out_p0_h,
    wchar_t *err_buf,
    size_t err_cap)
{
    return pdf_engine_open_ex(eng, path_w, NULL, out_page_count, out_p0_w, out_p0_h, NULL, err_buf, err_cap);
}

void pdf_engine_close(PdfEngineState *eng) {
    if (!eng) return;
    UI_LOCK(eng);
    close_unlocked(eng);
    UI_UNLOCK(eng);
}

bool pdf_engine_is_open(const PdfEngineState *eng) {
    return eng && eng->doc != NULL;
}

int32_t pdf_engine_page_count(const PdfEngineState *eng) {
    return eng ? eng->page_count : 0;
}

const wchar_t *pdf_engine_path(const PdfEngineState *eng) {
    return eng ? eng->path_w : L"";
}

static bool get_page_size_unlocked(PdfEngineState *eng, int32_t page_index, float *out_w, float *out_h) {
    if (!eng || !eng->doc || page_index < 0 || page_index >= eng->page_count)
        return false;

    bool ok = false;
    fz_try(eng->ctx) {
        fz_page *page = fz_load_page(eng->ctx, eng->doc, page_index);
        fz_try(eng->ctx) {
            fz_rect raw = fz_bound_page(eng->ctx, page);
            fz_rect r = compute_effective_bounds_unlocked(eng, page, NULL, page_index, raw);
            if (out_w) *out_w = r.x1 - r.x0;
            if (out_h) *out_h = r.y1 - r.y0;
            ok = true;
        }
        fz_always(eng->ctx) {
            fz_drop_page(eng->ctx, page);
        }
        fz_catch(eng->ctx) {
            fz_rethrow(eng->ctx);
        }
    }
    fz_catch(eng->ctx) {
        ok = false;
    }
    return ok;
}

bool pdf_engine_get_page_size(PdfEngineState *eng, int32_t page_index, float *out_w, float *out_h) {
    if (!eng) return false;
    UI_LOCK(eng);
    bool ok = get_page_size_unlocked(eng, page_index, out_w, out_h);
    UI_UNLOCK(eng);
    return ok;
}

void pdf_engine_empty_store(PdfEngineState *eng) {
    if (!eng) return;
    UI_LOCK(eng);
    if (eng->ctx) fz_empty_store(eng->ctx);
    UI_UNLOCK(eng);
}

void pdf_engine_trim_memory(PdfEngineState *eng) {
    if (!eng) return;
    UI_LOCK(eng);
    pdf_purge_all_caches(eng);
    HeapCompact(GetProcessHeap(), 0);
    EmptyWorkingSet(GetCurrentProcess());
    UI_UNLOCK(eng);
}

void pdf_engine_get_mupdf_mem(const PdfEngineState *eng, size_t *live_kb, size_t *peak_kb) {
    if (!eng) {
        if (live_kb) *live_kb = 0;
        if (peak_kb) *peak_kb = 0;
        return;
    }
    if (live_kb) *live_kb = eng->mu_heap.live_bytes / 1024;
    if (peak_kb) *peak_kb = eng->mu_heap.peak_bytes / 1024;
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

bool pdf_engine_get_auto_crop(const PdfEngineState *eng) {
    return eng && eng->auto_crop;
}

/* Binary search first match index with page_index >= target */
static int32_t find_first_match_for_page(const SearchMatch *matches, int32_t count, int32_t page_index) {
    int32_t lo = 0, hi = count;
    while (lo < hi) {
        int32_t mid = lo + (hi - lo) / 2;
        if (matches[mid].page_index < page_index) lo = mid + 1;
        else hi = mid;
    }
    return lo;
}

/* Draws selection rectangles for one page intersecting band [cy0..cy1] */
static void draw_selection_in_band(
    PdfEngineState *eng,
    int32_t pidx,
    const PdfTextSelection *sel,
    fz_matrix ctm,
    int cx0, int cy0, int cx1, int cy1)
{
    if (!sel || sel->char_count <= 0 || sel->page_index != pidx)
        return;
    ensure_cache_page(eng, pidx, true, false);
    if (!eng->cache_chars || eng->cache_char_count <= 0)
        return;

    int32_t s = sel->start_char;
    int32_t e = s + sel->char_count;
    if (s < 0) s = 0;
    if (e > eng->cache_char_count) e = eng->cache_char_count;
    if (s >= e) return;

    /* Merge adjacent chars on the same line for clean, fast alpha blending */
    bool has_run = false;
    fz_rect run = {0};
    for (int32_t i = s; i < e; i++) {
        const CachedChar *cc = &eng->cache_chars[i];
        if (cc->rect.x1 <= cc->rect.x0 && cc->rect.y1 <= cc->rect.y0) continue;
        fz_rect pr = transform_pdf_rect_to_px(cc->rect, ctm);
        if (!has_run) {
            run = pr;
            has_run = true;
        } else {
            float rh = run.y1 - run.y0;
            if (fabsf(pr.y0 - run.y0) <= fz_max(rh, 4.0f) * 0.7f && pr.x0 >= run.x0 - 4.0f) {
                if (pr.x0 < run.x0) run.x0 = pr.x0;
                if (pr.y0 < run.y0) run.y0 = pr.y0;
                if (pr.x1 > run.x1) run.x1 = pr.x1;
                if (pr.y1 > run.y1) run.y1 = pr.y1;
            } else {
                int hx0 = (int)floorf(run.x0), hy0 = (int)floorf(run.y0);
                int hx1 = (int)ceilf(run.x1), hy1 = (int)ceilf(run.y1);
                if (hy1 > cy0 && hy0 < cy1 && hx1 > cx0 && hx0 < cx1) {
                    if (hx0 < cx0) hx0 = cx0;
                    if (hy0 < cy0) hy0 = cy0;
                    if (hx1 > cx1) hx1 = cx1;
                    if (hy1 > cy1) hy1 = cy1;
                    blend_rect_bgra(eng->band_bits, eng->band_w, eng->band_h, hx0, hy0, hx1, hy1, 0x2B, 0x7D, 0xE9, 90);
                }
                run = pr;
            }
        }
        if (cc->newline_after && has_run) {
            int hx0 = (int)floorf(run.x0), hy0 = (int)floorf(run.y0);
            int hx1 = (int)ceilf(run.x1), hy1 = (int)ceilf(run.y1);
            if (hy1 > cy0 && hy0 < cy1 && hx1 > cx0 && hx0 < cx1) {
                if (hx0 < cx0) hx0 = cx0;
                if (hy0 < cy0) hy0 = cy0;
                if (hx1 > cx1) hx1 = cx1;
                if (hy1 > cy1) hy1 = cy1;
                blend_rect_bgra(eng->band_bits, eng->band_w, eng->band_h, hx0, hy0, hx1, hy1, 0x2B, 0x7D, 0xE9, 90);
            }
            has_run = false;
        }
    }
    if (has_run) {
        int hx0 = (int)floorf(run.x0), hy0 = (int)floorf(run.y0);
        int hx1 = (int)ceilf(run.x1), hy1 = (int)ceilf(run.y1);
        if (hy1 > cy0 && hy0 < cy1 && hx1 > cx0 && hx0 < cx1) {
            if (hx0 < cx0) hx0 = cx0;
            if (hy0 < cy0) hy0 = cy0;
            if (hx1 > cx1) hx1 = cx1;
            if (hy1 > cy1) hy1 = cy1;
            blend_rect_bgra(eng->band_bits, eng->band_w, eng->band_h, hx0, hy0, hx1, hy1, 0x2B, 0x7D, 0xE9, 90);
        }
    }
}

/* Build a transient display list once per visible page so 64px band rendering never re-parses the PDF */
static fz_display_list *build_page_display_list(fz_context *ctx, fz_page *page, fz_rect bounds) {
    if (!ctx || !page) return NULL;
    fz_display_list *dl = NULL;
    fz_device *ldev = NULL;
    fz_try(ctx) {
        dl = fz_new_display_list(ctx, bounds);
        ldev = fz_new_list_device(ctx, dl);
        fz_run_page_contents(ctx, page, ldev, fz_identity, NULL);
        fz_run_page_annots(ctx, page, ldev, fz_identity, NULL);
        fz_close_device(ctx, ldev);
    }
    fz_always(ctx) {
        fz_drop_device(ctx, ldev);
    }
    fz_catch(ctx) {
        fz_drop_display_list(ctx, dl);
        dl = NULL;
    }
    return dl;
}

/* Shared helper to paint one page slice inside the current band buffer */
static void paint_page_slice_into_band(
    PdfEngineState *eng,
    fz_display_list *dl,
    int32_t pidx,
    fz_rect bounds,
    int32_t rot_steps,
    double px_per_pt,
    int px0, int py0, int px1, int py1,
    int view_w, int bh,
    ReadingTheme theme,
    bool placeholder_only,
    const SearchMatch *matches,
    int32_t match_count,
    int32_t active_match_index,
    const PdfTextSelection *selection)
{
    ThemePalette pal = niro_get_palette(theme);
    uint32_t border_bgra = colorref_to_bgra(pal.page_border);
    uint32_t page_bg_bgra = (theme == THEME_DARK) ? 0xFF202228u : (theme == THEME_SEPIA ? 0xFFF4ECDAu : 0xFFFFFFFFu);

    int cx0 = px0 < 0 ? 0 : px0;
    int cx1 = px1 > view_w ? view_w : px1;
    int cy0 = py0 < 0 ? 0 : py0;
    int cy1 = py1 > bh ? bh : py1;
    if (cx0 >= cx1 || cy0 >= cy1)
        return;

    fill_rect_bgra(eng->band_bits, eng->band_w, eng->band_h, px0 - 1, py0 - 1, px1 + 1, py1 + 1, border_bgra);

    if (placeholder_only || !dl) {
        fill_rect_bgra(eng->band_bits, eng->band_w, eng->band_h, cx0, cy0, cx1, cy1, page_bg_bgra);
        return;
    }

    int slice_w = cx1 - cx0;
    fz_irect clip = { cx0, cy0, cx1, cy1 };
    fz_matrix ctm = pdf_compute_page_matrix(bounds, rot_steps, px_per_pt, (float)px0, (float)py0);

    fz_pixmap *pix = NULL;
    fz_device *dev = NULL;
    fz_path *clip_path = NULL;
    fz_try(eng->ctx) {
        fz_irect band_bbox = { 0, 0, view_w, bh };
        pix = fz_new_pixmap_with_bbox_and_data(
            eng->ctx,
            fz_device_bgr(eng->ctx),
            band_bbox,
            NULL,
            1,
            eng->band_bits);
        fz_clear_pixmap_rect_with_value(eng->ctx, pix, 255, clip);

        dev = fz_new_draw_device(eng->ctx, fz_identity, pix);
        clip_path = fz_new_path(eng->ctx);
        fz_moveto(eng->ctx, clip_path, (float)cx0, (float)cy0);
        fz_lineto(eng->ctx, clip_path, (float)cx1, (float)cy0);
        fz_lineto(eng->ctx, clip_path, (float)cx1, (float)cy1);
        fz_lineto(eng->ctx, clip_path, (float)cx0, (float)cy1);
        fz_closepath(eng->ctx, clip_path);
        fz_rect clip_r = { (float)cx0, (float)cy0, (float)cx1, (float)cy1 };
        fz_clip_path(eng->ctx, dev, clip_path, 0, fz_identity, clip_r);
        fz_run_display_list(eng->ctx, dl, dev, ctm, clip_r, NULL);
        fz_pop_clip(eng->ctx, dev);
        fz_close_device(eng->ctx, dev);
    }
    fz_always(eng->ctx) {
        fz_drop_path(eng->ctx, clip_path);
        fz_drop_device(eng->ctx, dev);
        fz_drop_pixmap(eng->ctx, pix);
    }
    fz_catch(eng->ctx) {
        fill_rect_bgra(eng->band_bits, eng->band_w, eng->band_h, cx0, cy0, cx1, cy1, 0xFFFFFFFFu);
    }

    if (theme != THEME_LIGHT) {
        for (int y = cy0; y < cy1; y++) {
            uint8_t *row_ptr = eng->band_bits + ((size_t)y * (size_t)eng->band_w + (size_t)cx0) * 4;
            apply_theme_filter_sse2(row_ptr, slice_w, theme);
        }
    }

    if (selection && selection->char_count > 0 && selection->page_index == pidx) {
        draw_selection_in_band(eng, pidx, selection, ctm, cx0, cy0, cx1, cy1);
    }

    if (matches && match_count > 0) {
        int32_t m_start = find_first_match_for_page(matches, match_count, pidx);
        for (int32_t mi = m_start; mi < match_count && matches[mi].page_index == pidx; mi++) {
            const SearchMatch *m = &matches[mi];
            fz_rect mr = { m->x0, m->y0, m->x1, m->y1 };
            fz_rect pr = transform_pdf_rect_to_px(mr, ctm);
            int hx0 = (int)floorf(pr.x0), hy0 = (int)floorf(pr.y0);
            int hx1 = (int)ceilf(pr.x1), hy1 = (int)ceilf(pr.y1);
            if (hy1 <= cy0 || hy0 >= cy1 || hx1 <= cx0 || hx0 >= cx1)
                continue;
            if (hx0 < cx0) hx0 = cx0;
            if (hy0 < cy0) hy0 = cy0;
            if (hx1 > cx1) hx1 = cx1;
            if (hy1 > cy1) hy1 = cy1;
            if (mi == active_match_index)
                blend_rect_bgra(eng->band_bits, eng->band_w, eng->band_h, hx0, hy0, hx1, hy1, 0xFF, 0x7A, 0x00, 145);
            else
                blend_rect_bgra(eng->band_bits, eng->band_w, eng->band_h, hx0, hy0, hx1, hy1, 0xFF, 0xD4, 0x00, 110);
        }
    }

    fill_rect_bgra(eng->band_bits, eng->band_w, eng->band_h, px0 - 1, cy0, px0, cy1, border_bgra);
    fill_rect_bgra(eng->band_bits, eng->band_w, eng->band_h, px1, cy0, px1 + 1, cy1, border_bgra);
    if (py0 >= 0 && py0 < bh)
        fill_rect_bgra(eng->band_bits, eng->band_w, eng->band_h, px0 - 1, py0 - 1, px1 + 1, py0, border_bgra);
    if (py1 >= 0 && py1 < bh)
        fill_rect_bgra(eng->band_bits, eng->band_w, eng->band_h, px0 - 1, py1, px1 + 1, py1 + 1, border_bgra);
}

void pdf_engine_single_page_layout(
    const ViewportLayout *vp,
    int32_t page_index,
    int view_w,
    int view_h,
    double px_per_pt,
    double margin_px,
    double scroll_x_px,
    double scroll_y_px,
    int *out_left,
    int *out_top,
    int *out_w,
    int *out_h,
    double *out_total_w,
    double *out_total_h)
{
    float dw = 612.0f, dh = 792.0f;
    viewport_get_page_display_size(vp, page_index, &dw, &dh);
    int pw = (int)ceil((double)dw * px_per_pt);
    int ph = (int)ceil((double)dh * px_per_pt);
    double total_w = (double)pw + margin_px * 2.0;
    double total_h = (double)ph + margin_px * 2.0;
    double left = ((double)view_w > total_w ? ((double)view_w - (double)pw) * 0.5 : margin_px) - scroll_x_px;
    double top  = ((double)view_h > total_h ? ((double)view_h - (double)ph) * 0.5 : margin_px) - scroll_y_px;
    if (out_left) *out_left = (int)floor(left);
    if (out_top)  *out_top  = (int)floor(top);
    if (out_w)    *out_w    = pw;
    if (out_h)    *out_h    = ph;
    if (out_total_w) *out_total_w = total_w;
    if (out_total_h) *out_total_h = total_h;
}

void pdf_engine_paint_single_page(
    PdfEngineState *eng,
    HDC hdc_dest,
    int dest_y_offset,
    int view_w,
    int view_h,
    ViewportLayout *vp,
    int32_t page_index,
    double scroll_x_px,
    double scroll_y_px,
    double px_per_pt,
    ReadingTheme theme,
    const SearchMatch *matches,
    int32_t match_count,
    int32_t active_match_index,
    const PdfTextSelection *selection)
{
    if (!eng || !hdc_dest || view_w <= 0 || view_h <= 0)
        return;

    UI_LOCK(eng);
    ThemePalette pal = niro_get_palette(theme);
    uint32_t bg_bgra = colorref_to_bgra(pal.viewport_bg);

    if (!eng->doc || !vp || vp->page_count <= 0) {
        HBRUSH br = CreateSolidBrush(pal.viewport_bg);
        RECT rc = { 0, dest_y_offset, view_w, dest_y_offset + view_h };
        FillRect(hdc_dest, &rc, br);
        DeleteObject(br);
        UI_UNLOCK(eng);
        return;
    }

    if (page_index < 0) page_index = 0;
    if (page_index >= vp->page_count) page_index = vp->page_count - 1;

    fz_page *page = NULL;
    fz_rect raw_bounds = {0};
    fz_rect bounds = {0};
    fz_try(eng->ctx) {
        page = fz_load_page(eng->ctx, eng->doc, page_index);
        raw_bounds = fz_bound_page(eng->ctx, page);
    }
    fz_catch(eng->ctx) {
        if (page) { fz_drop_page(eng->ctx, page); page = NULL; }
    }

    fz_display_list *dl = page ? build_page_display_list(eng->ctx, page, raw_bounds) : NULL;
    if (page) {
        bounds = compute_effective_bounds_unlocked(eng, page, dl, page_index, raw_bounds);
        viewport_update_page_size(vp, page_index, bounds.x1 - bounds.x0, bounds.y1 - bounds.y0);
    }

    double margin = 24.0;
    int px0 = 0, py0 = 0, pw = 0, ph = 0;
    pdf_engine_single_page_layout(vp, page_index, view_w, view_h, px_per_pt, margin, scroll_x_px, scroll_y_px,
                                  &px0, &py0, &pw, &ph, NULL, NULL);
    int px1 = px0 + pw;
    int py1 = py0 + ph;

    if (!ensure_band_dib(eng, hdc_dest, view_w, NIRO_BAND_HEIGHT)) {
        fz_drop_display_list(eng->ctx, dl);
        if (page) fz_drop_page(eng->ctx, page);
        UI_UNLOCK(eng);
        return;
    }

    for (int by = 0; by < view_h; by += NIRO_BAND_HEIGHT) {
        int bh = view_h - by;
        if (bh > NIRO_BAND_HEIGHT) bh = NIRO_BAND_HEIGHT;

        fill_rect_bgra(eng->band_bits, eng->band_w, eng->band_h, 0, 0, view_w, bh, bg_bgra);
        paint_page_slice_into_band(
            eng, dl, page_index, bounds, vp->rotation_steps, px_per_pt,
            px0, py0 - by, px1, py1 - by,
            view_w, bh, theme, false,
            matches, match_count, active_match_index, selection);
        BitBlt(hdc_dest, 0, dest_y_offset + by, view_w, bh, eng->band_dc, 0, 0, SRCCOPY);
    }

    fz_drop_display_list(eng->ctx, dl);
    if (page) fz_drop_page(eng->ctx, page);
    pdf_purge_all_caches(eng);
    if ((++eng->paint_counter & 15) == 0) {
        HeapCompact(GetProcessHeap(), 0);
    }
    UI_UNLOCK(eng);
}

void pdf_engine_two_page_spread(int32_t page_index, int32_t page_count, int32_t *out_left, int32_t *out_right) {
    if (page_count <= 0) {
        if (out_left) *out_left = -1;
        if (out_right) *out_right = -1;
        return;
    }
    if (page_index < 0) page_index = 0;
    if (page_index >= page_count) page_index = page_count - 1;
    int32_t left = (page_index / 2) * 2;
    int32_t right = (left + 1 < page_count) ? (left + 1) : -1;
    if (out_left) *out_left = left;
    if (out_right) *out_right = right;
}

void pdf_engine_two_page_layout(
    const ViewportLayout *vp,
    int32_t page_index,
    int view_w,
    int view_h,
    double px_per_pt,
    double margin_px,
    double gap_px,
    double scroll_x_px,
    double scroll_y_px,
    int32_t *out_left_idx,
    int32_t *out_right_idx,
    int *out_lx,
    int *out_ly,
    int *out_lw,
    int *out_lh,
    int *out_rx,
    int *out_ry,
    int *out_rw,
    int *out_rh,
    double *out_total_w,
    double *out_total_h)
{
    int32_t lidx = -1, ridx = -1;
    pdf_engine_two_page_spread(page_index, vp ? vp->page_count : 0, &lidx, &ridx);
    float ldw = 612.0f, ldh = 792.0f;
    float rdw = 0.0f, rdh = 0.0f;
    if (vp && lidx >= 0) viewport_get_page_display_size(vp, lidx, &ldw, &ldh);
    if (vp && ridx >= 0) viewport_get_page_display_size(vp, ridx, &rdw, &rdh);

    int lw = (lidx >= 0) ? (int)ceil((double)ldw * px_per_pt) : 0;
    int lh = (lidx >= 0) ? (int)ceil((double)ldh * px_per_pt) : 0;
    int rw = (ridx >= 0) ? (int)ceil((double)rdw * px_per_pt) : 0;
    int rh = (ridx >= 0) ? (int)ceil((double)rdh * px_per_pt) : 0;
    int gap = (ridx >= 0) ? (int)lround(gap_px) : 0;

    int spread_w = lw + gap + rw;
    int spread_h = lh > rh ? lh : rh;
    double total_w = (double)spread_w + margin_px * 2.0;
    double total_h = (double)spread_h + margin_px * 2.0;

    double start_x = ((double)view_w > total_w ? ((double)view_w - (double)spread_w) * 0.5 : margin_px) - scroll_x_px;
    double start_y = ((double)view_h > total_h ? ((double)view_h - (double)spread_h) * 0.5 : margin_px) - scroll_y_px;

    int lx = (int)floor(start_x);
    int ly = (int)floor(start_y + (double)(spread_h - lh) * 0.5);
    int rx = lx + lw + gap;
    int ry = (int)floor(start_y + (double)(spread_h - rh) * 0.5);

    if (out_left_idx)  *out_left_idx  = lidx;
    if (out_right_idx) *out_right_idx = ridx;
    if (out_lx) *out_lx = lx; if (out_ly) *out_ly = ly; if (out_lw) *out_lw = lw; if (out_lh) *out_lh = lh;
    if (out_rx) *out_rx = rx; if (out_ry) *out_ry = ry; if (out_rw) *out_rw = rw; if (out_rh) *out_rh = rh;
    if (out_total_w) *out_total_w = total_w;
    if (out_total_h) *out_total_h = total_h;
}

void pdf_engine_paint_two_page(
    PdfEngineState *eng,
    HDC hdc_dest,
    int dest_y_offset,
    int view_w,
    int view_h,
    ViewportLayout *vp,
    int32_t page_index,
    double scroll_x_px,
    double scroll_y_px,
    double px_per_pt,
    ReadingTheme theme,
    const SearchMatch *matches,
    int32_t match_count,
    int32_t active_match_index,
    const PdfTextSelection *selection)
{
    if (!eng || !hdc_dest || view_w <= 0 || view_h <= 0)
        return;

    UI_LOCK(eng);
    ThemePalette pal = niro_get_palette(theme);
    uint32_t bg_bgra = colorref_to_bgra(pal.viewport_bg);

    if (!eng->doc || !vp || vp->page_count <= 0) {
        HBRUSH br = CreateSolidBrush(pal.viewport_bg);
        RECT rc = { 0, dest_y_offset, view_w, dest_y_offset + view_h };
        FillRect(hdc_dest, &rc, br);
        DeleteObject(br);
        UI_UNLOCK(eng);
        return;
    }

    int32_t lidx = -1, ridx = -1;
    pdf_engine_two_page_spread(page_index, vp->page_count, &lidx, &ridx);

    fz_page *pages[2] = { NULL, NULL };
    fz_display_list *dls[2] = { NULL, NULL };
    fz_rect bounds[2] = { {0}, {0} };
    int32_t pidxs[2] = { lidx, ridx };

    for (int k = 0; k < 2; k++) {
        if (pidxs[k] < 0) continue;
        fz_rect raw_b = {0};
        fz_try(eng->ctx) {
            pages[k] = fz_load_page(eng->ctx, eng->doc, pidxs[k]);
            raw_b = fz_bound_page(eng->ctx, pages[k]);
        }
        fz_catch(eng->ctx) {
            if (pages[k]) { fz_drop_page(eng->ctx, pages[k]); pages[k] = NULL; }
        }
        if (pages[k]) {
            dls[k] = build_page_display_list(eng->ctx, pages[k], raw_b);
            bounds[k] = compute_effective_bounds_unlocked(eng, pages[k], dls[k], pidxs[k], raw_b);
            viewport_update_page_size(vp, pidxs[k], bounds[k].x1 - bounds[k].x0, bounds[k].y1 - bounds[k].y0);
        }
    }

    int lx = 0, ly = 0, lw = 0, lh = 0;
    int rx = 0, ry = 0, rw = 0, rh = 0;
    pdf_engine_two_page_layout(
        vp, page_index, view_w, view_h, px_per_pt, 24.0, 12.0,
        scroll_x_px, scroll_y_px,
        &lidx, &ridx, &lx, &ly, &lw, &lh, &rx, &ry, &rw, &rh, NULL, NULL);

    if (!ensure_band_dib(eng, hdc_dest, view_w, NIRO_BAND_HEIGHT)) {
        for (int k = 0; k < 2; k++) {
            fz_drop_display_list(eng->ctx, dls[k]);
            if (pages[k]) fz_drop_page(eng->ctx, pages[k]);
        }
        UI_UNLOCK(eng);
        return;
    }

    int px0[2] = { lx, rx }, py0[2] = { ly, ry };
    int px1[2] = { lx + lw, rx + rw }, py1[2] = { ly + lh, ry + rh };

    for (int by = 0; by < view_h; by += NIRO_BAND_HEIGHT) {
        int bh = view_h - by;
        if (bh > NIRO_BAND_HEIGHT) bh = NIRO_BAND_HEIGHT;
        fill_rect_bgra(eng->band_bits, eng->band_w, eng->band_h, 0, 0, view_w, bh, bg_bgra);
        for (int k = 0; k < 2; k++) {
            if (pidxs[k] < 0) continue;
            paint_page_slice_into_band(
                eng, dls[k], pidxs[k], bounds[k], vp->rotation_steps, px_per_pt,
                px0[k], py0[k] - by, px1[k], py1[k] - by,
                view_w, bh, theme, false,
                matches, match_count, active_match_index, selection);
        }
        BitBlt(hdc_dest, 0, dest_y_offset + by, view_w, bh, eng->band_dc, 0, 0, SRCCOPY);
    }

    for (int k = 0; k < 2; k++) {
        fz_drop_display_list(eng->ctx, dls[k]);
        if (pages[k]) fz_drop_page(eng->ctx, pages[k]);
    }
    pdf_purge_all_caches(eng);
    if ((++eng->paint_counter & 15) == 0) {
        HeapCompact(GetProcessHeap(), 0);
    }
    UI_UNLOCK(eng);
}

void pdf_engine_render_page_to_hdc(
    PdfEngineState *eng,
    HDC hdc_dest,
    int dest_y_offset,
    int view_w,
    int view_h,
    int32_t page_index,
    int32_t rot_steps,
    double scroll_x_px,
    double scroll_y_px,
    double px_per_pt,
    ReadingTheme theme)
{
    if (!eng || !hdc_dest || view_w <= 0 || view_h <= 0) return;
    UI_LOCK(eng);
    ThemePalette pal = niro_get_palette(theme);
    uint32_t bg_bgra = colorref_to_bgra(pal.viewport_bg);

    if (!eng->doc || page_index < 0 || page_index >= eng->page_count) {
        HBRUSH br = CreateSolidBrush(pal.viewport_bg);
        RECT rc = { 0, dest_y_offset, view_w, dest_y_offset + view_h };
        FillRect(hdc_dest, &rc, br);
        DeleteObject(br);
        UI_UNLOCK(eng);
        return;
    }

    fz_page *page = NULL;
    fz_rect bounds = {0};
    fz_try(eng->ctx) {
        page = fz_load_page(eng->ctx, eng->doc, page_index);
        bounds = fz_bound_page(eng->ctx, page);
    }
    fz_catch(eng->ctx) {
        if (page) { fz_drop_page(eng->ctx, page); page = NULL; }
    }

    float raw_w = (bounds.x1 > bounds.x0) ? (bounds.x1 - bounds.x0) : 612.0f;
    float raw_h = (bounds.y1 > bounds.y0) ? (bounds.y1 - bounds.y0) : 792.0f;
    int norm_rot = ((rot_steps % 4) + 4) % 4;
    bool swap = (norm_rot == 1 || norm_rot == 3);
    int pw = (int)ceil((double)(swap ? raw_h : raw_w) * px_per_pt);
    int ph = (int)ceil((double)(swap ? raw_w : raw_h) * px_per_pt);
    double margin = 18.0;
    double tw = (double)pw + margin * 2.0;
    double th = (double)ph + margin * 2.0;
    int px0 = (int)floor(((double)view_w > tw ? ((double)view_w - (double)pw) * 0.5 : margin) - scroll_x_px);
    int py0 = (int)floor(((double)view_h > th ? ((double)view_h - (double)ph) * 0.5 : margin) - scroll_y_px);

    if (!ensure_band_dib(eng, hdc_dest, view_w, NIRO_BAND_HEIGHT)) {
        if (page) fz_drop_page(eng->ctx, page);
        UI_UNLOCK(eng);
        return;
    }

    fz_display_list *dl = page ? build_page_display_list(eng->ctx, page, bounds) : NULL;

    for (int by = 0; by < view_h; by += NIRO_BAND_HEIGHT) {
        int bh = view_h - by;
        if (bh > NIRO_BAND_HEIGHT) bh = NIRO_BAND_HEIGHT;
        fill_rect_bgra(eng->band_bits, eng->band_w, eng->band_h, 0, 0, view_w, bh, bg_bgra);
        paint_page_slice_into_band(
            eng, dl, page_index, bounds, norm_rot, px_per_pt,
            px0, py0 - by, px0 + pw, py0 + ph - by,
            view_w, bh, theme, false, NULL, 0, -1, NULL);
        BitBlt(hdc_dest, 0, dest_y_offset + by, view_w, bh, eng->band_dc, 0, 0, SRCCOPY);
    }

    fz_drop_display_list(eng->ctx, dl);
    if (page) fz_drop_page(eng->ctx, page);
    pdf_purge_all_caches(eng);
    UI_UNLOCK(eng);
}

void pdf_engine_paint_viewport(
    PdfEngineState *eng,
    HDC hdc_dest,
    int dest_y_offset,
    int view_w,
    int view_h,
    ViewportLayout *vp,
    double scroll_x_px,
    double scroll_y_px,
    double px_per_pt,
    ReadingTheme theme,
    bool placeholder_only,
    const SearchMatch *matches,
    int32_t match_count,
    int32_t active_match_index,
    const PdfTextSelection *selection)
{
    if (!eng || !hdc_dest || view_w <= 0 || view_h <= 0)
        return;

    UI_LOCK(eng);
    ThemePalette pal = niro_get_palette(theme);
    uint32_t bg_bgra = colorref_to_bgra(pal.viewport_bg);

    if (!eng->doc || !vp || vp->page_count <= 0) {
        HBRUSH br = CreateSolidBrush(pal.viewport_bg);
        RECT rc = { 0, dest_y_offset, view_w, dest_y_offset + view_h };
        FillRect(hdc_dest, &rc, br);
        DeleteObject(br);
        UI_UNLOCK(eng);
        return;
    }

    int32_t first_page = 0, last_page = -1;
    viewport_find_visible_range(vp, scroll_y_px, view_h, px_per_pt, &first_page, &last_page);
    if (last_page < first_page) {
        UI_UNLOCK(eng);
        return;
    }

    int32_t vis_count = last_page - first_page + 1;
    if (vis_count > 16) vis_count = 16;

    fz_page *pages[16] = {0};
    fz_display_list *dls[16] = {0};
    fz_rect bounds[16] = {0};
    int page_x0[16] = {0}, page_x1[16] = {0};
    int page_y0[16] = {0}, page_y1[16] = {0};

    for (int32_t k = 0; k < vis_count; k++) {
        int32_t pidx = first_page + k;
        if (!placeholder_only) {
            fz_rect raw_b = {0};
            fz_try(eng->ctx) {
                pages[k] = fz_load_page(eng->ctx, eng->doc, pidx);
                raw_b = fz_bound_page(eng->ctx, pages[k]);
            }
            fz_catch(eng->ctx) {
                if (pages[k]) { fz_drop_page(eng->ctx, pages[k]); pages[k] = NULL; }
            }
            if (pages[k]) {
                dls[k] = build_page_display_list(eng->ctx, pages[k], raw_b);
                bounds[k] = compute_effective_bounds_unlocked(eng, pages[k], dls[k], pidx, raw_b);
                viewport_update_page_size(vp, pidx, bounds[k].x1 - bounds[k].x0, bounds[k].y1 - bounds[k].y0);
            }
        }
        float dw = 612.0f, dh = 792.0f;
        viewport_get_page_display_size(vp, pidx, &dw, &dh);
        int pw_px = (int)ceil((double)dw * px_per_pt);
        int ph_px = (int)ceil((double)dh * px_per_pt);
        double max_w_px = viewport_max_width_px(vp, px_per_pt);
        int left_px = (int)floor(((double)view_w > max_w_px ? ((double)view_w - pw_px) * 0.5 : (max_w_px - pw_px) * 0.5) - scroll_x_px);
        int top_px = (int)floor(viewport_get_page_y_px(vp, pidx, px_per_pt) - scroll_y_px);
        page_x0[k] = left_px;
        page_x1[k] = left_px + pw_px;
        page_y0[k] = top_px;
        page_y1[k] = top_px + ph_px;
    }

    if (!ensure_band_dib(eng, hdc_dest, view_w, NIRO_BAND_HEIGHT)) {
        for (int32_t k = 0; k < vis_count; k++) {
            fz_drop_display_list(eng->ctx, dls[k]);
            if (pages[k]) fz_drop_page(eng->ctx, pages[k]);
        }
        UI_UNLOCK(eng);
        return;
    }

    for (int by = 0; by < view_h; by += NIRO_BAND_HEIGHT) {
        int bh = view_h - by;
        if (bh > NIRO_BAND_HEIGHT) bh = NIRO_BAND_HEIGHT;

        fill_rect_bgra(eng->band_bits, eng->band_w, eng->band_h, 0, 0, view_w, bh, bg_bgra);
        for (int32_t k = 0; k < vis_count; k++) {
            int32_t pidx = first_page + k;
            paint_page_slice_into_band(
                eng, dls[k], pidx, bounds[k], vp->rotation_steps, px_per_pt,
                page_x0[k], page_y0[k] - by, page_x1[k], page_y1[k] - by,
                view_w, bh, theme, placeholder_only,
                matches, match_count, active_match_index, selection);
        }
        BitBlt(hdc_dest, 0, dest_y_offset + by, view_w, bh, eng->band_dc, 0, 0, SRCCOPY);
    }

    for (int32_t k = 0; k < vis_count; k++) {
        fz_drop_display_list(eng->ctx, dls[k]);
        if (pages[k]) fz_drop_page(eng->ctx, pages[k]);
    }
    pdf_purge_all_caches(eng);
    if ((++eng->paint_counter & 15) == 0) {
        HeapCompact(GetProcessHeap(), 0);
    }
    UI_UNLOCK(eng);
}

/* --- Low-priority reusable-buffer search extraction (in-process, zero duplicate xref!) --- */

static bool search_buf_push(PdfSearchTextBuf *buf, uint32_t norm_cp, uint32_t orig_cp, fz_rect r) {
    if (buf->len >= buf->cap) {
        size_t ncap = buf->cap ? buf->cap * 2 : 4096;
        PdfPageChar *nc = (PdfPageChar *)realloc(buf->chars, ncap * sizeof(PdfPageChar));
        if (!nc) return false;
        buf->chars = nc;
        buf->cap = ncap;
    }
    buf->chars[buf->len].norm_cp = norm_cp;
    buf->chars[buf->len].orig_cp = orig_cp;
    buf->chars[buf->len].x0 = r.x0;
    buf->chars[buf->len].y0 = r.y0;
    buf->chars[buf->len].x1 = r.x1;
    buf->chars[buf->len].y1 = r.y1;
    buf->len++;
    return true;
}

bool pdf_engine_extract_page_search_text(
    PdfEngineState *eng,
    int32_t page_index,
    bool match_case,
    bool purge_after,
    PdfSearchTextBuf *buf)
{
    if (!eng || !buf) return false;
    buf->len = 0;

    /* Yield immediately if the UI thread is painting or handling input */
    while (InterlockedCompareExchange(&eng->ui_priority, 0, 0) > 0) {
        Sleep(1);
    }

    EnterCriticalSection(&eng->lock);
    if (!eng->doc || page_index < 0 || page_index >= eng->page_count) {
        LeaveCriticalSection(&eng->lock);
        return false;
    }

    fz_page *page = NULL;
    fz_stext_page *stext = NULL;
    fz_device *dev = NULL;
    fz_stext_options opts;
    memset(&opts, 0, sizeof(opts));
    opts.flags = FZ_STEXT_DEHYPHENATE; /* Skip image decoding during search */

    fz_try(eng->ctx) {
        page = fz_load_page(eng->ctx, eng->doc, page_index);
        fz_rect pbox = fz_bound_page(eng->ctx, page);
        stext = fz_new_stext_page(eng->ctx, pbox);
        dev = fz_new_stext_device(eng->ctx, stext, &opts);
        fz_run_page_contents(eng->ctx, page, dev, fz_identity, NULL);
        fz_close_device(eng->ctx, dev);

        bool last_space = true;
        fz_rect zero_r = {0};
        for (fz_stext_block *blk = stext->first_block; blk; blk = blk->next) {
            if (blk->type != FZ_STEXT_BLOCK_TEXT) continue;
            for (fz_stext_line *ln = blk->u.t.first_line; ln; ln = ln->next) {
                for (fz_stext_char *ch = ln->first_char; ch; ch = ch->next) {
                    uint32_t cp = (uint32_t)ch->c;
                    if (cp == 0 || cp == 0x00AD) continue;
                    if (niro_is_space(cp)) {
                        if (!last_space) {
                            search_buf_push(buf, ' ', ' ', quad_to_rect(ch->quad));
                            last_space = true;
                        }
                        continue;
                    }
                    last_space = false;
                    search_buf_push(buf, niro_normalize_char(cp, match_case), cp, quad_to_rect(ch->quad));
                }
                if (!last_space) {
                    search_buf_push(buf, ' ', ' ', zero_r);
                    last_space = true;
                }
            }
        }
    }
    fz_always(eng->ctx) {
        fz_drop_device(eng->ctx, dev);
        fz_drop_stext_page(eng->ctx, stext);
        fz_drop_page(eng->ctx, page);
    }
    fz_catch(eng->ctx) {
        /* Skip corrupt page */
    }

    if (purge_after) {
        pdf_purge_all_caches(eng);
    }
    LeaveCriticalSection(&eng->lock);
    return true;
}

/* --- On-demand sidebar thumbnail --- */

HBITMAP pdf_engine_render_thumbnail(
    PdfEngineState *eng,
    int32_t page_index,
    int max_w,
    int max_h,
    ReadingTheme theme,
    int *out_w,
    int *out_h)
{
    if (!eng || !eng->doc || page_index < 0 || page_index >= eng->page_count)
        return NULL;
    if (max_w < 8) max_w = 120;
    if (max_h < 8) max_h = 160;

    UI_LOCK(eng);
    HBITMAP hbmp = NULL;
    fz_page *page = NULL;
    fz_pixmap *pix = NULL;
    fz_device *dev = NULL;

    fz_try(eng->ctx) {
        page = fz_load_page(eng->ctx, eng->doc, page_index);
        fz_rect r = fz_bound_page(eng->ctx, page);
        float pw = r.x1 - r.x0;
        float ph = r.y1 - r.y0;
        if (pw <= 1.0f || ph <= 1.0f) fz_throw(eng->ctx, FZ_ERROR_GENERIC, "bad page size");

        float sx = (float)max_w / pw;
        float sy = (float)max_h / ph;
        float scale = sx < sy ? sx : sy;
        int tw = (int)floorf(pw * scale + 0.5f);
        int th = (int)floorf(ph * scale + 0.5f);
        if (tw < 1) tw = 1;
        if (th < 1) th = 1;

        BITMAPINFO bmi;
        memset(&bmi, 0, sizeof(bmi));
        bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bmi.bmiHeader.biWidth = tw;
        bmi.bmiHeader.biHeight = -th;
        bmi.bmiHeader.biPlanes = 1;
        bmi.bmiHeader.biBitCount = 32;
        bmi.bmiHeader.biCompression = BI_RGB;

        void *bits = NULL;
        HDC sdc = GetDC(NULL);
        hbmp = CreateDIBSection(sdc, &bmi, DIB_RGB_COLORS, &bits, NULL, 0);
        ReleaseDC(NULL, sdc);
        if (!hbmp || !bits) fz_throw(eng->ctx, FZ_ERROR_GENERIC, "dib fail");

        fz_irect bbox = { 0, 0, tw, th };
        pix = fz_new_pixmap_with_bbox_and_data(eng->ctx, fz_device_bgr(eng->ctx), bbox, NULL, 1, (unsigned char *)bits);
        fz_clear_pixmap_with_value(eng->ctx, pix, 255);

        fz_matrix ctm = fz_scale(scale, scale);
        ctm = fz_pre_translate(ctm, -r.x0, -r.y0);
        dev = fz_new_draw_device(eng->ctx, ctm, pix);
        fz_run_page_contents(eng->ctx, page, dev, fz_identity, NULL);
        fz_close_device(eng->ctx, dev);

        if (theme != THEME_LIGHT) {
            apply_theme_filter_sse2((uint8_t *)bits, tw * th, theme);
        }
        if (out_w) *out_w = tw;
        if (out_h) *out_h = th;
    }
    fz_always(eng->ctx) {
        fz_drop_device(eng->ctx, dev);
        fz_drop_pixmap(eng->ctx, pix);
        fz_drop_page(eng->ctx, page);
    }
    fz_catch(eng->ctx) {
        if (hbmp) { DeleteObject(hbmp); hbmp = NULL; }
    }
    pdf_purge_all_caches(eng);
    UI_UNLOCK(eng);
    return hbmp;
}

/* --- Outline (bookmarks) --- */

static PdfOutlineNode *convert_outline(fz_context *ctx, fz_document *doc, fz_outline *ol, int depth) {
    if (!ol || depth > 32) return NULL;
    PdfOutlineNode *head = NULL;
    PdfOutlineNode *tail = NULL;

    for (fz_outline *cur = ol; cur; cur = cur->next) {
        PdfOutlineNode *node = (PdfOutlineNode *)calloc(1, sizeof(PdfOutlineNode));
        if (!node) break;
        node->title = cur->title ? niro_utf8_to_wide(cur->title) : NULL;
        if (!node->title) {
            node->title = (wchar_t *)malloc(16 * sizeof(wchar_t));
            if (node->title) wcscpy_s(node->title, 16, L"(Sin título)");
        }
        node->page_index = -1;
        if (cur->page.page >= 0) {
            node->page_index = cur->page.page;
        } else if (cur->uri && !fz_is_external_link(ctx, cur->uri)) {
            fz_try(ctx) {
                fz_location loc = fz_resolve_link(ctx, doc, cur->uri, NULL, NULL);
                if (loc.page >= 0) node->page_index = loc.page;
            }
            fz_catch(ctx) {
                node->page_index = -1;
            }
        }
        if (cur->down) {
            node->first_child = convert_outline(ctx, doc, cur->down, depth + 1);
        }
        if (!head) head = node;
        else tail->next_sibling = node;
        tail = node;
    }
    return head;
}

PdfOutlineNode *pdf_engine_load_outline(PdfEngineState *eng) {
    if (!eng) return NULL;
    UI_LOCK(eng);
    if (!eng->doc) { UI_UNLOCK(eng); return NULL; }
    fz_outline *ol = NULL;
    PdfOutlineNode *root = NULL;
    fz_try(eng->ctx) {
        ol = fz_load_outline(eng->ctx, eng->doc);
        if (ol) root = convert_outline(eng->ctx, eng->doc, ol, 0);
    }
    fz_always(eng->ctx) {
        fz_drop_outline(eng->ctx, ol);
    }
    fz_catch(eng->ctx) {
        pdf_engine_free_outline(root);
        root = NULL;
    }
    pdf_purge_all_caches(eng);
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

/* --- Viewport <-> PDF coordinate mapping and interaction --- */

bool pdf_engine_viewport_to_page_pt(
    PdfEngineState *eng,
    const ViewportLayout *vp,
    ViewMode mode,
    int32_t current_page,
    int view_w,
    int view_h,
    double scroll_x_px,
    double scroll_y_px,
    double px_per_pt,
    int pt_x,
    int pt_y,
    int32_t *out_page_index,
    float *out_page_x,
    float *out_page_y)
{
    if (!eng || !eng->doc || !vp || vp->page_count <= 0 || px_per_pt <= 0.0)
        return false;

    int32_t pidx = current_page;
    int px0 = 0, py0 = 0, pw = 0, ph = 0;

    if (mode == VIEW_SINGLE_PAGE) {
        if (pidx < 0 || pidx >= vp->page_count) return false;
        pdf_engine_single_page_layout(vp, pidx, view_w, view_h, px_per_pt, 24.0, scroll_x_px, scroll_y_px,
                                      &px0, &py0, &pw, &ph, NULL, NULL);
        if (pt_x < px0 || pt_x >= px0 + pw || pt_y < py0 || pt_y >= py0 + ph)
            return false;
    } else if (mode == VIEW_TWO_PAGE) {
        int32_t lidx = -1, ridx = -1;
        int lx = 0, ly = 0, lw = 0, lh = 0;
        int rx = 0, ry = 0, rw = 0, rh = 0;
        pdf_engine_two_page_layout(
            vp, current_page, view_w, view_h, px_per_pt, 24.0, 12.0,
            scroll_x_px, scroll_y_px,
            &lidx, &ridx, &lx, &ly, &lw, &lh, &rx, &ry, &rw, &rh, NULL, NULL);
        if (lidx >= 0 && pt_x >= lx && pt_x < lx + lw && pt_y >= ly && pt_y < ly + lh) {
            pidx = lidx; px0 = lx; py0 = ly; pw = lw; ph = lh;
        } else if (ridx >= 0 && pt_x >= rx && pt_x < rx + rw && pt_y >= ry && pt_y < ry + rh) {
            pidx = ridx; px0 = rx; py0 = ry; pw = rw; ph = rh;
        } else {
            return false;
        }
    } else {
        double abs_y = scroll_y_px + (double)pt_y;
        pidx = viewport_page_at_y_pts(vp, (float)(abs_y / px_per_pt));
        float dw = 612.0f, dh = 792.0f;
        viewport_get_page_display_size(vp, pidx, &dw, &dh);
        pw = (int)ceil((double)dw * px_per_pt);
        ph = (int)ceil((double)dh * px_per_pt);
        double max_w_px = viewport_max_width_px(vp, px_per_pt);
        px0 = (int)floor(((double)view_w > max_w_px ? ((double)view_w - pw) * 0.5 : (max_w_px - pw) * 0.5) - scroll_x_px);
        py0 = (int)floor(viewport_get_page_y_px(vp, pidx, px_per_pt) - scroll_y_px);
        if (pt_x < px0 || pt_x >= px0 + pw || pt_y < py0 || pt_y >= py0 + ph)
            return false;
    }

    UI_LOCK(eng);
    ensure_cache_page(eng, pidx, false, false);
    fz_rect bounds = eng->cache_bounds;
    if (bounds.x1 <= bounds.x0) {
        float w = 612.0f, h = 792.0f;
        if (get_page_size_unlocked(eng, pidx, &w, &h)) {
            bounds = fz_make_rect(0, 0, w, h);
        } else {
            bounds = fz_make_rect(0, 0, vp->pages[pidx].w_pts, vp->pages[pidx].h_pts);
        }
        eng->cache_bounds = bounds;
    }
    UI_UNLOCK(eng);

    fz_matrix ctm = pdf_compute_page_matrix(bounds, vp->rotation_steps, px_per_pt, (float)px0, (float)py0);
    fz_matrix inv = fz_invert_matrix(ctm);
    fz_point p = fz_transform_point(fz_make_point((float)pt_x, (float)pt_y), inv);

    if (out_page_index) *out_page_index = pidx;
    if (out_page_x) *out_page_x = p.x;
    if (out_page_y) *out_page_y = p.y;
    return true;
}

bool pdf_engine_hit_test_link(PdfEngineState *eng, int32_t page_index, float page_x, float page_y, PdfLinkTarget *out_link) {
    if (!eng || !out_link) return false;
    UI_LOCK(eng);
    if (!eng->doc) { UI_UNLOCK(eng); return false; }
    ensure_cache_page(eng, page_index, false, true);
    for (fz_link *lnk = eng->cache_links; lnk; lnk = lnk->next) {
        if (page_x >= lnk->rect.x0 && page_x <= lnk->rect.x1 &&
            page_y >= lnk->rect.y0 && page_y <= lnk->rect.y1 && lnk->uri)
        {
            memset(out_link, 0, sizeof(*out_link));
            if (fz_is_external_link(eng->ctx, lnk->uri)) {
                out_link->is_internal = false;
                out_link->target_page = -1;
                strncpy_s(out_link->uri, sizeof(out_link->uri), lnk->uri, _TRUNCATE);
                UI_UNLOCK(eng);
                return true;
            }
            int dest = -1;
            fz_try(eng->ctx) {
                fz_location loc = fz_resolve_link(eng->ctx, eng->doc, lnk->uri, NULL, NULL);
                dest = loc.page;
            }
            fz_catch(eng->ctx) { dest = -1; }
            if (dest >= 0 && dest < eng->page_count) {
                out_link->is_internal = true;
                out_link->target_page = dest;
                UI_UNLOCK(eng);
                return true;
            }
        }
    }
    UI_UNLOCK(eng);
    return false;
}

int32_t pdf_engine_hit_test_char(PdfEngineState *eng, int32_t page_index, float page_x, float page_y, float tolerance_pts) {
    if (!eng) return -1;
    UI_LOCK(eng);
    if (!eng->doc) { UI_UNLOCK(eng); return -1; }
    ensure_cache_page(eng, page_index, true, false);
    if (!eng->cache_chars || eng->cache_char_count <= 0) { UI_UNLOCK(eng); return -1; }

    int32_t best = -1;
    float best_d2 = tolerance_pts * tolerance_pts;
    for (int32_t i = 0; i < eng->cache_char_count; i++) {
        fz_rect r = eng->cache_chars[i].rect;
        if (page_x >= r.x0 && page_x <= r.x1 && page_y >= r.y0 && page_y <= r.y1) {
            UI_UNLOCK(eng);
            return i;
        }
        float cx = (r.x0 + r.x1) * 0.5f;
        float cy = (r.y0 + r.y1) * 0.5f;
        float dx = page_x - cx;
        float dy = page_y - cy;
        float d2 = dx * dx + dy * dy;
        if (d2 < best_d2) {
            best_d2 = d2;
            best = i;
        }
    }
    UI_UNLOCK(eng);
    return best;
}

bool pdf_engine_get_word_bounds(PdfEngineState *eng, int32_t page_index, int32_t char_index, int32_t *out_start, int32_t *out_count) {
    if (!eng || char_index < 0) return false;
    UI_LOCK(eng);
    if (!eng->doc) { UI_UNLOCK(eng); return false; }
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

wchar_t *pdf_engine_copy_selection_text(PdfEngineState *eng, int32_t page_index, int32_t start_char, int32_t char_count) {
    if (!eng || start_char < 0 || char_count <= 0) return NULL;
    UI_LOCK(eng);
    if (!eng->doc) { UI_UNLOCK(eng); return NULL; }
    ensure_cache_page(eng, page_index, true, false);
    if (!eng->cache_chars || start_char >= eng->cache_char_count) { UI_UNLOCK(eng); return NULL; }

    int32_t end = start_char + char_count;
    if (end > eng->cache_char_count) end = eng->cache_char_count;

    size_t cap = (size_t)(end - start_char) * 2 + 4;
    wchar_t *buf = (wchar_t *)malloc(cap * sizeof(wchar_t));
    if (!buf) { UI_UNLOCK(eng); return NULL; }

    size_t len = 0;
    for (int32_t i = start_char; i < end; i++) {
        uint32_t cp = eng->cache_chars[i].cp;
        if (cp == 0) continue;
        if (cp <= 0xFFFF) {
            buf[len++] = (wchar_t)cp;
        } else if (cp <= 0x10FFFF) {
            uint32_t u = cp - 0x10000;
            buf[len++] = (wchar_t)(0xD800 + (u >> 10));
            buf[len++] = (wchar_t)(0xDC00 + (u & 0x3FF));
        }
        if (eng->cache_chars[i].newline_after && i + 1 < end) {
            buf[len++] = L'\r';
            buf[len++] = L'\n';
        }
    }
    buf[len] = L'\0';
    UI_UNLOCK(eng);
    return buf;
}

/* --- Banded printing (capped at 300 DPI to prevent huge spikes on 1200 DPI printers) --- */

bool pdf_engine_render_page_for_print(PdfEngineState *eng, HDC printer_dc, int32_t page_index, int32_t rot_steps) {
    if (!eng || !printer_dc || page_index < 0) return false;
    UI_LOCK(eng);
    if (!eng->doc || page_index >= eng->page_count) { UI_UNLOCK(eng); return false; }

    int pr_w = GetDeviceCaps(printer_dc, HORZRES);
    int pr_h = GetDeviceCaps(printer_dc, VERTRES);
    int dpi_x = GetDeviceCaps(printer_dc, LOGPIXELSX);
    int dpi_y = GetDeviceCaps(printer_dc, LOGPIXELSY);
    if (pr_w <= 0 || pr_h <= 0) { UI_UNLOCK(eng); return false; }
    if (dpi_x <= 0) dpi_x = 300;
    if (dpi_y <= 0) dpi_y = 300;

    bool ok = false;
    fz_page *page = NULL;
    fz_display_list *dl = NULL;
    uint8_t *band = NULL;

    fz_try(eng->ctx) {
        page = fz_load_page(eng->ctx, eng->doc, page_index);
        fz_rect bounds = fz_bound_page(eng->ctx, page);
        float raw_w = (bounds.x1 > bounds.x0) ? (bounds.x1 - bounds.x0) : 612.0f;
        float raw_h = (bounds.y1 > bounds.y0) ? (bounds.y1 - bounds.y0) : 792.0f;
        int norm_rot = ((rot_steps % 4) + 4) % 4;
        bool swap = (norm_rot == 1 || norm_rot == 3);
        double page_w_pt = swap ? raw_h : raw_w;
        double page_h_pt = swap ? raw_w : raw_h;

        /* Fit inside printable area preserving aspect ratio */
        double dest_scale = fmin((double)pr_w / page_w_pt, (double)pr_h / page_h_pt);
        int dest_w = (int)floor(page_w_pt * dest_scale);
        int dest_h = (int)floor(page_h_pt * dest_scale);
        if (dest_w < 1) dest_w = 1;
        if (dest_h < 1) dest_h = 1;
        int dest_x0 = (pr_w - dest_w) / 2;
        int dest_y0 = (pr_h - dest_h) / 2;

        /* Cap raster resolution at 300 DPI */
        double eff_dpi = fmin(300.0, fmax((double)dpi_x, (double)dpi_y));
        double rast_px_per_pt = eff_dpi / 72.0;
        int rast_w = (int)ceil(page_w_pt * rast_px_per_pt);
        int rast_h = (int)ceil(page_h_pt * rast_px_per_pt);
        if (rast_w > dest_w) {
            rast_w = dest_w;
            rast_h = dest_h;
            rast_px_per_pt = dest_scale;
        }
        if (rast_w < 1) rast_w = 1;
        if (rast_h < 1) rast_h = 1;

        dl = build_page_display_list(eng->ctx, page, bounds);
        if (!dl) fz_throw(eng->ctx, FZ_ERROR_GENERIC, "display list fail");

        const int BAND_H = 256;
        band = (uint8_t *)malloc((size_t)rast_w * (size_t)BAND_H * 4);
        if (!band) fz_throw(eng->ctx, FZ_ERROR_GENERIC, "oom");

        BITMAPINFO bmi;
        memset(&bmi, 0, sizeof(bmi));
        bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bmi.bmiHeader.biWidth = rast_w;
        bmi.bmiHeader.biPlanes = 1;
        bmi.bmiHeader.biBitCount = 32;
        bmi.bmiHeader.biCompression = BI_RGB;

        for (int by = 0; by < rast_h; by += BAND_H) {
            int bh = rast_h - by;
            if (bh > BAND_H) bh = BAND_H;

            fz_irect bbox = { 0, 0, rast_w, bh };
            fz_pixmap *pix = fz_new_pixmap_with_bbox_and_data(eng->ctx, fz_device_bgr(eng->ctx), bbox, NULL, 1, band);
            fz_device *dev = NULL;
            fz_try(eng->ctx) {
                fz_clear_pixmap_with_value(eng->ctx, pix, 255);
                fz_matrix ctm = pdf_compute_page_matrix(bounds, norm_rot, rast_px_per_pt, 0.0f, (float)(-by));
                fz_rect scissor = { 0.0f, 0.0f, (float)rast_w, (float)bh };
                dev = fz_new_draw_device(eng->ctx, fz_identity, pix);
                fz_run_display_list(eng->ctx, dl, dev, ctm, scissor, NULL);
                fz_close_device(eng->ctx, dev);
            }
            fz_always(eng->ctx) {
                fz_drop_device(eng->ctx, dev);
                fz_drop_pixmap(eng->ctx, pix);
            }
            fz_catch(eng->ctx) {
                fz_rethrow(eng->ctx);
            }

            bmi.bmiHeader.biHeight = -bh;
            int dy0 = dest_y0 + (int)lround(((double)by / (double)rast_h) * (double)dest_h);
            int dy1 = dest_y0 + (int)lround(((double)(by + bh) / (double)rast_h) * (double)dest_h);
            int dh = dy1 - dy0;
            if (dh < 1) dh = 1;
            StretchDIBits(printer_dc, dest_x0, dy0, dest_w, dh, 0, 0, rast_w, bh, band, &bmi, DIB_RGB_COLORS, SRCCOPY);
        }
        ok = true;
    }
    fz_always(eng->ctx) {
        free(band);
        fz_drop_display_list(eng->ctx, dl);
        fz_drop_page(eng->ctx, page);
    }
    fz_catch(eng->ctx) {
        ok = false;
    }
    pdf_purge_all_caches(eng);
    UI_UNLOCK(eng);
    return ok;
}

bool pdf_engine_create_encrypted_test_pdf(const wchar_t *src_pdf, const wchar_t *dst_pdf, const char *user_pw) {
    if (!src_pdf || !dst_pdf || !user_pw || !user_pw[0]) return false;
    char *src_u8 = niro_wide_to_utf8(src_pdf);
    char *dst_u8 = niro_wide_to_utf8(dst_pdf);
    if (!src_u8 || !dst_u8) { free(src_u8); free(dst_u8); return false; }

    bool ok = false;
    fz_context *ctx = fz_new_context(NULL, NULL, FZ_STORE_DEFAULT);
    if (ctx) {
        fz_document *doc = NULL;
        fz_try(ctx) {
            fz_register_document_handlers(ctx);
            doc = fz_open_document(ctx, src_u8);
            pdf_document *pdoc = pdf_specifics(ctx, doc);
            if (!pdoc) fz_throw(ctx, FZ_ERROR_GENERIC, "not pdf");
            pdf_write_options opts = pdf_default_write_options;
            opts.do_encrypt = PDF_ENCRYPT_AES_128;
            strncpy_s(opts.opwd_utf8, sizeof(opts.opwd_utf8), user_pw, _TRUNCATE);
            strncpy_s(opts.upwd_utf8, sizeof(opts.upwd_utf8), user_pw, _TRUNCATE);
            pdf_save_document(ctx, pdoc, dst_u8, &opts);
            ok = true;
        }
        fz_always(ctx) {
            fz_drop_document(ctx, doc);
        }
        fz_catch(ctx) {
            ok = false;
        }
        fz_drop_context(ctx);
    }
    free(src_u8);
    free(dst_u8);
    return ok;
}
