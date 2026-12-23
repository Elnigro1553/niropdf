#include "pdf_engine.h"
#include "mupdf/fitz.h"
#include <emmintrin.h>

/* Stubs for optional libarchive support disabled in stripped MuPDF build */
int fz_is_libarchive_archive(fz_context *ctx, fz_stream *file) { (void)ctx; (void)file; return 0; }
fz_archive *fz_open_libarchive_archive_with_stream(fz_context *ctx, fz_stream *file) { (void)ctx; (void)file; return NULL; }

struct PdfEngineState {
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
};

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
    (void)script; (void)language;
    return win_load_system_font(ctx, serif ? "Times" : "Arial", bold, italic, 0);
}

/* --- SSE2 color filters (Sepia / Dark) directly on BGRA32 DIBSection memory --- */

static void apply_theme_filter_sse2(uint8_t *bgra, int pixel_count, ReadingTheme theme) {
    if (theme == THEME_LIGHT || pixel_count <= 0)
        return;

    int total_bytes = pixel_count * 4;
    if (theme == THEME_SEPIA) {
        /* B *= 210/256, G *= 238/256, R *= 250/256, A = 255 */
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
        /* Soft night inversion: white -> #202228 (B=40,G=34,R=32), black -> #E4E7EE */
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
    if (eng->band_dc) {
        DeleteDC(eng->band_dc);
        eng->band_dc = NULL;
    }
    if (eng->band_bmp) {
        DeleteObject(eng->band_bmp);
        eng->band_bmp = NULL;
    }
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
    bmi.bmiHeader.biHeight = -h; /* top-down */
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

/* --- Public API --- */

PdfEngineState *pdf_engine_create(size_t store_limit_bytes) {
    PdfEngineState *eng = (PdfEngineState *)calloc(1, sizeof(PdfEngineState));
    if (!eng) return NULL;
    eng->store_limit = store_limit_bytes > 0 ? store_limit_bytes : NIRO_MUPDF_STORE_BYTES;
    eng->ctx = fz_new_context(NULL, NULL, eng->store_limit);
    if (!eng->ctx) {
        free(eng);
        return NULL;
    }
    fz_register_document_handlers(eng->ctx);
    fz_install_load_system_font_funcs(
        eng->ctx,
        win_load_system_font,
        win_load_system_cjk_font,
        win_load_system_fallback_font);
    return eng;
}

void pdf_engine_destroy(PdfEngineState *eng) {
    if (!eng) return;
    pdf_engine_close(eng);
    free_band_dib(eng);
    if (eng->ctx) {
        fz_drop_context(eng->ctx);
        eng->ctx = NULL;
    }
    free(eng);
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
    if (!eng || !path_w || !*path_w)
        return false;

    pdf_engine_close(eng);

    char *path_u8 = niro_wide_to_utf8(path_w);
    if (!path_u8) {
        if (err_buf && err_cap) swprintf(err_buf, err_cap, L"No se pudo convertir la ruta UTF-8.");
        return false;
    }

    fz_document *doc = NULL;
    int count = 0;
    float p0w = 612.0f, p0h = 792.0f;
    char err_u8[256] = {0};

    fz_try(eng->ctx) {
        doc = fz_open_document(eng->ctx, path_u8);
        if (fz_needs_password(eng->ctx, doc)) {
            fz_throw(eng->ctx, FZ_ERROR_GENERIC, "PDF protegido con contraseña.");
        }
        count = fz_count_pages(eng->ctx, doc);
        if (count <= 0) {
            fz_throw(eng->ctx, FZ_ERROR_GENERIC, "El documento PDF no contiene páginas.");
        }
        fz_page *p0 = fz_load_page(eng->ctx, doc, 0);
        fz_try(eng->ctx) {
            fz_rect r = fz_bound_page(eng->ctx, p0);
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
        if (err_buf && err_cap) {
            wchar_t *ew = niro_utf8_to_wide(err_u8);
            swprintf(err_buf, err_cap, L"%s", ew ? ew : L"No se pudo abrir el PDF.");
            free(ew);
        }
        return false;
    }

    eng->doc = doc;
    eng->page_count = count;
    wcsncpy_s(eng->path_w, MAX_PATH * 2, path_w, _TRUNCATE);
    if (out_page_count) *out_page_count = count;
    if (out_p0_w) *out_p0_w = p0w;
    if (out_p0_h) *out_p0_h = p0h;
    fz_empty_store(eng->ctx);
    return true;
}

void pdf_engine_close(PdfEngineState *eng) {
    if (!eng) return;
    if (eng->doc) {
        fz_drop_document(eng->ctx, eng->doc);
        eng->doc = NULL;
    }
    eng->page_count = 0;
    eng->path_w[0] = L'\0';
    if (eng->ctx) {
        fz_empty_store(eng->ctx);
    }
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

bool pdf_engine_get_page_size(PdfEngineState *eng, int32_t page_index, float *out_w, float *out_h) {
    if (!eng || !eng->doc || page_index < 0 || page_index >= eng->page_count)
        return false;

    bool ok = false;
    fz_try(eng->ctx) {
        fz_page *page = fz_load_page(eng->ctx, eng->doc, page_index);
        fz_try(eng->ctx) {
            fz_rect r = fz_bound_page(eng->ctx, page);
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

void pdf_engine_empty_store(PdfEngineState *eng) {
    if (eng && eng->ctx) {
        fz_empty_store(eng->ctx);
    }
}

void pdf_engine_trim_memory(PdfEngineState *eng) {
    if (eng && eng->ctx) {
        fz_empty_store(eng->ctx);
    }
    HeapCompact(GetProcessHeap(), 0);
}

/* Binary search first match index with page_index >= target */
static int32_t find_first_match_for_page(const SearchMatch *matches, int32_t count, int32_t page_index) {
    int32_t lo = 0, hi = count;
    while (lo < hi) {
        int32_t mid = lo + (hi - lo) / 2;
        if (matches[mid].page_index < page_index)
            lo = mid + 1;
        else
            hi = mid;
    }
    return lo;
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
    int32_t active_match_index)
{
    if (!eng || !hdc_dest || view_w <= 0 || view_h <= 0)
        return;

    uint32_t bg_bgra = colorref_to_bgra(niro_theme_viewport_bg(theme));
    uint32_t border_bgra = colorref_to_bgra(niro_theme_page_border(theme));
    uint32_t page_bg_bgra = (theme == THEME_DARK) ? 0xFF202228u : (theme == THEME_SEPIA ? 0xFFF4ECDAu : 0xFFFFFFFFu);

    if (!eng->doc || !vp || vp->page_count <= 0) {
        HBRUSH br = CreateSolidBrush(niro_theme_viewport_bg(theme));
        RECT rc = { 0, dest_y_offset, view_w, dest_y_offset + view_h };
        FillRect(hdc_dest, &rc, br);
        DeleteObject(br);
        return;
    }

    int32_t first_page = 0, last_page = -1;
    viewport_find_visible_range(vp, scroll_y_px, view_h, px_per_pt, &first_page, &last_page);
    if (last_page < first_page)
        return;

    /* Load visible pages once for the whole frame (usually 1-2 pages) */
    int32_t vis_count = last_page - first_page + 1;
    if (vis_count > 16) vis_count = 16;

    fz_page *pages[16] = {0};
    fz_rect bounds[16] = {0};
    int page_x0[16] = {0}, page_x1[16] = {0};
    int page_y0[16] = {0}, page_y1[16] = {0};

    for (int32_t k = 0; k < vis_count; k++) {
        int32_t pidx = first_page + k;
        if (!placeholder_only) {
            fz_try(eng->ctx) {
                pages[k] = fz_load_page(eng->ctx, eng->doc, pidx);
                bounds[k] = fz_bound_page(eng->ctx, pages[k]);
                float pw = bounds[k].x1 - bounds[k].x0;
                float ph = bounds[k].y1 - bounds[k].y0;
                viewport_update_page_size(vp, pidx, pw, ph);
            }
            fz_catch(eng->ctx) {
                if (pages[k]) { fz_drop_page(eng->ctx, pages[k]); pages[k] = NULL; }
            }
        }
        PageMetric *pm = &vp->pages[pidx];
        int pw_px = (int)ceil((double)pm->w_pts * px_per_pt);
        int ph_px = (int)ceil((double)pm->h_pts * px_per_pt);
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
            if (pages[k]) fz_drop_page(eng->ctx, pages[k]);
        }
        return;
    }

    /* Render horizontal bands of NIRO_BAND_HEIGHT pixels directly into DIBSection */
    for (int by = 0; by < view_h; by += NIRO_BAND_HEIGHT) {
        int bh = view_h - by;
        if (bh > NIRO_BAND_HEIGHT) bh = NIRO_BAND_HEIGHT;

        fill_rect_bgra(eng->band_bits, eng->band_w, eng->band_h, 0, 0, view_w, bh, bg_bgra);

        for (int32_t k = 0; k < vis_count; k++) {
            int32_t pidx = first_page + k;
            int py0 = page_y0[k] - by;
            int py1 = page_y1[k] - by;
            if (py1 <= 0 || py0 >= bh)
                continue;

            int px0 = page_x0[k];
            int px1 = page_x1[k];
            int cx0 = px0 < 0 ? 0 : px0;
            int cx1 = px1 > view_w ? view_w : px1;
            int cy0 = py0 < 0 ? 0 : py0;
            int cy1 = py1 > bh ? bh : py1;
            if (cx0 >= cx1 || cy0 >= cy1)
                continue;

            /* 1px border around page */
            fill_rect_bgra(eng->band_bits, eng->band_w, eng->band_h, px0 - 1, py0 - 1, px1 + 1, py1 + 1, border_bgra);

            if (placeholder_only || !pages[k]) {
                fill_rect_bgra(eng->band_bits, eng->band_w, eng->band_h, cx0, cy0, cx1, cy1, page_bg_bgra);
                continue;
            }

            /* Render page slice directly onto band memory (zero intermediate copy!) */
            int slice_w = cx1 - cx0;

            /* Point MuPDF directly at the full band DIBSection if page fits horizontally,
               otherwise render into sub-rect bbox shifted inside the band buffer. */
            fz_irect clip = { cx0, cy0, cx1, cy1 };
            fz_matrix ctm = fz_scale((float)px_per_pt, (float)px_per_pt);
            ctm = fz_pre_translate(ctm, -bounds[k].x0, -bounds[k].y0);
            ctm.e += (float)px0;
            ctm.f += (float)py0;

            fz_pixmap *pix = NULL;
            fz_device *dev = NULL;
            fz_path *clip_path = NULL;
            fz_try(eng->ctx) {
                /* Direct pointer into DIBSection at (0, 0) with width=eng->band_w! */
                fz_irect band_bbox = { 0, 0, view_w, bh };
                pix = fz_new_pixmap_with_bbox_and_data(
                    eng->ctx,
                    fz_device_bgr(eng->ctx),
                    band_bbox,
                    NULL,
                    1, /* alpha = 1 -> 4 bytes BGRA32 matching GDI DIBSection */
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
                fz_run_page_contents(eng->ctx, pages[k], dev, ctm, NULL);
                fz_run_page_annots(eng->ctx, pages[k], dev, ctm, NULL);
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

            /* Apply Sepia/Dark theme filter in-place using SSE2 only over the page rows */
            if (theme != THEME_LIGHT) {
                for (int y = cy0; y < cy1; y++) {
                    uint8_t *row_ptr = eng->band_bits + ((size_t)y * (size_t)eng->band_w + (size_t)cx0) * 4;
                    apply_theme_filter_sse2(row_ptr, slice_w, theme);
                }
            }

            /* Draw search match highlights intersecting this band */
            if (matches && match_count > 0) {
                int32_t m_start = find_first_match_for_page(matches, match_count, pidx);
                for (int32_t mi = m_start; mi < match_count && matches[mi].page_index == pidx; mi++) {
                    const SearchMatch *m = &matches[mi];
                    int hx0 = (int)floor((m->x0 - bounds[k].x0) * px_per_pt + px0);
                    int hy0 = (int)floor((m->y0 - bounds[k].y0) * px_per_pt + py0);
                    int hx1 = (int)ceil((m->x1 - bounds[k].x0) * px_per_pt + px0);
                    int hy1 = (int)ceil((m->y1 - bounds[k].y0) * px_per_pt + py0);
                    if (hy1 <= cy0 || hy0 >= cy1 || hx1 <= cx0 || hx0 >= cx1)
                        continue;
                    bool is_active = (mi == active_match_index);
                    if (is_active)
                        blend_rect_bgra(eng->band_bits, eng->band_w, eng->band_h, hx0, hy0, hx1, hy1, 0xFF, 0x7A, 0x00, 145);
                    else
                        blend_rect_bgra(eng->band_bits, eng->band_w, eng->band_h, hx0, hy0, hx1, hy1, 0xFF, 0xD4, 0x00, 110);
                }
            }

            /* Re-ensure 1px page border on top of any edge overdraw */
            fill_rect_bgra(eng->band_bits, eng->band_w, eng->band_h, px0 - 1, cy0, px0, cy1, border_bgra);
            fill_rect_bgra(eng->band_bits, eng->band_w, eng->band_h, px1, cy0, px1 + 1, cy1, border_bgra);
            if (py0 >= 0 && py0 < bh)
                fill_rect_bgra(eng->band_bits, eng->band_w, eng->band_h, px0 - 1, py0 - 1, px1 + 1, py0, border_bgra);
            if (py1 >= 0 && py1 < bh)
                fill_rect_bgra(eng->band_bits, eng->band_w, eng->band_h, px0 - 1, py1, px1 + 1, py1 + 1, border_bgra);
        }

        BitBlt(hdc_dest, 0, dest_y_offset + by, view_w, bh, eng->band_dc, 0, 0, SRCCOPY);
    }

    for (int32_t k = 0; k < vis_count; k++) {
        if (pages[k]) fz_drop_page(eng->ctx, pages[k]);
    }

    /* Immediately drop MuPDF decoded store to keep RAM pinned near the floor */
    fz_empty_store(eng->ctx);
    if ((++eng->paint_counter & 31) == 0) {
        HeapCompact(GetProcessHeap(), 0);
    }
}
