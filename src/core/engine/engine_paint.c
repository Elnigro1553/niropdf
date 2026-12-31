#include "engine_internal.h"

/* --- Public lifecycle --- */

PdfEngineState *pdf_engine_create(size_t store_limit_bytes) {
    (void)store_limit_bytes;
    PdfEngineState *eng = (PdfEngineState *)calloc(1, sizeof(PdfEngineState));
    if (!eng) return NULL;
    InitializeCriticalSection(&eng->lock);
    eng->cache_page_index = -1;
    eng->smart_dark_mode = true;
    eng_clear_crop_cache_unlocked(eng);
    eng->renderer = niro_render_create();
    niro_search_scratch_init(&eng->search_scratch);
    return eng;
}

static void close_unlocked(PdfEngineState *eng) {
    eng_clear_interaction_cache_unlocked(eng);
    eng_clear_crop_cache_unlocked(eng);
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
    eng_free_band_dib(eng);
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
        eng_get_effective_bounds_unlocked(eng, 0, &b0);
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
    bool ok = eng_get_effective_bounds_unlocked(eng, page_index, &b);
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
    eng_free_band_dib(eng);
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
    eng_clear_interaction_cache_unlocked(eng);
    UI_UNLOCK(eng);
}

void pdf_engine_set_auto_crop(PdfEngineState *eng, bool enabled) {
    if (!eng) return;
    UI_LOCK(eng);
    if (eng->auto_crop != enabled) {
        eng->auto_crop = enabled;
        eng_clear_crop_cache_unlocked(eng);
        eng_clear_interaction_cache_unlocked(eng);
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
    GeoMat ctm = eng_compute_page_geo_matrix(bounds, rot_steps, px_per_pt, (float)px0, (float)py0_band);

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
            NiroRectF pr = eng_geo_rect(mr, ctm);
            int hx0 = (int)floorf(pr.x0) - 1, hy0 = (int)floorf(pr.y0) - 1;
            int hx1 = (int)ceilf(pr.x1) + 1,  hy1 = (int)ceilf(pr.y1) + 1;
            if (hy1 <= cy0 || hy0 >= cy1 || hx1 <= cx0 || hx0 >= cx1) continue;
            if (hx0 < cx0) hx0 = cx0; if (hy0 < cy0) hy0 = cy0;
            if (hx1 > cx1) hx1 = cx1; if (hy1 > cy1) hy1 = cy1;
            const uint8_t *rgb = k_hl_rgb[h->color_id & 3];
            eng_blend_rect_bgra(eng->band_bits, eng->band_w, eng->band_h, hx0, hy0, hx1, hy1, rgb[0], rgb[1], rgb[2], 95);
        }
    }

    if (selection && selection->char_count > 0 && selection->page_index == pidx) {
        eng_ensure_cache_page(eng, pidx, true, false);
        if (eng->cache_chars && eng->cache_char_count > 0) {
            int32_t s = selection->start_char < 0 ? 0 : selection->start_char;
            int32_t e = s + selection->char_count;
            if (e > eng->cache_char_count) e = eng->cache_char_count;
            for (int32_t i = s; i < e; i++) {
                NiroRectF pr = eng_geo_rect(eng->cache_chars[i].rect, ctm);
                int hx0 = (int)floorf(pr.x0), hy0 = (int)floorf(pr.y0);
                int hx1 = (int)ceilf(pr.x1),  hy1 = (int)ceilf(pr.y1);
                if (hy1 > cy0 && hy0 < cy1 && hx1 > cx0 && hx0 < cx1) {
                    if (hx0 < cx0) hx0 = cx0; if (hy0 < cy0) hy0 = cy0;
                    if (hx1 > cx1) hx1 = cx1; if (hy1 > cy1) hy1 = cy1;
                    eng_blend_rect_bgra(eng->band_bits, eng->band_w, eng->band_h, hx0, hy0, hx1, hy1, 0x2B, 0x7D, 0xE9, 90);
                }
            }
        }
    }

    if (matches && match_count > 0) {
        /* Linear scan works for ANY wrap-around order [start..N-1, 0..start-1] */
        for (int32_t mi = 0; mi < match_count; mi++) {
            if (matches[mi].page_index != pidx) continue;
            NiroRectF mr = { matches[mi].x0, matches[mi].y0, matches[mi].x1, matches[mi].y1 };
            NiroRectF pr = eng_geo_rect(mr, ctm);
            int hx0 = (int)floorf(pr.x0) - 1, hy0 = (int)floorf(pr.y0) - 1;
            int hx1 = (int)ceilf(pr.x1) + 1,  hy1 = (int)ceilf(pr.y1) + 2;
            if (hy1 <= cy0 || hy0 >= cy1 || hx1 <= cx0 || hx0 >= cx1) continue;
            if (hx0 < cx0) hx0 = cx0; if (hy0 < cy0) hy0 = cy0;
            if (hx1 > cx1) hx1 = cx1; if (hy1 > cy1) hy1 = cy1;
            if (mi == active_match_index) {
                /* Bright vivid yellow fill + crisp golden-amber 1px outline */
                eng_blend_rect_bgra(eng->band_bits, eng->band_w, eng->band_h, hx0, hy0, hx1, hy1, 0xFF, 0xD8, 0x00, 175);
                eng_blend_rect_bgra(eng->band_bits, eng->band_w, eng->band_h, hx0, hy0, hx1, hy0 + 1, 0xD9, 0x77, 0x00, 230);
                eng_blend_rect_bgra(eng->band_bits, eng->band_w, eng->band_h, hx0, hy1 - 1, hx1, hy1, 0xD9, 0x77, 0x00, 230);
                eng_blend_rect_bgra(eng->band_bits, eng->band_w, eng->band_h, hx0, hy0, hx0 + 1, hy1, 0xD9, 0x77, 0x00, 230);
                eng_blend_rect_bgra(eng->band_bits, eng->band_w, eng->band_h, hx1 - 1, hy0, hx1, hy1, 0xD9, 0x77, 0x00, 230);
            } else {
                /* Classic highlighter yellow */
                eng_blend_rect_bgra(eng->band_bits, eng->band_w, eng->band_h, hx0, hy0, hx1, hy1, 0xFF, 0xF0, 0x33, 130);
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
    uint32_t border_bgra = eng_colorref_to_bgra(pal.page_border);
    uint32_t page_bg_bgra = (theme == THEME_DARK) ? 0xFF202228u : (theme == THEME_SEPIA ? 0xFFF4ECDAu : 0xFFFFFFFFu);

    int cx0 = px0 < 0 ? 0 : px0;
    int cx1 = px1 > view_w ? view_w : px1;
    int cy0 = py0_band < 0 ? 0 : py0_band;
    int cy1 = py1_band > bh ? bh : py1_band;
    if (cx0 >= cx1 || cy0 >= cy1) return;

    eng_fill_rect_bgra(eng->band_bits, eng->band_w, eng->band_h, px0 - 1, py0_band - 1, px1 + 1, py1_band + 1, border_bgra);

    if (placeholder_only) {
        eng_fill_rect_bgra(eng->band_bits, eng->band_w, eng->band_h, cx0, cy0, cx1, cy1, page_bg_bgra);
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
                    bool keep_dark = (theme == THEME_DARK && eng->smart_dark_mode &&
                                      eng_is_dark_page_slice(eng->band_bits, eng->band_w, cx0, cy0, cx1, cy1));
                    if (keep_dark) {
                        for (int y = cy0; y < cy1; y++) {
                            uint8_t *row = eng->band_bits + ((size_t)y * (size_t)eng->band_w + (size_t)cx0) * 4u;
                            for (int x = 0; x < sw; x++) row[x * 4 + 3] = 255;
                        }
                    } else {
                        for (int y = cy0; y < cy1; y++) {
                            eng_apply_theme_filter_sse2_ex(eng->band_bits + ((size_t)y * (size_t)eng->band_w + (size_t)cx0) * 4, sw, theme, eng->smart_dark_mode);
                        }
                    }
                }
            }
        }
    }

    if (!rendered && eng_ensure_fallback_open_unlocked(eng)) {
        float bx0 = 0, by0 = 0, bx1 = 0, by1 = 0;
        const uint8_t *shm = fallback_client_render_band_ex(
            eng->fallback, pidx, view_w, -py0_band, bh,
            rot_steps, (int)theme, eng->auto_crop, eng->smart_dark_mode, px_per_pt, (float)px0,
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
        eng_fill_rect_bgra(eng->band_bits, eng->band_w, eng->band_h, cx0, cy0, cx1, cy1, page_bg_bgra);
    }

    draw_overlays_on_band(eng, pidx, bounds, rot_steps, px_per_pt, px0, py0_band, cx0, cy0, cx1, cy1,
                          matches, match_count, active_match_index, selection);

    /* Crisp 1px page border */
    eng_fill_rect_bgra(eng->band_bits, eng->band_w, eng->band_h, px0 - 1, cy0, px0, cy1, border_bgra);
    eng_fill_rect_bgra(eng->band_bits, eng->band_w, eng->band_h, px1, cy0, px1 + 1, cy1, border_bgra);
    if (py0_band >= 0 && py0_band < bh)
        eng_fill_rect_bgra(eng->band_bits, eng->band_w, eng->band_h, px0 - 1, py0_band - 1, px1 + 1, py0_band, border_bgra);
    if (py1_band >= 0 && py1_band < bh)
        eng_fill_rect_bgra(eng->band_bits, eng->band_w, eng->band_h, px0 - 1, py1_band, px1 + 1, py1_band + 1, border_bgra);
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
    uint32_t bg_bgra = eng_colorref_to_bgra(pal.viewport_bg);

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
    if (eng_get_effective_bounds_unlocked(eng, page_index, &bounds)) {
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
        if (!eng_ensure_band_dib(eng, hdc_dest, bw, bh)) { UI_UNLOCK(eng); return; }
        eng_fill_rect_bgra(eng->band_bits, eng->band_w, eng->band_h, 0, 0, bw, bh, bg_bgra);
        paint_page_slice(eng, page_index, bounds, vp->rotation_steps, px_per_pt,
                         px0 - bx0, py0 - by0, px0 + pw - bx0, py0 + ph - by0,
                         bw, bh, theme, false,
                         matches, match_count, active_match_index, selection);
        BitBlt(hdc_dest, bx0, dest_y_offset + by0, bw, bh, eng->band_dc, 0, 0, SRCCOPY);
        UI_UNLOCK(eng);
        return;
    }

    int band_h = NIRO_BAND_HEIGHT;
    if (!eng_ensure_band_dib(eng, hdc_dest, view_w, band_h)) { UI_UNLOCK(eng); return; }

    for (int by = 0; by < view_h; by += band_h) {
        int bh = view_h - by;
        if (bh > band_h) bh = band_h;
        eng_fill_rect_bgra(eng->band_bits, eng->band_w, eng->band_h, 0, 0, view_w, bh, bg_bgra);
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
    uint32_t bg_bgra = eng_colorref_to_bgra(pal.viewport_bg);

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
        if (pidxs[k] >= 0 && eng_get_effective_bounds_unlocked(eng, pidxs[k], &bounds[k])) {
            viewport_update_page_size(vp, pidxs[k], bounds[k].x1 - bounds[k].x0, bounds[k].y1 - bounds[k].y0);
        }
    }

    int lx = 0, ly = 0, lw = 0, lh = 0, rx = 0, ry = 0, rw = 0, rh = 0;
    pdf_engine_two_page_layout(vp, page_index, view_w, view_h, px_per_pt, 24.0, 12.0, scroll_x_px, scroll_y_px,
                               &lidx, &ridx, &lx, &ly, &lw, &lh, &rx, &ry, &rw, &rh, NULL, NULL);

    int band_h = eng->core ? view_h : NIRO_BAND_HEIGHT;
    if (!eng_ensure_band_dib(eng, hdc_dest, view_w, band_h)) { UI_UNLOCK(eng); return; }

    int px0[2] = { lx, rx }, py0[2] = { ly, ry };
    int px1[2] = { lx + lw, rx + rw }, py1[2] = { ly + lh, ry + rh };
    for (int by = 0; by < view_h; by += band_h) {
        int bh = view_h - by;
        if (bh > band_h) bh = band_h;
        eng_fill_rect_bgra(eng->band_bits, eng->band_w, eng->band_h, 0, 0, view_w, bh, bg_bgra);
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
    uint32_t bg_bgra = eng_colorref_to_bgra(pal.viewport_bg);
    if (!eng->is_open || page_index < 0 || page_index >= eng->page_count) {
        HBRUSH br = CreateSolidBrush(pal.viewport_bg);
        RECT rc = { 0, dest_y_offset, view_w, dest_y_offset + view_h };
        FillRect(hdc_dest, &rc, br);
        DeleteObject(br);
        UI_UNLOCK(eng);
        return;
    }
    NiroRectF bounds = { 0, 0, 612.0f, 792.0f };
    eng_get_effective_bounds_unlocked(eng, page_index, &bounds);
    int nr = ((rot_steps % 4) + 4) % 4;
    bool swap = (nr == 1 || nr == 3);
    int pw = (int)ceil((double)(swap ? (bounds.y1 - bounds.y0) : (bounds.x1 - bounds.x0)) * px_per_pt);
    int ph = (int)ceil((double)(swap ? (bounds.x1 - bounds.x0) : (bounds.y1 - bounds.y0)) * px_per_pt);
    double margin = 18.0;
    double tw = (double)pw + margin * 2.0, th = (double)ph + margin * 2.0;
    int px0 = (int)floor(((double)view_w > tw ? ((double)view_w - (double)pw) * 0.5 : margin) - scroll_x_px);
    int py0 = (int)floor(((double)view_h > th ? ((double)view_h - (double)ph) * 0.5 : margin) - scroll_y_px);

    int band_h = eng->core ? view_h : NIRO_BAND_HEIGHT;
    if (!eng_ensure_band_dib(eng, hdc_dest, view_w, band_h)) { UI_UNLOCK(eng); return; }
    for (int by = 0; by < view_h; by += band_h) {
        int bh = view_h - by;
        if (bh > band_h) bh = band_h;
        eng_fill_rect_bgra(eng->band_bits, eng->band_w, eng->band_h, 0, 0, view_w, bh, bg_bgra);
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
    uint32_t bg_bgra = eng_colorref_to_bgra(pal.viewport_bg);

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
        if (!placeholder_only && eng_get_effective_bounds_unlocked(eng, pidx, &bounds[k])) {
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
    if (!eng_ensure_band_dib(eng, hdc_dest, view_w, band_h)) { UI_UNLOCK(eng); return; }

    for (int by = 0; by < view_h; by += band_h) {
        int bh = view_h - by;
        if (bh > band_h) bh = band_h;
        eng_fill_rect_bgra(eng->band_bits, eng->band_w, eng->band_h, 0, 0, view_w, bh, bg_bgra);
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

