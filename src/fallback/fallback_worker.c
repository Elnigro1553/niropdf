#include "common.h"
#include "fallback_proto.h"
#include "mupdf/fitz.h"
#include "mupdf/pdf.h"
#include <emmintrin.h>

/* Stubs for optional libarchive support disabled in stripped MuPDF build */
int fz_is_libarchive_archive(fz_context *ctx, fz_stream *file) { (void)ctx; (void)file; return 0; }
fz_archive *fz_open_libarchive_archive_with_stream(fz_context *ctx, fz_stream *file) { (void)ctx; (void)file; return NULL; }

typedef struct FbWorkerState {
    NiroMuHeap mu_heap;
    fz_alloc_context mu_alloc;
    fz_context *ctx;
    fz_document *doc;
    int32_t page_count;
    bool auto_crop;

    /* Cached display list for active page to speed up banded rendering */
    int32_t dl_page;
    fz_rect dl_raw_bounds;
    fz_rect dl_eff_bounds;
    fz_display_list *dl;

    /* Shared memory mapping (inherited from parent) */
    HANDLE h_shm;
    uint8_t *shm_ptr;
    size_t shm_size;
} FbWorkerState;

static void apply_worker_mitigations(void) {
    typedef BOOL(WINAPI *SetProcMitFn)(PROCESS_MITIGATION_POLICY, PVOID, SIZE_T);
    HMODULE k32 = GetModuleHandleW(L"kernel32.dll");
    if (!k32) return;
    SetProcMitFn pSetMit = (SetProcMitFn)GetProcAddress(k32, "SetProcessMitigationPolicy");
    if (!pSetMit) return;

    PROCESS_MITIGATION_IMAGE_LOAD_POLICY img_pol;
    memset(&img_pol, 0, sizeof(img_pol));
    img_pol.NoRemoteImages = 1;
    img_pol.NoLowMandatoryLabelImages = 1;
    img_pol.PreferSystem32Images = 1;
    pSetMit(ProcessImageLoadPolicy, &img_pol, sizeof(img_pol));

    PROCESS_MITIGATION_STRICT_HANDLE_CHECK_POLICY hnd_pol;
    memset(&hnd_pol, 0, sizeof(hnd_pol));
    hnd_pol.RaiseExceptionOnInvalidHandleReference = 1;
    hnd_pol.HandleExceptionsPermanentlyEnabled = 1;
    pSetMit(ProcessStrictHandleCheckPolicy, &hnd_pol, sizeof(hnd_pol));

    PROCESS_MITIGATION_DYNAMIC_CODE_POLICY acg_pol;
    memset(&acg_pol, 0, sizeof(acg_pol));
    acg_pol.ProhibitDynamicCode = 1;
    pSetMit(ProcessDynamicCodePolicy, &acg_pol, sizeof(acg_pol));
}

static bool read_all(HANDLE h, void *buf, size_t len) {
    uint8_t *p = (uint8_t *)buf;
    size_t got = 0;
    while (got < len) {
        DWORD chunk = (DWORD)((len - got) > 0x40000000ULL ? 0x40000000U : (len - got));
        DWORD rd = 0;
        if (!ReadFile(h, p + got, chunk, &rd, NULL) || rd == 0) return false;
        got += rd;
    }
    return true;
}

static bool write_all(HANDLE h, const void *buf, size_t len) {
    const uint8_t *p = (const uint8_t *)buf;
    size_t sent = 0;
    while (sent < len) {
        DWORD chunk = (DWORD)((len - sent) > 0x40000000ULL ? 0x40000000U : (len - sent));
        DWORD wr = 0;
        if (!WriteFile(h, p + sent, chunk, &wr, NULL) || wr == 0) return false;
        sent += wr;
    }
    return true;
}

static fz_font *win_load_font_file(fz_context *ctx, const char *name, const wchar_t *file_name, int index) {
    wchar_t win_dir[MAX_PATH];
    UINT n = GetWindowsDirectoryW(win_dir, MAX_PATH);
    if (n == 0 || n >= MAX_PATH - 32) return NULL;
    wchar_t full_w[MAX_PATH];
    swprintf(full_w, MAX_PATH, L"%s\\Fonts\\%s", win_dir, file_name);
    if (GetFileAttributesW(full_w) == INVALID_FILE_ATTRIBUTES) return NULL;
    char *full_u8 = niro_wide_to_utf8(full_w);
    if (!full_u8) return NULL;
    fz_font *font = NULL;
    fz_try(ctx) { font = fz_new_font_from_file(ctx, name, full_u8, index, 0); }
    fz_catch(ctx) { font = NULL; }
    free(full_u8);
    return font;
}

static fz_font *win_load_system_font(fz_context *ctx, const char *name, int bold, int italic, int needs_exact_metrics) {
    (void)needs_exact_metrics;
    const wchar_t *c = L"arial.ttf";
    if (name && (strstr(name, "Courier") || strstr(name, "Mono") || strstr(name, "Consolas"))) {
        c = (bold && italic) ? L"courbi.ttf" : (bold ? L"courbd.ttf" : (italic ? L"couri.ttf" : L"cour.ttf"));
    } else if (name && (strstr(name, "Times") || strstr(name, "Serif") || strstr(name, "Georgia") || strstr(name, "Cambria"))) {
        c = (bold && italic) ? L"timesbi.ttf" : (bold ? L"timesbd.ttf" : (italic ? L"timesi.ttf" : L"times.ttf"));
    } else {
        c = (bold && italic) ? L"arialbi.ttf" : (bold ? L"arialbd.ttf" : (italic ? L"ariali.ttf" : L"arial.ttf"));
    }
    return win_load_font_file(ctx, name ? name : "SystemFallback", c, 0);
}

static fz_font *win_load_system_cjk_font(fz_context *ctx, const char *name, int ordering, int serif) {
    (void)serif;
    const wchar_t *c = L"msyh.ttc";
    if (ordering == FZ_ADOBE_JAPAN) c = L"YuGothR.ttc";
    else if (ordering == FZ_ADOBE_KOREA) c = L"malgun.ttf";
    else if (ordering == FZ_ADOBE_CNS) c = L"msjh.ttc";
    fz_font *f = win_load_font_file(ctx, name ? name : "SystemCJK", c, 0);
    if (!f) f = win_load_font_file(ctx, name ? name : "SystemCJK", L"msgothic.ttc", 0);
    return f;
}

static fz_font *win_load_system_fallback_font(fz_context *ctx, int script, int language, int serif, int bold, int italic) {
    (void)language;
    const wchar_t *c = NULL;
    switch (script) {
#ifdef UCDN_SCRIPT_ARABIC
        case UCDN_SCRIPT_ARABIC: c = bold ? L"tahomabd.ttf" : L"tahoma.ttf"; break;
#endif
#ifdef UCDN_SCRIPT_HEBREW
        case UCDN_SCRIPT_HEBREW: c = bold ? L"arialbd.ttf" : L"arial.ttf"; break;
#endif
#ifdef UCDN_SCRIPT_THAI
        case UCDN_SCRIPT_THAI: c = bold ? L"leelawdb.ttf" : L"leelawui.ttf"; break;
#endif
#ifdef UCDN_SCRIPT_DEVANAGARI
        case UCDN_SCRIPT_DEVANAGARI: c = bold ? L"NirmalaB.ttf" : L"Nirmala.ttf"; break;
#endif
#ifdef UCDN_SCRIPT_COMMON
        case UCDN_SCRIPT_COMMON: c = L"seguisym.ttf"; break;
#endif
        default: break;
    }
    if (c) {
        fz_font *f = win_load_font_file(ctx, "SystemScriptFallback", c, 0);
        if (f) return f;
    }
    return win_load_system_font(ctx, serif ? "Times" : "Arial", bold, italic, 0);
}

static void fb_silent_msg(void *user, const char *message) {
    (void)user;
    (void)message;
}

static bool init_mu(FbWorkerState *w) {
    w->mu_heap.heap = HeapCreate(0, 0, 0);
    w->mu_heap.live_bytes = 0;
    w->mu_heap.peak_bytes = 0;
    if (!w->mu_heap.heap) return false;
    w->mu_alloc.user = &w->mu_heap;
    w->mu_alloc.malloc = niro_mu_malloc;
    w->mu_alloc.realloc = niro_mu_realloc;
    w->mu_alloc.free = niro_mu_free;
    w->ctx = fz_new_context(&w->mu_alloc, NULL, NIRO_MUPDF_STORE_BYTES);
    if (!w->ctx) { HeapDestroy(w->mu_heap.heap); w->mu_heap.heap = NULL; return false; }
    fz_set_warning_callback(w->ctx, fb_silent_msg, NULL);
    fz_set_error_callback(w->ctx, fb_silent_msg, NULL);
    fz_register_document_handlers(w->ctx);
    fz_install_load_system_font_funcs(w->ctx, win_load_system_font, win_load_system_cjk_font, win_load_system_fallback_font);
    w->dl_page = -1;
    return true;
}

static void drop_dl(FbWorkerState *w) {
    if (w->dl && w->ctx) fz_drop_display_list(w->ctx, w->dl);
    w->dl = NULL;
    w->dl_page = -1;
}

static void close_doc(FbWorkerState *w) {
    drop_dl(w);
    if (w->doc && w->ctx) fz_drop_document(w->ctx, w->doc);
    w->doc = NULL;
    w->page_count = 0;
    if (w->ctx) { fz_drop_context(w->ctx); w->ctx = NULL; }
    if (w->mu_heap.heap) { HeapDestroy(w->mu_heap.heap); w->mu_heap.heap = NULL; }
    w->mu_heap.live_bytes = 0;
    init_mu(w);
}

static void purge_caches(FbWorkerState *w) {
    if (!w->ctx) return;
    fz_empty_store(w->ctx);
    fz_purge_glyph_cache(w->ctx);
    if (w->doc) {
        pdf_document *pdoc = pdf_specifics(w->ctx, w->doc);
        if (pdoc) { pdf_clear_xref(w->ctx, pdoc); pdf_clear_xref(w->ctx, pdoc); }
    }
    if (w->mu_heap.heap) HeapCompact(w->mu_heap.heap, 0);
}

static fz_matrix compute_page_matrix(fz_rect bounds, int rot_steps, double px_per_pt, float ox, float oy) {
    int norm_rot = ((rot_steps % 4) + 4) % 4;
    float bw = bounds.x1 - bounds.x0;
    float bh = bounds.y1 - bounds.y0;
    fz_matrix m = fz_pre_translate(fz_identity, -bounds.x0, -bounds.y0);
    if (norm_rot == 1) { m = fz_concat(m, fz_rotate(90.0f));  m = fz_concat(m, fz_translate(bh, 0.0f)); }
    else if (norm_rot == 2) { m = fz_concat(m, fz_rotate(180.0f)); m = fz_concat(m, fz_translate(bw, bh)); }
    else if (norm_rot == 3) { m = fz_concat(m, fz_rotate(270.0f)); m = fz_concat(m, fz_translate(0.0f, bw)); }
    m = fz_concat(m, fz_scale((float)px_per_pt, (float)px_per_pt));
    m.e += ox;
    m.f += oy;
    return m;
}

static bool ensure_dl(FbWorkerState *w, int32_t page_index, bool auto_crop) {
    if (!w->doc || page_index < 0 || page_index >= w->page_count) return false;
    if (w->dl && w->dl_page == page_index && w->auto_crop == auto_crop) return true;
    drop_dl(w);
    fz_page *page = NULL;
    fz_device *ldev = NULL;
    fz_device *bdev = NULL;
    fz_try(w->ctx) {
        page = fz_load_page(w->ctx, w->doc, page_index);
        w->dl_raw_bounds = fz_bound_page(w->ctx, page);
        w->dl = fz_new_display_list(w->ctx, w->dl_raw_bounds);
        ldev = fz_new_list_device(w->ctx, w->dl);
        fz_run_page_contents(w->ctx, page, ldev, fz_identity, NULL);
        fz_run_page_annots(w->ctx, page, ldev, fz_identity, NULL);
        fz_close_device(w->ctx, ldev);

        w->dl_eff_bounds = w->dl_raw_bounds;
        if (auto_crop) {
            fz_rect ink = fz_empty_rect;
            bdev = fz_new_bbox_device(w->ctx, &ink);
            fz_run_display_list(w->ctx, w->dl, bdev, fz_identity, fz_infinite_rect, NULL);
            fz_close_device(w->ctx, bdev);
            if (!fz_is_empty_rect(ink) && !fz_is_infinite_rect(ink)) {
                ink = fz_intersect_rect(ink, w->dl_raw_bounds);
                if (!fz_is_empty_rect(ink) && (ink.x1 - ink.x0) >= 16.0f && (ink.y1 - ink.y0) >= 16.0f) {
                    const float pad = 10.0f;
                    w->dl_eff_bounds.x0 = fz_max(w->dl_raw_bounds.x0, ink.x0 - pad);
                    w->dl_eff_bounds.y0 = fz_max(w->dl_raw_bounds.y0, ink.y0 - pad);
                    w->dl_eff_bounds.x1 = fz_min(w->dl_raw_bounds.x1, ink.x1 + pad);
                    w->dl_eff_bounds.y1 = fz_min(w->dl_raw_bounds.y1, ink.y1 + pad);
                }
            }
        }
        w->dl_page = page_index;
        w->auto_crop = auto_crop;
    }
    fz_always(w->ctx) {
        fz_drop_device(w->ctx, bdev);
        fz_drop_device(w->ctx, ldev);
        fz_drop_page(w->ctx, page);
    }
    fz_catch(w->ctx) {
        drop_dl(w);
        return false;
    }
    return true;
}

static bool map_shm(FbWorkerState *w, uint64_t handle_val, size_t need_bytes) {
    HANDLE h = (HANDLE)(uintptr_t)handle_val;
    if (w->h_shm == h && w->shm_ptr && w->shm_size >= need_bytes) return true;
    if (w->shm_ptr) { UnmapViewOfFile(w->shm_ptr); w->shm_ptr = NULL; w->shm_size = 0; }
    if (w->h_shm && w->h_shm != h) { CloseHandle(w->h_shm); }
    w->h_shm = NULL;
    if (!h) return false;
    void *ptr = MapViewOfFile(h, FILE_MAP_WRITE, 0, 0, 0);
    if (!ptr) { CloseHandle(h); return false; }
    MEMORY_BASIC_INFORMATION mbi;
    memset(&mbi, 0, sizeof(mbi));
    VirtualQuery(ptr, &mbi, sizeof(mbi));
    w->h_shm = h;
    w->shm_ptr = (uint8_t *)ptr;
    w->shm_size = mbi.RegionSize;
    return w->shm_size >= need_bytes;
}

typedef struct SddImgRect {
    int x0, y0, x1, y1;
    uint8_t is_masked;
} SddImgRect;

typedef struct SmartDarkDev {
    fz_device super;
    int vw, bh;
    fz_rect clip_stack[32];
    uint8_t clip_is_mask[32];
    int clip_depth;
    int mask_depth;
    SddImgRect rects[128];
    int rect_cnt;
} SmartDarkDev;

static fz_rect sdd_cur_clip(const SmartDarkDev *d) {
    if (d->clip_depth >= 0 && d->clip_depth < 32) return d->clip_stack[d->clip_depth];
    return (fz_rect){ 0.0f, 0.0f, (float)d->vw, (float)d->bh };
}

static void sdd_push_clip(SmartDarkDev *d, fz_rect scissor, uint8_t is_mask) {
    fz_rect cur = fz_intersect_rect(sdd_cur_clip(d), scissor);
    if (d->clip_depth < 31) {
        d->clip_depth++;
        d->clip_stack[d->clip_depth] = cur;
        d->clip_is_mask[d->clip_depth] = is_mask;
    }
}

static void sdd_clip_path(fz_context *ctx, fz_device *dev, const fz_path *path, int even_odd, fz_matrix ctm, fz_rect scissor) {
    SmartDarkDev *d = (SmartDarkDev *)dev;
    sdd_push_clip(d, scissor, (d->clip_depth >= 0 && d->clip_depth < 32) ? d->clip_is_mask[d->clip_depth] : 0);
    fz_clip_path(ctx, dev->passthrough, path, even_odd, ctm, scissor);
}

static void sdd_clip_stroke_path(fz_context *ctx, fz_device *dev, const fz_path *path, const fz_stroke_state *stroke, fz_matrix ctm, fz_rect scissor) {
    SmartDarkDev *d = (SmartDarkDev *)dev;
    sdd_push_clip(d, scissor, (d->clip_depth >= 0 && d->clip_depth < 32) ? d->clip_is_mask[d->clip_depth] : 0);
    fz_clip_stroke_path(ctx, dev->passthrough, path, stroke, ctm, scissor);
}

static void sdd_clip_text(fz_context *ctx, fz_device *dev, const fz_text *text, fz_matrix ctm, fz_rect scissor) {
    SmartDarkDev *d = (SmartDarkDev *)dev;
    sdd_push_clip(d, scissor, (d->clip_depth >= 0 && d->clip_depth < 32) ? d->clip_is_mask[d->clip_depth] : 0);
    fz_clip_text(ctx, dev->passthrough, text, ctm, scissor);
}

static void sdd_clip_stroke_text(fz_context *ctx, fz_device *dev, const fz_text *text, const fz_stroke_state *stroke, fz_matrix ctm, fz_rect scissor) {
    SmartDarkDev *d = (SmartDarkDev *)dev;
    sdd_push_clip(d, scissor, (d->clip_depth >= 0 && d->clip_depth < 32) ? d->clip_is_mask[d->clip_depth] : 0);
    fz_clip_stroke_text(ctx, dev->passthrough, text, stroke, ctm, scissor);
}

static void sdd_clip_image_mask(fz_context *ctx, fz_device *dev, fz_image *img, fz_matrix ctm, fz_rect scissor) {
    SmartDarkDev *d = (SmartDarkDev *)dev;
    sdd_push_clip(d, scissor, 1);
    fz_clip_image_mask(ctx, dev->passthrough, img, ctm, scissor);
}

static void sdd_pop_clip(fz_context *ctx, fz_device *dev) {
    SmartDarkDev *d = (SmartDarkDev *)dev;
    if (d->clip_depth > 0) d->clip_depth--;
    fz_pop_clip(ctx, dev->passthrough);
}

static void sdd_begin_mask(fz_context *ctx, fz_device *dev, fz_rect area, int luminosity, fz_colorspace *cs, const float *bc, fz_color_params cp) {
    SmartDarkDev *d = (SmartDarkDev *)dev;
    d->mask_depth++;
    fz_begin_mask(ctx, dev->passthrough, area, luminosity, cs, bc, cp);
}

static void sdd_end_mask(fz_context *ctx, fz_device *dev, fz_function *fn) {
    SmartDarkDev *d = (SmartDarkDev *)dev;
    if (d->mask_depth > 0) d->mask_depth--;
    sdd_push_clip(d, sdd_cur_clip(d), 1);
    fz_end_mask_tr(ctx, dev->passthrough, fn);
}

static void sdd_fill_image(fz_context *ctx, fz_device *dev, fz_image *img, fz_matrix ctm, float alpha, fz_color_params cp) {
    SmartDarkDev *d = (SmartDarkDev *)dev;
    fz_fill_image(ctx, dev->passthrough, img, ctm, alpha, cp);
    if (!img || d->mask_depth > 0 || alpha < 0.78f || d->rect_cnt >= 128) return;
    if (img->w < 64 || img->h < 64) return;
    if (!img->colorspace || fz_colorspace_n(ctx, img->colorspace) < 3) return;

    fz_rect r = fz_transform_rect(fz_unit_rect, ctm);
    r = fz_intersect_rect(r, sdd_cur_clip(d));
    int x0 = (int)floorf(r.x0), y0 = (int)floorf(r.y0);
    int x1 = (int)ceilf(r.x1),  y1 = (int)ceilf(r.y1);
    if (x0 < 0) x0 = 0; if (y0 < 0) y0 = 0;
    if (x1 > d->vw) x1 = d->vw; if (y1 > d->bh) y1 = d->bh;
    if (x0 >= x1 || y0 >= y1) return;

    uint8_t is_masked = (d->clip_depth >= 0 && d->clip_depth < 32) ? d->clip_is_mask[d->clip_depth] : 0;
    d->rects[d->rect_cnt++] = (SddImgRect){ x0, y0, x1, y1, is_masked };
}

static void sdd_apply_tags(const SmartDarkDev *d, uint8_t *samples, ptrdiff_t stride) {
    for (int i = 0; i < d->rect_cnt; i++) {
        SddImgRect ir = d->rects[i];
        for (int y = ir.y0; y < ir.y1; y++) {
            uint8_t *row = samples + (ptrdiff_t)y * stride;
            for (int x = ir.x0; x < ir.x1; x++) {
                uint8_t *p = row + (size_t)x * 4u;
                if (ir.is_masked && p[0] >= 250 && p[1] >= 250 && p[2] >= 250) continue;
                p[3] = 254;
            }
        }
    }
}

static fz_device *sdd_new_device(fz_context *ctx, fz_device *inner, int vw, int bh) {
    SmartDarkDev *d = fz_new_derived_passthrough_device(ctx, inner, SmartDarkDev);
    d->vw = vw;
    d->bh = bh;
    d->clip_depth = 0;
    d->clip_stack[0] = (fz_rect){ 0.0f, 0.0f, (float)vw, (float)bh };
    d->clip_is_mask[0] = 0;
    d->mask_depth = 0;
    d->rect_cnt = 0;
    d->super.clip_path = sdd_clip_path;
    d->super.clip_stroke_path = sdd_clip_stroke_path;
    d->super.clip_text = sdd_clip_text;
    d->super.clip_stroke_text = sdd_clip_stroke_text;
    d->super.clip_image_mask = sdd_clip_image_mask;
    d->super.pop_clip = sdd_pop_clip;
    d->super.begin_mask = sdd_begin_mask;
    d->super.end_mask = sdd_end_mask;
    d->super.fill_image = sdd_fill_image;
    return &d->super;
}

static bool is_dark_page_bgra(const uint8_t *bgra, int stride_px, int x0, int y0, int x1, int y1) {
    if (!bgra || stride_px <= 0 || x1 - x0 < 64 || y1 - y0 < 64) return false;
    int w = x1 - x0, h = y1 - y0;
    int dark_cnt = 0, white_cnt = 0, total = 0;
    for (int gy = 0; gy < 16; gy++) {
        int y = y0 + (gy * h + h / 2) / 16;
        if (y >= y1) y = y1 - 1;
        const uint8_t *row = bgra + (size_t)y * (size_t)stride_px * 4u;
        for (int gx = 0; gx < 16; gx++) {
            int x = x0 + (gx * w + w / 2) / 16;
            if (x >= x1) x = x1 - 1;
            const uint8_t *p = row + (size_t)x * 4u;
            int mx = p[0] > p[1] ? p[0] : p[1]; if (p[2] > mx) mx = p[2];
            int mn = p[0] < p[1] ? p[0] : p[1]; if (p[2] < mn) mn = p[2];
            if (mx < 90) dark_cnt++;
            else if (mn > 220) white_cnt++;
            total++;
        }
    }
    return (total > 0 && dark_cnt * 4 >= total * 3 && white_cnt * 10 <= total);
}

static void apply_theme_sse2(uint8_t *bgra, int px_count, int theme, bool smart_dark) {
    if (theme == 0 || px_count <= 0) return;
    int total = px_count * 4;
    if (theme == 1) {
        const __m128i zero = _mm_setzero_si128();
        const __m128i mult = _mm_setr_epi16(210, 238, 250, 256, 210, 238, 250, 256);
        int i = 0;
        for (; i + 16 <= total; i += 16) {
            __m128i v = _mm_loadu_si128((const __m128i *)(bgra + i));
            __m128i lo = _mm_srli_epi16(_mm_mullo_epi16(_mm_unpacklo_epi8(v, zero), mult), 8);
            __m128i hi = _mm_srli_epi16(_mm_mullo_epi16(_mm_unpackhi_epi8(v, zero), mult), 8);
            _mm_storeu_si128((__m128i *)(bgra + i), _mm_packus_epi16(lo, hi));
        }
        for (; i < total; i += 4) {
            bgra[i + 0] = (uint8_t)((bgra[i + 0] * 210) >> 8);
            bgra[i + 1] = (uint8_t)((bgra[i + 1] * 238) >> 8);
            bgra[i + 2] = (uint8_t)((bgra[i + 2] * 250) >> 8);
        }
    } else if (theme == 2) {
        const __m128i zero = _mm_setzero_si128();
        const __m128i ff   = _mm_set1_epi16(255);
        const __m128i mult = _mm_setr_epi16(202, 200, 200, 0, 202, 200, 200, 0);
        const __m128i addc = _mm_setr_epi16(36, 31, 28, 255, 36, 31, 28, 255);
        int i = 0;
        for (; i + 16 <= total; i += 16) {
            if (smart_dark && (bgra[i + 3] == 254 || bgra[i + 7] == 254 || bgra[i + 11] == 254 || bgra[i + 15] == 254)) {
                for (int k = 0; k < 16; k += 4) {
                    if (bgra[i + k + 3] == 254) {
                        bgra[i + k + 3] = 255;
                    } else {
                        bgra[i + k + 0] = (uint8_t)(36 + (((255 - bgra[i + k + 0]) * 202) >> 8));
                        bgra[i + k + 1] = (uint8_t)(31 + (((255 - bgra[i + k + 1]) * 200) >> 8));
                        bgra[i + k + 2] = (uint8_t)(28 + (((255 - bgra[i + k + 2]) * 200) >> 8));
                        bgra[i + k + 3] = 255;
                    }
                }
                continue;
            }
            __m128i v = _mm_loadu_si128((const __m128i *)(bgra + i));
            __m128i lo = _mm_sub_epi16(ff, _mm_unpacklo_epi8(v, zero));
            __m128i hi = _mm_sub_epi16(ff, _mm_unpackhi_epi8(v, zero));
            lo = _mm_add_epi16(addc, _mm_srli_epi16(_mm_mullo_epi16(lo, mult), 8));
            hi = _mm_add_epi16(addc, _mm_srli_epi16(_mm_mullo_epi16(hi, mult), 8));
            _mm_storeu_si128((__m128i *)(bgra + i), _mm_packus_epi16(lo, hi));
        }
        for (; i < total; i += 4) {
            if (smart_dark && bgra[i + 3] == 254) {
                bgra[i + 3] = 255;
            } else {
                bgra[i + 0] = (uint8_t)(36 + (((255 - bgra[i + 0]) * 202) >> 8));
                bgra[i + 1] = (uint8_t)(31 + (((255 - bgra[i + 1]) * 200) >> 8));
                bgra[i + 2] = (uint8_t)(28 + (((255 - bgra[i + 2]) * 200) >> 8));
                bgra[i + 3] = 255;
            }
        }
    }
}

/* Custom fz_stream backed by a read-only Win32 HANDLE (works under Low Integrity with zero filesystem access) */
typedef struct WinHandleStream {
    HANDLE h;
    uint8_t buf[4096];
} WinHandleStream;

static int whs_next(fz_context *ctx, fz_stream *stm, size_t max) {
    (void)ctx; (void)max;
    WinHandleStream *s = (WinHandleStream *)stm->state;
    DWORD rd = 0;
    if (!ReadFile(s->h, s->buf, sizeof(s->buf), &rd, NULL) || rd == 0) return EOF;
    stm->rp = s->buf;
    stm->wp = s->buf + rd;
    stm->pos += rd;
    return *stm->rp++;
}

static void whs_seek(fz_context *ctx, fz_stream *stm, int64_t offset, int whence) {
    WinHandleStream *s = (WinHandleStream *)stm->state;
    LARGE_INTEGER li; li.QuadPart = offset;
    LARGE_INTEGER np; np.QuadPart = 0;
    DWORD mm = (whence == 0) ? FILE_BEGIN : (whence == 1 ? FILE_CURRENT : FILE_END);
    if (!SetFilePointerEx(s->h, li, &np, mm)) {
        fz_throw(ctx, FZ_ERROR_GENERIC, "seek failed");
    }
    stm->pos = np.QuadPart;
    stm->rp = s->buf;
    stm->wp = s->buf;
}

static void whs_drop(fz_context *ctx, void *state) {
    WinHandleStream *s = (WinHandleStream *)state;
    if (s) {
        if (s->h && s->h != INVALID_HANDLE_VALUE) CloseHandle(s->h);
        fz_free(ctx, s);
    }
}

static void serialize_outline(fz_context *ctx, fz_document *doc, fz_outline *ol, uint16_t depth,
                              uint8_t **buf, size_t *len, size_t *cap, int32_t *node_count) {
    if (!ol || depth > 24) return;
    for (fz_outline *cur = ol; cur; cur = cur->next) {
        int32_t page = -1;
        if (cur->page.page >= 0) page = cur->page.page;
        else if (cur->uri && !fz_is_external_link(ctx, cur->uri)) {
            fz_try(ctx) {
                fz_location loc = fz_resolve_link(ctx, doc, cur->uri, NULL, NULL);
                if (loc.page >= 0) page = loc.page;
            }
            fz_catch(ctx) { page = -1; }
        }
        wchar_t *tw = cur->title ? niro_utf8_to_wide(cur->title) : NULL;
        const wchar_t *use_t = tw ? tw : L"(Sin título)";
        size_t tchars = wcslen(use_t);
        if (tchars > 250) tchars = 250;

        size_t need = sizeof(FbOutlineRec) + tchars * sizeof(wchar_t);
        if (*len + need > *cap) {
            size_t ncap = *cap ? *cap * 2 : 8192;
            while (ncap < *len + need) ncap *= 2;
            uint8_t *nb = (uint8_t *)realloc(*buf, ncap);
            if (!nb) { free(tw); return; }
            *buf = nb;
            *cap = ncap;
        }
        FbOutlineRec rec = { page, depth, (uint16_t)tchars };
        memcpy(*buf + *len, &rec, sizeof(rec)); *len += sizeof(rec);
        memcpy(*buf + *len, use_t, tchars * sizeof(wchar_t)); *len += tchars * sizeof(wchar_t);
        (*node_count)++;
        free(tw);
        if (cur->down) serialize_outline(ctx, doc, cur->down, (uint16_t)(depth + 1), buf, len, cap, node_count);
    }
}

int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE hPrev, LPWSTR lpCmd, int nShow) {
    (void)hInst; (void)hPrev; (void)lpCmd; (void)nShow;
    apply_worker_mitigations();

    HANDLE h_in  = GetStdHandle(STD_INPUT_HANDLE);
    HANDLE h_out = GetStdHandle(STD_OUTPUT_HANDLE);
    if (!h_in || !h_out) return 1;

    FbWorkerState w;
    memset(&w, 0, sizeof(w));
    if (!init_mu(&w)) return 2;

    for (;;) {
        FbReqHdr req;
        if (!read_all(h_in, &req, sizeof(req)) || req.magic != FB_PROTO_MAGIC) break;

        uint8_t *payload = NULL;
        if (req.payload_len > 0 && req.payload_len <= (16u * 1024u * 1024u)) {
            payload = (uint8_t *)malloc((size_t)req.payload_len + 1);
            if (!payload || !read_all(h_in, payload, req.payload_len)) {
                free(payload);
                break;
            }
            payload[req.payload_len] = 0;
        }

        FbRespHdr resp;
        memset(&resp, 0, sizeof(resp));
        resp.magic = FB_PROTO_MAGIC;
        resp.status = -1;
        uint8_t *rpay = NULL;

        if (req.cmd == FB_CMD_QUIT) {
            resp.status = 0;
            write_all(h_out, &resp, sizeof(resp));
            free(payload);
            break;
        } else if (req.cmd == FB_CMD_CLOSE) {
            close_doc(&w);
            resp.status = 0;
        } else if (req.cmd == FB_CMD_TRIM) {
            drop_dl(&w);
            purge_caches(&w);
            EmptyWorkingSet(GetCurrentProcess());
            resp.status = 0;
        } else if (req.cmd == FB_CMD_MEM_INFO) {
            resp.status = 0;
            resp.a = (int32_t)(w.mu_heap.live_bytes / 1024);
            resp.b = (int32_t)(w.mu_heap.peak_bytes / 1024);
        } else if (req.cmd == FB_CMD_OPEN) {
            close_doc(&w);
            const char *pw_u8 = (payload && req.payload_len > 0) ? (const char *)payload : NULL;
            HANDLE h_pdf = (HANDLE)(uintptr_t)req.handle_val;
            bool needs_pw = false;
            fz_document *doc = NULL;
            fz_stream *stm = NULL;
            int pc = 0;
            float p0w = 612.0f, p0h = 792.0f;
            fz_try(w.ctx) {
                if (h_pdf && h_pdf != INVALID_HANDLE_VALUE) {
                    LARGE_INTEGER z = {0};
                    SetFilePointerEx(h_pdf, z, NULL, FILE_BEGIN);
                    WinHandleStream *whs = fz_malloc_struct(w.ctx, WinHandleStream);
                    whs->h = h_pdf;
                    stm = fz_new_stream(w.ctx, whs, whs_next, whs_drop);
                    stm->seek = whs_seek;
                    doc = fz_open_document_with_stream(w.ctx, "pdf", stm);
                    fz_drop_stream(w.ctx, stm);
                    stm = NULL;
                    h_pdf = NULL;
                } else {
                    fz_throw(w.ctx, FZ_ERROR_GENERIC, "missing pdf handle");
                }
                if (fz_needs_password(w.ctx, doc)) {
                    if (!pw_u8 || !pw_u8[0] || !fz_authenticate_password(w.ctx, doc, pw_u8)) {
                        needs_pw = true;
                        fz_throw(w.ctx, FZ_ERROR_GENERIC, "password required");
                    }
                }
                pc = fz_count_pages(w.ctx, doc);
                if (pc <= 0) fz_throw(w.ctx, FZ_ERROR_GENERIC, "empty pdf");
                fz_page *p0 = fz_load_page(w.ctx, doc, 0);
                fz_rect r = fz_bound_page(w.ctx, p0);
                fz_drop_page(w.ctx, p0);
                if (r.x1 > r.x0) p0w = r.x1 - r.x0;
                if (r.y1 > r.y0) p0h = r.y1 - r.y0;
            }
            fz_catch(w.ctx) {
                if (stm) fz_drop_stream(w.ctx, stm);
                else if (h_pdf && h_pdf != INVALID_HANDLE_VALUE) CloseHandle(h_pdf);
                if (doc) fz_drop_document(w.ctx, doc);
                doc = NULL;
            }
            if (doc) {
                w.doc = doc;
                w.page_count = pc;
                resp.status = 0;
                resp.a = pc;
                resp.f0 = p0w;
                resp.f1 = p0h;
                purge_caches(&w);
            } else {
                resp.status = needs_pw ? -2 : -1;
            }
        } else if (req.cmd == FB_CMD_PAGE_BOUNDS) {
            if (ensure_dl(&w, req.page_index, req.a != 0)) {
                fz_rect r = (req.a != 0) ? w.dl_eff_bounds : w.dl_raw_bounds;
                resp.status = 0;
                resp.f0 = r.x0; resp.f1 = r.y0; resp.f2 = r.x1; resp.f3 = r.y1;
            }
        } else if (req.cmd == FB_CMD_RENDER_BAND) {
            int vw = req.a, bh = req.d;
            int rot = req.b & 3;
            int theme = (req.b >> 8) & 3;
            bool auto_crop = ((req.b >> 16) & 1) != 0;
            bool smart_dark = ((req.b >> 17) & 1) != 0;
            int by = req.c;
            size_t need = (size_t)vw * (size_t)bh * 4;
            if (vw > 0 && bh > 0 && vw <= 16384 && bh <= 16384 && (uint64_t)vw * (uint64_t)bh * 4u <= (128u * 1024u * 1024u) &&
                map_shm(&w, req.handle_val, need) && ensure_dl(&w, req.page_index, auto_crop)) {
                fz_rect bounds = auto_crop ? w.dl_eff_bounds : w.dl_raw_bounds;
                fz_matrix ctm = compute_page_matrix(bounds, rot, (double)req.f0, req.f1, (float)(-by));
                fz_irect bbox = { 0, 0, vw, bh };
                fz_pixmap *pix = NULL;
                fz_device *inner = NULL;
                fz_device *dev = NULL;
                fz_try(w.ctx) {
                    pix = fz_new_pixmap_with_bbox_and_data(w.ctx, fz_device_bgr(w.ctx), bbox, NULL, 1, w.shm_ptr);
                    fz_clear_pixmap_with_value(w.ctx, pix, 255);
                    inner = fz_new_draw_device(w.ctx, fz_identity, pix);
                    bool use_sdd = (theme == 2 && smart_dark);
                    if (use_sdd) {
                        dev = sdd_new_device(w.ctx, inner, vw, bh);
                        inner = NULL;
                    } else {
                        dev = inner;
                        inner = NULL;
                    }
                    fz_rect clip_r = { 0.0f, 0.0f, (float)vw, (float)bh };
                    fz_run_display_list(w.ctx, w.dl, dev, ctm, clip_r, NULL);
                    fz_close_device(w.ctx, dev);
                    if (use_sdd) sdd_apply_tags((const SmartDarkDev *)dev, w.shm_ptr, pix->stride);
                    resp.status = 0;
                    resp.a = vw; resp.b = bh;
                    resp.f0 = bounds.x0; resp.f1 = bounds.y0; resp.f2 = bounds.x1; resp.f3 = bounds.y1;
                }
                fz_always(w.ctx) {
                    fz_drop_device(w.ctx, dev);
                    fz_drop_device(w.ctx, inner);
                    fz_drop_pixmap(w.ctx, pix);
                }
                fz_catch(w.ctx) { resp.status = -1; }
                if (resp.status == 0 && theme != 0) {
                    bool keep_dark = false;
                    if (theme == 2 && smart_dark) {
                        fz_rect pr = fz_transform_rect(bounds, ctm);
                        int px0 = (int)floorf(pr.x0), py0 = (int)floorf(pr.y0);
                        int px1 = (int)ceilf(pr.x1),  py1 = (int)ceilf(pr.y1);
                        if (px0 < 0) px0 = 0; if (py0 < 0) py0 = 0;
                        if (px1 > vw) px1 = vw; if (py1 > bh) py1 = bh;
                        keep_dark = is_dark_page_bgra(w.shm_ptr, vw, px0, py0, px1, py1);
                    }
                    if (keep_dark) {
                        for (int i = 3; i < vw * bh * 4; i += 4) w.shm_ptr[i] = 255;
                    } else {
                        apply_theme_sse2(w.shm_ptr, vw * bh, theme, smart_dark);
                    }
                }
                purge_caches(&w);
            }
        } else if (req.cmd == FB_CMD_RENDER_THUMB) {
            int max_w = req.a, max_h = req.b;
            int theme = req.c & 3;
            bool smart_dark = ((req.c >> 8) & 1) != 0;
            if (max_w > 0 && max_h > 0 && ensure_dl(&w, req.page_index, false)) {
                fz_rect r = w.dl_raw_bounds;
                float pw = r.x1 - r.x0, ph = r.y1 - r.y0;
                if (pw > 1.0f && ph > 1.0f) {
                    float sx = (float)max_w / pw, sy = (float)max_h / ph;
                    float scale = sx < sy ? sx : sy;
                    int tw = (int)floorf(pw * scale + 0.5f), th = (int)floorf(ph * scale + 0.5f);
                    if (tw < 1) tw = 1; if (th < 1) th = 1;
                    size_t need = (size_t)tw * (size_t)th * 4;
                    if (map_shm(&w, req.handle_val, need)) {
                        fz_irect bbox = { 0, 0, tw, th };
                        fz_pixmap *pix = NULL; fz_device *inner = NULL; fz_device *dev = NULL;
                        fz_try(w.ctx) {
                            pix = fz_new_pixmap_with_bbox_and_data(w.ctx, fz_device_bgr(w.ctx), bbox, NULL, 1, w.shm_ptr);
                            fz_clear_pixmap_with_value(w.ctx, pix, 255);
                            fz_matrix ctm = fz_pre_translate(fz_scale(scale, scale), -r.x0, -r.y0);
                            inner = fz_new_draw_device(w.ctx, fz_identity, pix);
                            bool use_sdd = (theme == 2 && smart_dark);
                            if (use_sdd) {
                                dev = sdd_new_device(w.ctx, inner, tw, th);
                                inner = NULL;
                            } else {
                                dev = inner;
                                inner = NULL;
                            }
                            fz_rect clip_r = { 0.0f, 0.0f, (float)tw, (float)th };
                            fz_run_display_list(w.ctx, w.dl, dev, ctm, clip_r, NULL);
                            fz_close_device(w.ctx, dev);
                            if (use_sdd) sdd_apply_tags((const SmartDarkDev *)dev, w.shm_ptr, pix->stride);
                            resp.status = 0; resp.a = tw; resp.b = th;
                        }
                        fz_always(w.ctx) { fz_drop_device(w.ctx, dev); fz_drop_device(w.ctx, inner); fz_drop_pixmap(w.ctx, pix); }
                        fz_catch(w.ctx) { resp.status = -1; }
                        if (resp.status == 0 && theme != 0) {
                            bool keep_dark = (theme == 2 && smart_dark && is_dark_page_bgra(w.shm_ptr, tw, 0, 0, tw, th));
                            if (keep_dark) {
                                for (int i = 3; i < tw * th * 4; i += 4) w.shm_ptr[i] = 255;
                            } else {
                                apply_theme_sse2(w.shm_ptr, tw * th, theme, smart_dark);
                            }
                        }
                        purge_caches(&w);
                    }
                }
            }
        } else if (req.cmd == FB_CMD_EXTRACT_TEXT) {
            if (w.doc && req.page_index >= 0 && req.page_index < w.page_count) {
                fz_page *page = NULL; fz_stext_page *st = NULL; fz_device *dev = NULL;
                size_t cap = 256, cnt = 0;
                FbTextChar *arr = (FbTextChar *)malloc(cap * sizeof(FbTextChar));
                fz_try(w.ctx) {
                    page = fz_load_page(w.ctx, w.doc, req.page_index);
                    fz_rect pb = fz_bound_page(w.ctx, page);
                    fz_stext_options opts; memset(&opts, 0, sizeof(opts)); opts.flags = FZ_STEXT_DEHYPHENATE;
                    st = fz_new_stext_page(w.ctx, pb);
                    dev = fz_new_stext_device(w.ctx, st, &opts);
                    fz_run_page_contents(w.ctx, page, dev, fz_identity, NULL);
                    fz_close_device(w.ctx, dev);
                    for (fz_stext_block *blk = st->first_block; blk; blk = blk->next) {
                        if (blk->type != FZ_STEXT_BLOCK_TEXT) continue;
                        for (fz_stext_line *ln = blk->u.t.first_line; ln; ln = ln->next) {
                            for (fz_stext_char *ch = ln->first_char; ch; ch = ch->next) {
                                if (cnt >= cap) {
                                    cap *= 2;
                                    FbTextChar *na = (FbTextChar *)realloc(arr, cap * sizeof(FbTextChar));
                                    if (!na) break;
                                    arr = na;
                                }
                                fz_quad q = ch->quad;
                                FbTextChar tc;
                                memset(&tc, 0, sizeof(tc));
                                tc.cp = (uint32_t)ch->c;
                                tc.x0 = fz_min(fz_min(q.ul.x, q.ur.x), fz_min(q.ll.x, q.lr.x)) - pb.x0;
                                tc.y0 = fz_min(fz_min(q.ul.y, q.ur.y), fz_min(q.ll.y, q.lr.y)) - pb.y0;
                                tc.x1 = fz_max(fz_max(q.ul.x, q.ur.x), fz_max(q.ll.x, q.lr.x)) - pb.x0;
                                tc.y1 = fz_max(fz_max(q.ul.y, q.ur.y), fz_max(q.ll.y, q.lr.y)) - pb.y0;
                                tc.newline_after = (ch->next == NULL) ? 1 : 0;
                                arr[cnt++] = tc;
                            }
                        }
                    }
                    resp.status = 0;
                    resp.a = (int32_t)cnt;
                    resp.payload_len = (uint32_t)(cnt * sizeof(FbTextChar));
                    rpay = (uint8_t *)arr;
                    arr = NULL;
                }
                fz_always(w.ctx) {
                    fz_drop_device(w.ctx, dev);
                    fz_drop_stext_page(w.ctx, st);
                    fz_drop_page(w.ctx, page);
                }
                fz_catch(w.ctx) { resp.status = -1; }
                free(arr);
                purge_caches(&w);
            }
        } else if (req.cmd == FB_CMD_LOAD_LINKS) {
            if (w.doc && req.page_index >= 0 && req.page_index < w.page_count) {
                fz_page *page = NULL; fz_link *lnks = NULL;
                size_t cap = 16, cnt = 0;
                FbLinkRec *arr = (FbLinkRec *)malloc(cap * sizeof(FbLinkRec));
                fz_try(w.ctx) {
                    page = fz_load_page(w.ctx, w.doc, req.page_index);
                    fz_rect pb = fz_bound_page(w.ctx, page);
                    lnks = fz_load_links(w.ctx, page);
                    for (fz_link *l = lnks; l; l = l->next) {
                        if (!l->uri) continue;
                        if (cnt >= cap) {
                            cap *= 2;
                            FbLinkRec *na = (FbLinkRec *)realloc(arr, cap * sizeof(FbLinkRec));
                            if (!na) break;
                            arr = na;
                        }
                        FbLinkRec rec; memset(&rec, 0, sizeof(rec));
                        rec.x0 = l->rect.x0 - pb.x0; rec.y0 = l->rect.y0 - pb.y0;
                        rec.x1 = l->rect.x1 - pb.x0; rec.y1 = l->rect.y1 - pb.y0;
                        if (fz_is_external_link(w.ctx, l->uri)) {
                            rec.is_internal = 0; rec.target_page = -1;
                            strncpy_s(rec.uri, sizeof(rec.uri), l->uri, _TRUNCATE);
                            arr[cnt++] = rec;
                        } else {
                            int dest = -1;
                            fz_try(w.ctx) { dest = fz_resolve_link(w.ctx, w.doc, l->uri, NULL, NULL).page; }
                            fz_catch(w.ctx) { dest = -1; }
                            if (dest >= 0 && dest < w.page_count) {
                                rec.is_internal = 1; rec.target_page = dest;
                                arr[cnt++] = rec;
                            }
                        }
                    }
                    resp.status = 0; resp.b = (int32_t)cnt;
                    resp.payload_len = (uint32_t)(cnt * sizeof(FbLinkRec));
                    rpay = (uint8_t *)arr; arr = NULL;
                }
                fz_always(w.ctx) { fz_drop_link(w.ctx, lnks); fz_drop_page(w.ctx, page); }
                fz_catch(w.ctx) { resp.status = -1; }
                free(arr);
                purge_caches(&w);
            }
        } else if (req.cmd == FB_CMD_LOAD_OUTLINE) {
            if (w.doc) {
                fz_outline *ol = NULL;
                uint8_t *buf = NULL; size_t len = 0, cap = 0; int32_t ncnt = 0;
                fz_try(w.ctx) {
                    ol = fz_load_outline(w.ctx, w.doc);
                    if (ol) serialize_outline(w.ctx, w.doc, ol, 0, &buf, &len, &cap, &ncnt);
                    resp.status = 0; resp.b = ncnt;
                    resp.payload_len = (uint32_t)len;
                    rpay = buf; buf = NULL;
                }
                fz_always(w.ctx) { fz_drop_outline(w.ctx, ol); }
                fz_catch(w.ctx) { resp.status = -1; }
                free(buf);
                purge_caches(&w);
            }
        } else if (req.cmd == FB_CMD_CREATE_ENC_TEST) {
            /* Payload: src_u8\0pw_u8\0, handle_val = writable output file handle */
            if (payload && req.payload_len > 2 && req.handle_val) {
                const char *src_u8 = (const char *)payload;
                size_t l1 = strlen(src_u8);
                const char *pw_u8 = (l1 + 1 < req.payload_len) ? (src_u8 + l1 + 1) : "";
                HANDLE h_dst = (HANDLE)(uintptr_t)req.handle_val;
                if (src_u8[0] && pw_u8[0]) {
                    fz_document *doc = NULL;
                    fz_output *out = NULL;
                    fz_try(w.ctx) {
                        doc = fz_open_document(w.ctx, src_u8);
                        pdf_document *pdoc = pdf_specifics(w.ctx, doc);
                        if (!pdoc) fz_throw(w.ctx, FZ_ERROR_GENERIC, "not pdf");
                        fz_buffer *mb = fz_new_buffer(w.ctx, 4096);
                        fz_try(w.ctx) {
                            out = fz_new_output_with_buffer(w.ctx, mb);
                            pdf_write_options opts = pdf_default_write_options;
                            opts.do_encrypt = PDF_ENCRYPT_AES_128;
                            strncpy_s(opts.opwd_utf8, sizeof(opts.opwd_utf8), pw_u8, _TRUNCATE);
                            strncpy_s(opts.upwd_utf8, sizeof(opts.upwd_utf8), pw_u8, _TRUNCATE);
                            pdf_write_document(w.ctx, pdoc, out, &opts);
                            fz_close_output(w.ctx, out);
                            unsigned char *bdata = NULL;
                            size_t blen = fz_buffer_storage(w.ctx, mb, &bdata);
                            DWORD wr = 0;
                            if (blen > 0 && WriteFile(h_dst, bdata, (DWORD)blen, &wr, NULL) && wr == (DWORD)blen) {
                                resp.status = 0;
                            }
                        }
                        fz_always(w.ctx) {
                            fz_drop_output(w.ctx, out);
                            fz_drop_buffer(w.ctx, mb);
                        }
                        fz_catch(w.ctx) { fz_rethrow(w.ctx); }
                    }
                    fz_always(w.ctx) { fz_drop_document(w.ctx, doc); }
                    fz_catch(w.ctx) { resp.status = -1; }
                }
                CloseHandle(h_dst);
            }
        }

        write_all(h_out, &resp, sizeof(resp));
        if (resp.payload_len > 0 && rpay) write_all(h_out, rpay, resp.payload_len);
        free(rpay);
        free(payload);
    }

    if (w.shm_ptr) UnmapViewOfFile(w.shm_ptr);
    if (w.h_shm) CloseHandle(w.h_shm);
    drop_dl(&w);
    if (w.doc && w.ctx) fz_drop_document(w.ctx, w.doc);
    if (w.ctx) fz_drop_context(w.ctx);
    if (w.mu_heap.heap) HeapDestroy(w.mu_heap.heap);
    return 0;
}
