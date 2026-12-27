#include "niro_render.h"
#include <ctype.h>
#include <ft2build.h>
#include FT_FREETYPE_H
#include FT_GLYPH_H
#include FT_MODULE_H
#include <freetype/ftsystem.h>
#include "jpeglib.h"
#include <setjmp.h>

#define NR_FACE_CACHE_SLOTS 6
#define NR_MAX_PATH_PTS     4096
#define NR_MAX_SUBPATHS     512
#define NR_MAX_GS_STACK     32

typedef struct NrMat {
    double a, b, c, d, e, f;
} NrMat;

static inline NrMat nr_id(void) { return (NrMat){ 1, 0, 0, 1, 0, 0 }; }
static inline NrMat nr_mul(NrMat m1, NrMat m2) {
    NrMat r;
    r.a = m1.a * m2.a + m1.b * m2.c;
    r.b = m1.a * m2.b + m1.b * m2.d;
    r.c = m1.c * m2.a + m1.d * m2.c;
    r.d = m1.c * m2.b + m1.d * m2.d;
    r.e = m1.e * m2.a + m1.f * m2.c + m2.e;
    r.f = m1.e * m2.b + m1.f * m2.d + m2.f;
    return r;
}
static inline void nr_pt(NrMat m, double x, double y, double *ox, double *oy) {
    *ox = x * m.a + y * m.c + m.e;
    *oy = x * m.b + y * m.d + m.f;
}

typedef struct NrFaceSlot {
    const NiroCoreDoc *doc;
    uint32_t font_obj;
    uint32_t last_use;
    FT_Face face;
    NiroBuf font_bytes; /* stays alive while FT_Face uses FT_New_Memory_Face */
    bool is_fallback;
    bool has_charmap_uni;
    bool is_type0;
} NrFaceSlot;

struct NiroRenderState {
    HANDLE ft_heap;
    struct FT_MemoryRec_ ft_mem;
    FT_Library ft_lib;
    NiroInflateCtx *ic;
    NrFaceSlot faces[NR_FACE_CACHE_SLOTS];
    uint32_t face_tick;
    NiroFontCache font_cache;

    /* Reusable scratch buffers (all on ft_heap, freed completely on trim!) */
    NiroBuf content_buf;
    NiroBuf tmp_buf;
    NiroBuf res_buf;
    NiroBuf str_buf;
};

static void *nr_ft_alloc(FT_Memory memory, long size) {
    HANDLE h = (HANDLE)memory->user;
    if (size <= 0) return NULL;
    return HeapAlloc(h, 0, (SIZE_T)size);
}

static void nr_ft_free(FT_Memory memory, void *block) {
    if (!block) return;
    HANDLE h = (HANDLE)memory->user;
    HeapFree(h, 0, block);
}

static void *nr_ft_realloc(FT_Memory memory, long cur_size, long new_size, void *block) {
    (void)cur_size;
    HANDLE h = (HANDLE)memory->user;
    if (!block) return (new_size > 0) ? HeapAlloc(h, 0, (SIZE_T)new_size) : NULL;
    if (new_size <= 0) { HeapFree(h, 0, block); return NULL; }
    return HeapReAlloc(h, 0, block, (SIZE_T)new_size);
}

static bool ensure_ft_ready(NiroRenderState *rs) {
    if (!rs) return false;
    if (rs->ft_heap && rs->ft_lib) return true;
    if (!rs->ft_heap) {
        rs->ft_heap = HeapCreate(HEAP_NO_SERIALIZE, 0, 0);
        if (!rs->ft_heap) return false;
    }
    rs->ft_mem.user    = rs->ft_heap;
    rs->ft_mem.alloc   = nr_ft_alloc;
    rs->ft_mem.free    = nr_ft_free;
    rs->ft_mem.realloc = nr_ft_realloc;
    if (!rs->ft_lib) {
        if (FT_New_Library(&rs->ft_mem, &rs->ft_lib) != 0) {
            HeapDestroy(rs->ft_heap);
            rs->ft_heap = NULL;
            return false;
        }
        FT_Add_Default_Modules(rs->ft_lib);
    }
    rs->ic = niro_inflate_ctx_create(rs->ft_heap);
    niro_font_cache_init_heap(&rs->font_cache, rs->ft_heap);
    niro_buf_init_heap(&rs->content_buf, rs->ft_heap);
    niro_buf_init_heap(&rs->tmp_buf, rs->ft_heap);
    niro_buf_init_heap(&rs->res_buf, rs->ft_heap);
    niro_buf_init_heap(&rs->str_buf, rs->ft_heap);
    for (int i = 0; i < NR_FACE_CACHE_SLOTS; i++) {
        niro_buf_init_heap(&rs->faces[i].font_bytes, rs->ft_heap);
    }
    return true;
}

NiroRenderState *niro_render_create(void) {
    NiroRenderState *rs = (NiroRenderState *)calloc(1, sizeof(NiroRenderState));
    return rs;
}

void niro_render_trim(NiroRenderState *rs) {
    if (!rs) return;
    if (rs->ft_lib) {
        for (int i = 0; i < NR_FACE_CACHE_SLOTS; i++) {
            if (rs->faces[i].face) { FT_Done_Face(rs->faces[i].face); rs->faces[i].face = NULL; }
        }
        FT_Done_Library(rs->ft_lib);
        rs->ft_lib = NULL;
    }
    rs->ic = NULL;
    if (rs->ft_heap) {
        HeapDestroy(rs->ft_heap);
        rs->ft_heap = NULL;
    }
    memset(rs->faces, 0, sizeof(rs->faces));
    memset(&rs->font_cache, 0, sizeof(rs->font_cache));
    memset(&rs->content_buf, 0, sizeof(rs->content_buf));
    memset(&rs->tmp_buf, 0, sizeof(rs->tmp_buf));
    memset(&rs->res_buf, 0, sizeof(rs->res_buf));
    memset(&rs->str_buf, 0, sizeof(rs->str_buf));
    rs->face_tick = 0;
}

void niro_render_clear_cache(NiroRenderState *rs) {
    niro_render_trim(rs);
}

void niro_render_destroy(NiroRenderState *rs) {
    if (!rs) return;
    niro_render_trim(rs);
    free(rs);
}

static FT_Face load_win_fallback_face(FT_Library lib, const NiroFontInfo *fi) {
    wchar_t win_dir[MAX_PATH];
    UINT n = GetWindowsDirectoryW(win_dir, MAX_PATH);
    if (n == 0 || n >= MAX_PATH - 32) return NULL;
    const wchar_t *fn = L"arial.ttf";
    if (fi && fi->is_mono) {
        fn = (fi->is_bold && fi->is_italic) ? L"courbi.ttf" : (fi->is_bold ? L"courbd.ttf" : (fi->is_italic ? L"couri.ttf" : L"cour.ttf"));
    } else if (fi && fi->is_serif) {
        fn = (fi->is_bold && fi->is_italic) ? L"timesbi.ttf" : (fi->is_bold ? L"timesbd.ttf" : (fi->is_italic ? L"timesi.ttf" : L"times.ttf"));
    } else if (fi) {
        fn = (fi->is_bold && fi->is_italic) ? L"arialbi.ttf" : (fi->is_bold ? L"arialbd.ttf" : (fi->is_italic ? L"ariali.ttf" : L"arial.ttf"));
    }
    wchar_t full_w[MAX_PATH];
    swprintf(full_w, MAX_PATH, L"%s\\Fonts\\%s", win_dir, fn);
    char *u8 = niro_wide_to_utf8(full_w);
    if (!u8) return NULL;
    FT_Face face = NULL;
    if (FT_New_Face(lib, u8, 0, &face) != 0) face = NULL;
    free(u8);
    return face;
}

static NrFaceSlot *get_ft_face(NiroRenderState *rs, const NiroCoreDoc *doc, const NiroFontInfo *fi) {
    if (!rs || !doc || !fi) return NULL;
    for (int i = 0; i < NR_FACE_CACHE_SLOTS; i++) {
        if (rs->faces[i].doc == doc && rs->faces[i].font_obj == fi->obj_num && rs->faces[i].face) {
            rs->faces[i].last_use = ++rs->face_tick;
            return &rs->faces[i];
        }
    }
    int victim = 0;
    uint32_t oldest = UINT32_MAX;
    for (int i = 0; i < NR_FACE_CACHE_SLOTS; i++) {
        if (!rs->faces[i].face) { victim = i; break; }
        if (rs->faces[i].last_use < oldest) { oldest = rs->faces[i].last_use; victim = i; }
    }
    NrFaceSlot *slot = &rs->faces[victim];
    if (slot->face) { FT_Done_Face(slot->face); slot->face = NULL; }
    niro_buf_reset(&slot->font_bytes);
    slot->doc = doc;
    slot->font_obj = fi->obj_num;
    slot->is_fallback = false;
    slot->is_type0 = fi->is_type0;
    slot->has_charmap_uni = false;

    if (fi->font_file_obj > 0) {
        NiroBuf fobj = {0};
        niro_buf_init_heap(&fobj, rs->ft_heap);
        NiroSpan body = {0}, dict = {0}, raw = {0};
        if (niro_core_get_obj(doc, fi->font_file_obj, &fobj, &body) &&
            niro_core_read_stream(doc, body, &dict, &raw, NULL) &&
            niro_core_decompress_stream_z(doc, dict, raw, &slot->font_bytes, rs->ic) &&
            slot->font_bytes.len > 16) {
            if (FT_New_Memory_Face(rs->ft_lib, slot->font_bytes.data, (FT_Long)slot->font_bytes.len, 0, &slot->face) != 0) {
                slot->face = NULL;
            }
        }
        niro_buf_free(&fobj);
    }
    if (!slot->face) {
        slot->face = load_win_fallback_face(rs->ft_lib, fi);
        slot->is_fallback = true;
    }
    if (!slot->face) {
        slot->font_obj = 0;
        slot->doc = NULL;
        return NULL;
    }
    if (FT_Select_Charmap(slot->face, FT_ENCODING_UNICODE) == 0) {
        slot->has_charmap_uni = true;
    }
    slot->last_use = ++rs->face_tick;
    return slot;
}

static FT_UInt resolve_glyph_index(NrFaceSlot *slot, const NiroFontInfo *fi, uint32_t code, uint32_t uni) {
    FT_Face face = slot->face;
    if (!face) return 0;
    /* 1. For embedded non-fallback Type1/CFF with /Differences, try glyph name first */
    if (!slot->is_fallback) {
        const char *dn = niro_font_get_diff_name(fi, code);
        if (dn && dn[0]) {
            FT_UInt g = FT_Get_Name_Index(face, dn);
            if (g != 0) return g;
        }
    }
    /* 2. Try Unicode charmap via ToUnicode / Encoding */
    if (slot->has_charmap_uni && uni > 0) {
        FT_UInt g = FT_Get_Char_Index(face, uni);
        if (g != 0) return g;
    }
    /* 3. For embedded Identity-H / Type0, CID often equals GID */
    if (!slot->is_fallback && fi->is_type0 && code > 0 && code < (uint32_t)face->num_glyphs) {
        return (FT_UInt)code;
    }
    /* 4. For embedded Adobe-Standard/WinAnsi font with Adobe/Custom charmap */
    if (!slot->is_fallback && code < 256) {
        if (FT_Select_Charmap(face, FT_ENCODING_ADOBE_CUSTOM) == 0 ||
            FT_Select_Charmap(face, FT_ENCODING_ADOBE_STANDARD) == 0 ||
            FT_Select_Charmap(face, FT_ENCODING_MS_SYMBOL) == 0) {
            FT_UInt g = FT_Get_Char_Index(face, code);
            if (slot->has_charmap_uni) FT_Select_Charmap(face, FT_ENCODING_UNICODE);
            if (g != 0) return g;
        }
        /* Direct ASCII fallback when glyph name matches */
        if (uni >= 32 && uni < 127) {
            char s[2] = { (char)uni, 0 };
            FT_UInt g = FT_Get_Name_Index(face, s);
            if (g != 0) return g;
        }
    }
    return 0;
}

/* --- Band pixel helpers (BGRA32) --- */

static inline void blend_px_bgra(uint8_t *bits, int bw, int bh, int x, int y, uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
    if (x < 0 || y < 0 || x >= bw || y >= bh || a == 0) return;
    uint8_t *p = bits + ((size_t)y * (size_t)bw + (size_t)x) * 4;
    if (a == 255) {
        p[0] = b; p[1] = g; p[2] = r; p[3] = 255;
        return;
    }
    uint32_t inv = 255u - (uint32_t)a;
    p[0] = (uint8_t)((p[0] * inv + b * a + 127u) / 255u);
    p[1] = (uint8_t)((p[1] * inv + g * a + 127u) / 255u);
    p[2] = (uint8_t)((p[2] * inv + r * a + 127u) / 255u);
    p[3] = 255;
}

static void fill_span_bgra(uint8_t *bits, int bw, int bh, int x0, int x1, int y, uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
    if (y < 0 || y >= bh) return;
    if (x0 < 0) x0 = 0;
    if (x1 > bw) x1 = bw;
    if (x0 >= x1) return;
    if (a == 255) {
        uint32_t c = 0xFF000000u | ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)b;
        uint32_t *row = (uint32_t *)(bits + (size_t)y * (size_t)bw * 4);
        for (int x = x0; x < x1; x++) row[x] = c;
    } else {
        for (int x = x0; x < x1; x++) blend_px_bgra(bits, bw, bh, x, y, r, g, b, a);
    }
}

typedef struct NrColor { uint8_t r, g, b; } NrColor;

static NrColor cmyk_to_rgb(double c, double m, double y, double k) {
    if (c < 0) c = 0; if (c > 1) c = 1;
    if (m < 0) m = 0; if (m > 1) m = 1;
    if (y < 0) y = 0; if (y > 1) y = 1;
    if (k < 0) k = 0; if (k > 1) k = 1;
    NrColor out;
    out.r = (uint8_t)lround(255.0 * (1.0 - c) * (1.0 - k));
    out.g = (uint8_t)lround(255.0 * (1.0 - m) * (1.0 - k));
    out.b = (uint8_t)lround(255.0 * (1.0 - y) * (1.0 - k));
    return out;
}

typedef struct NrResEntry { char name[32]; uint32_t obj_num; } NrResEntry;

typedef struct NrResMap {
    NrResEntry fonts[64]; int font_cnt;
    NrResEntry xobjs[64]; int xobj_cnt;
    NrResEntry gs[32];    int gs_cnt;
    NrResEntry shadings[32]; int shading_cnt;
    bool has_complex_res;
} NrResMap;

typedef struct NrGState {
    NrMat ctm;
    NrColor fill;
    NrColor stroke;
    uint8_t fill_alpha;
    uint8_t stroke_alpha;
    double line_width;
    double font_size;
    double char_space;
    double word_space;
    double horiz_scale;
    double leading;
    double rise;
    int render_mode;
    const NiroFontInfo *font;
    NrFaceSlot *ft_slot;
    int clip_x0, clip_y0, clip_x1, clip_y1;
} NrGState;

static bool apply_extgstate(const NiroCoreDoc *doc, uint32_t obj_num, HANDLE heap, NrGState *gs) {
    NiroBuf buf = {0}, tmp = {0};
    niro_buf_init_heap(&buf, heap);
    niro_buf_init_heap(&tmp, heap);
    NiroSpan d = {0}, v = {0}, rv = {0};
    bool safe = true;
    if (!niro_core_get_obj(doc, obj_num, &buf, &d)) {
        niro_buf_free(&tmp); niro_buf_free(&buf);
        return true;
    }
    double alpha = 1.0;
    if (niro_pdf_dict_get(d, "ca", &v) && niro_core_resolve_val(doc, v, &tmp, &rv) &&
        niro_pdf_parse_number(rv, &alpha, NULL)) {
        if (alpha < 0.0) alpha = 0.0; else if (alpha > 1.0) alpha = 1.0;
        gs->fill_alpha = (uint8_t)lround(alpha * 255.0);
    }
    if (niro_pdf_dict_get(d, "CA", &v) && niro_core_resolve_val(doc, v, &tmp, &rv) &&
        niro_pdf_parse_number(rv, &alpha, NULL)) {
        if (alpha < 0.0) alpha = 0.0; else if (alpha > 1.0) alpha = 1.0;
        gs->stroke_alpha = (uint8_t)lround(alpha * 255.0);
    }
    char nm[32] = {0};
    if (niro_pdf_dict_get(d, "BM", &v) && niro_pdf_parse_name(v, nm, sizeof(nm), NULL)) {
        if (strcmp(nm, "Normal") != 0 && strcmp(nm, "Compatible") != 0) safe = false;
    }
    if (niro_pdf_dict_get(d, "SMask", &v)) {
        v = niro_pdf_skip_ws(v);
        if (!(v.len >= 5 && niro_pdf_parse_name(v, nm, sizeof(nm), NULL) && strcmp(nm, "None") == 0)) {
            safe = false;
        }
    }
    niro_buf_free(&tmp);
    niro_buf_free(&buf);
    return safe;
}

static void parse_nr_subdict(const NiroCoreDoc *doc, NiroSpan res_dict, const char *key, NrResEntry *out, int *out_cnt, int max_cnt) {
    *out_cnt = 0;
    NiroBuf tmp = {0};
    NiroSpan v = {0}, sub = {0};
    if (!niro_pdf_dict_get(res_dict, key, &v) || !niro_core_resolve_val(doc, v, &tmp, &sub)) {
        niro_buf_free(&tmp);
        return;
    }
    NiroSpan p = niro_pdf_skip_ws(sub);
    if (p.len >= 4 && p.ptr[0] == '<' && p.ptr[1] == '<') {
        p.ptr += 2; p.len -= 2;
        while (p.len > 0 && *out_cnt < max_cnt) {
            p = niro_pdf_skip_ws(p);
            if (p.len >= 2 && p.ptr[0] == '>' && p.ptr[1] == '>') break;
            char k[32]; NiroSpan ak = p;
            if (!niro_pdf_parse_name(p, k, sizeof(k), &ak)) break;
            NiroSpan ve = niro_pdf_skip_value(ak);
            uint32_t o = 0, g = 0;
            if (niro_pdf_parse_ref((NiroSpan){ ak.ptr, (size_t)(ve.ptr - ak.ptr) }, &o, &g, NULL)) {
                strncpy_s(out[*out_cnt].name, 32, k, _TRUNCATE);
                out[*out_cnt].obj_num = o;
                (*out_cnt)++;
            }
            p = ve;
        }
    }
    niro_buf_free(&tmp);
}

static void parse_nr_res(const NiroCoreDoc *doc, NiroSpan res_dict, NrResMap *map) {
    memset(map, 0, sizeof(*map));
    if (!res_dict.ptr || res_dict.len < 4) return;
    NiroSpan tmp = {0};
    if (niro_pdf_dict_get(res_dict, "Pattern", &tmp) || niro_pdf_dict_get(res_dict, "Shading", &tmp)) {
        /* Note: only bail if actually invoked via sh/Pattern operator */
    }
    parse_nr_subdict(doc, res_dict, "Font", map->fonts, &map->font_cnt, 64);
    parse_nr_subdict(doc, res_dict, "XObject", map->xobjs, &map->xobj_cnt, 64);
    parse_nr_subdict(doc, res_dict, "ExtGState", map->gs, &map->gs_cnt, 32);
    parse_nr_subdict(doc, res_dict, "Shading", map->shadings, &map->shading_cnt, 32);
}

static uint32_t find_res(const NrResEntry *arr, int cnt, const char *name) {
    for (int i = 0; i < cnt; i++) if (strcmp(arr[i].name, name) == 0) return arr[i].obj_num;
    return 0;
}

typedef struct NrPt { float x, y; } NrPt;
typedef struct NrSubpath { int start, count; bool closed; } NrSubpath;

typedef struct NrCtx {
    NiroRenderState *rs;
    const NiroCoreDoc *doc;
    NiroPageInfo pinfo;
    NiroRectF crop;
    bool dry_run; /* true = compute ink bbox only */
    bool bail;

    uint8_t *bits;
    int buf_w, buf_h;
    int band_y0, band_y1;
    NrMat base_mat; /* PDF user space -> band-relative pixel coords */
    NrMat ink_mat;  /* PDF user space -> MuPDF top-down crop-relative coords */
    NiroRectF ink;
    bool has_ink;

    NrGState gs[NR_MAX_GS_STACK];
    int gs_top;
    NrMat tm, tlm;

    NrPt path_pts[NR_MAX_PATH_PTS];
    int path_cnt;
    double last_pdf_x, last_pdf_y;
    NrSubpath subpaths[NR_MAX_SUBPATHS];
    int sp_cnt;
    bool clip_pending;
    bool clip_evenodd;
} NrCtx;

static void expand_ink(NrCtx *ctx, double px0, double py0, double px1, double py1) {
    double ix0, iy0, ix1, iy1;
    if (ctx->dry_run) {
        ix0 = px0; iy0 = py0; ix1 = px1; iy1 = py1;
    } else {
        return;
    }
    if (ix0 > ix1) { double t = ix0; ix0 = ix1; ix1 = t; }
    if (iy0 > iy1) { double t = iy0; iy0 = iy1; iy1 = t; }
    if (!ctx->has_ink) {
        ctx->ink.x0 = (float)ix0; ctx->ink.y0 = (float)iy0;
        ctx->ink.x1 = (float)ix1; ctx->ink.y1 = (float)iy1;
        ctx->has_ink = true;
    } else {
        if (ix0 < ctx->ink.x0) ctx->ink.x0 = (float)ix0;
        if (iy0 < ctx->ink.y0) ctx->ink.y0 = (float)iy0;
        if (ix1 > ctx->ink.x1) ctx->ink.x1 = (float)ix1;
        if (iy1 > ctx->ink.y1) ctx->ink.y1 = (float)iy1;
    }
}

static void path_clear(NrCtx *ctx) {
    ctx->path_cnt = 0;
    ctx->sp_cnt = 0;
}

static void path_moveto(NrCtx *ctx, double x, double y) {
    if (ctx->sp_cnt >= NR_MAX_SUBPATHS || ctx->path_cnt >= NR_MAX_PATH_PTS) return;
    double ox, oy;
    nr_pt(ctx->gs[ctx->gs_top].ctm, x, y, &ox, &oy);
    ctx->subpaths[ctx->sp_cnt].start = ctx->path_cnt;
    ctx->subpaths[ctx->sp_cnt].count = 1;
    ctx->subpaths[ctx->sp_cnt].closed = false;
    ctx->path_pts[ctx->path_cnt++] = (NrPt){ (float)ox, (float)oy };
    ctx->last_pdf_x = x;
    ctx->last_pdf_y = y;
    ctx->sp_cnt++;
}

static void path_lineto_dev(NrCtx *ctx, double ox, double oy) {
    if (ctx->sp_cnt <= 0 || ctx->path_cnt >= NR_MAX_PATH_PTS) return;
    ctx->path_pts[ctx->path_cnt++] = (NrPt){ (float)ox, (float)oy };
    ctx->subpaths[ctx->sp_cnt - 1].count++;
}

static void path_lineto(NrCtx *ctx, double x, double y) {
    double ox, oy;
    nr_pt(ctx->gs[ctx->gs_top].ctm, x, y, &ox, &oy);
    path_lineto_dev(ctx, ox, oy);
    ctx->last_pdf_x = x;
    ctx->last_pdf_y = y;
}

static void path_curveto(NrCtx *ctx, double x1, double y1, double x2, double y2, double x3, double y3) {
    if (ctx->sp_cnt <= 0 || ctx->path_cnt <= 0) return;
    NrPt p0 = ctx->path_pts[ctx->path_cnt - 1];
    double ox1, oy1, ox2, oy2, ox3, oy3;
    nr_pt(ctx->gs[ctx->gs_top].ctm, x1, y1, &ox1, &oy1);
    nr_pt(ctx->gs[ctx->gs_top].ctm, x2, y2, &ox2, &oy2);
    nr_pt(ctx->gs[ctx->gs_top].ctm, x3, y3, &ox3, &oy3);
    const int steps = 8;
    for (int i = 1; i <= steps; i++) {
        double t = (double)i / steps, u = 1.0 - t;
        double bx = u*u*u*p0.x + 3*u*u*t*ox1 + 3*u*t*t*ox2 + t*t*t*ox3;
        double by = u*u*u*p0.y + 3*u*u*t*oy1 + 3*u*t*t*oy2 + t*t*t*oy3;
        path_lineto_dev(ctx, bx, by);
    }
    ctx->last_pdf_x = x3;
    ctx->last_pdf_y = y3;
}

static void path_close(NrCtx *ctx) {
    if (ctx->sp_cnt <= 0) return;
    ctx->subpaths[ctx->sp_cnt - 1].closed = true;
}

static void fill_current_path(NrCtx *ctx, bool even_odd) {
    if (ctx->sp_cnt <= 0) return;
    NrGState *gs = &ctx->gs[ctx->gs_top];

    float min_x = 1e9f, min_y = 1e9f, max_x = -1e9f, max_y = -1e9f;
    for (int i = 0; i < ctx->path_cnt; i++) {
        if (ctx->path_pts[i].x < min_x) min_x = ctx->path_pts[i].x;
        if (ctx->path_pts[i].y < min_y) min_y = ctx->path_pts[i].y;
        if (ctx->path_pts[i].x > max_x) max_x = ctx->path_pts[i].x;
        if (ctx->path_pts[i].y > max_y) max_y = ctx->path_pts[i].y;
    }
    if (ctx->dry_run) {
        /* Ignore full-page background fills when computing auto-crop ink bbox */
        double cw = ctx->crop.x1 - ctx->crop.x0;
        double ch = ctx->crop.y1 - ctx->crop.y0;
        if (!((max_x - min_x) >= cw * 0.92 && (max_y - min_y) >= ch * 0.92)) {
            expand_ink(ctx, min_x, min_y, max_x, max_y);
        }
        return;
    }

    int y0 = (int)floorf(min_y);
    int y1 = (int)ceilf(max_y);
    if (y0 < gs->clip_y0) y0 = gs->clip_y0;
    if (y1 > gs->clip_y1) y1 = gs->clip_y1;
    if (y0 >= y1) return;

    int x0 = (int)floorf(min_x);
    int x1 = (int)ceilf(max_x);
    if (x0 < gs->clip_x0) x0 = gs->clip_x0;
    if (x1 > gs->clip_x1) x1 = gs->clip_x1;
    if (x0 >= x1) return;

    /* 4x vertical supersampling in 256-pixel stack tiles (0 heap allocs) */
    float xs[256];
    int dirs[256];
    uint8_t cov[256];
    for (int y = y0; y < y1; y++) {
        for (int tx0 = x0; tx0 < x1; tx0 += 256) {
            int tx1 = tx0 + 256;
            if (tx1 > x1) tx1 = x1;
            int tw = tx1 - tx0;
            memset(cov, 0, (size_t)tw);
            bool any_hit = false;

            for (int sub = 0; sub < 4; sub++) {
                float sy = (float)y + ((float)sub + 0.5f) * 0.25f;
                int nx = 0;
                for (int si = 0; si < ctx->sp_cnt; si++) {
                    NrSubpath sp = ctx->subpaths[si];
                    if (sp.count < 2) continue;
                    int n = sp.count;
                    for (int k = 0; k < n; k++) {
                        NrPt a = ctx->path_pts[sp.start + k];
                        NrPt b = ctx->path_pts[sp.start + ((k + 1) % n)];
                        if ((a.y <= sy && b.y > sy) || (b.y <= sy && a.y > sy)) {
                            float t = (sy - a.y) / (b.y - a.y);
                            float ix = a.x + t * (b.x - a.x);
                            if (nx < 256) {
                                xs[nx] = ix;
                                dirs[nx] = (b.y > a.y) ? 1 : -1;
                                nx++;
                            }
                        }
                    }
                }
                for (int i = 1; i < nx; i++) {
                    float tx = xs[i]; int td = dirs[i]; int j = i - 1;
                    while (j >= 0 && xs[j] > tx) { xs[j + 1] = xs[j]; dirs[j + 1] = dirs[j]; j--; }
                    xs[j + 1] = tx; dirs[j + 1] = td;
                }
                if (even_odd) {
                    for (int i = 0; i + 1 < nx; i += 2) {
                        int lx = (int)floorf(xs[i] + 0.5f);
                        int rx = (int)floorf(xs[i + 1] + 0.5f);
                        if (lx < tx0) lx = tx0;
                        if (rx > tx1) rx = tx1;
                        if (lx < rx) any_hit = true;
                        for (int px = lx; px < rx; px++) cov[px - tx0]++;
                    }
                } else {
                    int wind = 0;
                    for (int i = 0; i + 1 < nx; i++) {
                        wind += dirs[i];
                        if (wind != 0) {
                            int lx = (int)floorf(xs[i] + 0.5f);
                            int rx = (int)floorf(xs[i + 1] + 0.5f);
                            if (lx < tx0) lx = tx0;
                            if (rx > tx1) rx = tx1;
                            if (lx < rx) any_hit = true;
                            for (int px = lx; px < rx; px++) cov[px - tx0]++;
                        }
                    }
                }
            }
            if (!any_hit) continue;
            uint32_t fa = (uint32_t)gs->fill_alpha;
            for (int i = 0; i < tw; i++) {
                uint8_t c = cov[i];
                if (c == 0) continue;
                uint8_t a = (c == 4) ? gs->fill_alpha : (uint8_t)(((uint32_t)c * fa + 2u) / 4u);
                blend_px_bgra(ctx->bits, ctx->buf_w, ctx->buf_h, tx0 + i, y, gs->fill.r, gs->fill.g, gs->fill.b, a);
            }
        }
    }
}

static void draw_thick_segment(NrCtx *ctx, float x0, float y0, float x1, float y1, float lw, NrColor col) {
    NrGState *gs = &ctx->gs[ctx->gs_top];
    float dx = x1 - x0, dy = y1 - y0;
    float len = sqrtf(dx * dx + dy * dy);
    if (len < 0.001f) return;
    float r = fmaxf(0.5f, lw * 0.5f);

    int bx0 = (int)floorf(fminf(x0, x1) - r - 1.0f);
    int by0 = (int)floorf(fminf(y0, y1) - r - 1.0f);
    int bx1 = (int)ceilf(fmaxf(x0, x1) + r + 1.0f);
    int by1 = (int)ceilf(fmaxf(y0, y1) + r + 1.0f);
    if (bx0 < gs->clip_x0) bx0 = gs->clip_x0;
    if (by0 < gs->clip_y0) by0 = gs->clip_y0;
    if (bx1 > gs->clip_x1) bx1 = gs->clip_x1;
    if (by1 > gs->clip_y1) by1 = gs->clip_y1;
    if (bx0 >= bx1 || by0 >= by1) return;

    float inv_len2 = 1.0f / (len * len);
    for (int y = by0; y < by1; y++) {
        float py = (float)y + 0.5f;
        for (int x = bx0; x < bx1; x++) {
            float px = (float)x + 0.5f;
            float t = ((px - x0) * dx + (py - y0) * dy) * inv_len2;
            if (t < 0.0f) t = 0.0f; else if (t > 1.0f) t = 1.0f;
            float cx = x0 + t * dx, cy = y0 + t * dy;
            float d = sqrtf((px - cx) * (px - cx) + (py - cy) * (py - cy));
            if (d <= r + 0.5f) {
                float cov = r + 0.5f - d;
                if (cov > 1.0f) cov = 1.0f;
                uint32_t ca = (uint32_t)lroundf(cov * 255.0f);
                uint8_t a = (uint8_t)((ca * (uint32_t)gs->stroke_alpha + 127u) / 255u);
                blend_px_bgra(ctx->bits, ctx->buf_w, ctx->buf_h, x, y, col.r, col.g, col.b, a);
            }
        }
    }
}

static void stroke_current_path(NrCtx *ctx) {
    NrGState *gs = &ctx->gs[ctx->gs_top];
    double sx = sqrt(gs->ctm.a * gs->ctm.a + gs->ctm.b * gs->ctm.b);
    float lw = (float)(gs->line_width * (sx > 0.01 ? sx : 1.0));
    if (lw < 0.6f) lw = 0.6f;

    for (int si = 0; si < ctx->sp_cnt; si++) {
        NrSubpath sp = ctx->subpaths[si];
        int segs = sp.closed ? sp.count : (sp.count - 1);
        for (int k = 0; k < segs; k++) {
            NrPt a = ctx->path_pts[sp.start + k];
            NrPt b = ctx->path_pts[sp.start + ((k + 1) % sp.count)];
            if (ctx->dry_run) expand_ink(ctx, a.x, a.y, b.x, b.y);
            else draw_thick_segment(ctx, a.x, a.y, b.x, b.y, lw, gs->stroke);
        }
    }
}

static void render_glyph_code(NrCtx *ctx, uint32_t code, bool is_space_code) {
    NrGState *gs = &ctx->gs[ctx->gs_top];
    float w1000 = 500.0f;
    uint32_t uni = niro_font_decode_code(gs->font, code, &w1000);
    double fsz = gs->font_size;
    double tx = ((double)w1000 * 0.001 * fsz + gs->char_space + (is_space_code ? gs->word_space : 0.0)) * gs->horiz_scale;

    NrMat trm = nr_mul((NrMat){ 1, 0, 0, 1, 0, gs->rise }, nr_mul(ctx->tm, gs->ctm));
    ctx->tm = nr_mul((NrMat){ 1, 0, 0, 1, tx, 0 }, ctx->tm);

    if (gs->render_mode == 3) return; /* invisible OCR text */

    if (ctx->dry_run) {
        if (!is_space_code && uni != 0x20) {
            double x0, y0, x1, y1;
            nr_pt(trm, 0.0, -fsz * 0.25, &x0, &y0);
            nr_pt(trm, (double)w1000 * 0.001 * fsz, fsz * 0.95, &x1, &y1);
            expand_ink(ctx, x0, y0, x1, y1);
        }
        return;
    }

    if (!gs->ft_slot || !gs->ft_slot->face) return;
    FT_Face face = gs->ft_slot->face;
    /* PDF spec §9.10.2: embedded simple fonts MUST resolve glyphs via /Encoding, not /ToUnicode */
    uint32_t render_uni = (!gs->ft_slot->is_fallback && gs->font && !gs->font->is_type0)
                          ? niro_font_decode_encoding(gs->font, code)
                          : uni;
    FT_UInt gidx = resolve_glyph_index(gs->ft_slot, gs->font, code, render_uni);
    if (gidx == 0 && render_uni != uni) {
        gidx = resolve_glyph_index(gs->ft_slot, gs->font, code, uni);
    }
    if (gidx == 0) return;

    /* Transform uses exact PDF text matrix * CTM (note: FreeType uses Y-up, screen is Y-down) */
    double sx = sqrt(trm.a * trm.a + trm.b * trm.b) * fsz * gs->horiz_scale;
    double sy = sqrt(trm.c * trm.c + trm.d * trm.d) * fsz;
    if (sx < 1.0 || sy < 1.0) return;
    /* Quick band cull using generous glyph height */
    double max_dim = (sx > sy ? sx : sy) * 1.6;
    if (trm.f + max_dim < (double)gs->clip_y0 || trm.f - max_dim > (double)gs->clip_y1) return;
    if (trm.e + max_dim < (double)gs->clip_x0 || trm.e - max_dim > (double)gs->clip_x1) return;

    /* Normalize scale into 26.6 char size and rotation/skew into FT_Matrix */
    double base_px = sx > sy ? sx : sy;
    if (base_px > 512.0) { ctx->bail = true; return; }
    if (FT_Set_Pixel_Sizes(face, 0, (FT_UInt)lround(base_px)) != 0) return;

    double inv_b = 1.0 / base_px;
    FT_Matrix fm;
    fm.xx = (FT_Fixed)lround((trm.a * fsz * gs->horiz_scale * inv_b) * 65536.0);
    fm.xy = (FT_Fixed)lround((trm.c * fsz * inv_b) * 65536.0);
    fm.yx = (FT_Fixed)lround((-trm.b * fsz * gs->horiz_scale * inv_b) * 65536.0);
    fm.yy = (FT_Fixed)lround((-trm.d * fsz * inv_b) * 65536.0);
    FT_Set_Transform(face, &fm, NULL);

    if (FT_Load_Glyph(face, gidx, FT_LOAD_RENDER | FT_LOAD_NO_BITMAP) != 0) return;
    FT_GlyphSlot slot = face->glyph;
    if (!slot || slot->bitmap.width == 0 || slot->bitmap.rows == 0) return;

    int gx0 = (int)lround(trm.e) + slot->bitmap_left;
    int gy0 = (int)lround(trm.f) - slot->bitmap_top;
    int gw = (int)slot->bitmap.width;
    int gh = (int)slot->bitmap.rows;
    int pitch = slot->bitmap.pitch;

    NrColor col = (gs->render_mode == 1) ? gs->stroke : gs->fill;
    uint32_t text_alpha = (gs->render_mode == 1) ? (uint32_t)gs->stroke_alpha : (uint32_t)gs->fill_alpha;
    for (int row = 0; row < gh; row++) {
        int dy = gy0 + row;
        if (dy < gs->clip_y0 || dy >= gs->clip_y1) continue;
        const uint8_t *src = slot->bitmap.buffer + (size_t)row * (size_t)(pitch > 0 ? pitch : -pitch);
        for (int col_i = 0; col_i < gw; col_i++) {
            int dx = gx0 + col_i;
            if (dx < gs->clip_x0 || dx >= gs->clip_x1) continue;
            uint8_t a = src[col_i];
            if (a > 0) {
                if (text_alpha < 255u) a = (uint8_t)(((uint32_t)a * text_alpha + 127u) / 255u);
                blend_px_bgra(ctx->bits, ctx->buf_w, ctx->buf_h, dx, dy, col.r, col.g, col.b, a);
            }
        }
    }
}

static void render_pdf_bytes(NrCtx *ctx, const uint8_t *bytes, size_t len) {
    NrGState *gs = &ctx->gs[ctx->gs_top];
    if (gs->font && gs->font->is_type0) {
        for (size_t i = 0; i + 1 < len && !ctx->bail; i += 2) {
            uint32_t cid = ((uint32_t)bytes[i] << 8) | bytes[i + 1];
            render_glyph_code(ctx, cid, cid == 0x0020);
        }
    } else {
        for (size_t i = 0; i < len && !ctx->bail; i++) {
            render_glyph_code(ctx, bytes[i], bytes[i] == 0x20);
        }
    }
}

/* --- JPEG decoding (libjpeg) & Flate image blitting --- */

#pragma warning(push)
#pragma warning(disable: 4324)
typedef struct NrJpegErr {
    struct jpeg_error_mgr pub;
    jmp_buf jb;
} NrJpegErr;
#pragma warning(pop)

static void nr_jpeg_err_exit(j_common_ptr cinfo) {
    NrJpegErr *e = (NrJpegErr *)cinfo->err;
    longjmp(e->jb, 1);
}

static uint8_t *decode_jpeg_buf(NiroSpan raw, bool gray_only, int64_t *out_w, int64_t *out_h, int *out_comp) {
    struct jpeg_decompress_struct cinfo;
    NrJpegErr jerr;
    uint8_t *out = NULL;
    cinfo.err = jpeg_std_error(&jerr.pub);
    jerr.pub.error_exit = nr_jpeg_err_exit;
    if (setjmp(jerr.jb)) {
        jpeg_destroy_decompress(&cinfo);
        free(out);
        return NULL;
    }
    jpeg_create_decompress(&cinfo);
    jpeg_mem_src(&cinfo, raw.ptr, (unsigned long)raw.len);
    jpeg_read_header(&cinfo, TRUE);
    cinfo.out_color_space = gray_only ? JCS_GRAYSCALE : JCS_RGB;
    jpeg_start_decompress(&cinfo);
    int64_t iw = (int64_t)cinfo.output_width;
    int64_t ih = (int64_t)cinfo.output_height;
    int comp = cinfo.output_components;
    if (iw <= 0 || ih <= 0 || iw > 8192 || ih > 8192 || comp <= 0 || comp > 4) {
        jpeg_destroy_decompress(&cinfo);
        return NULL;
    }
    out = (uint8_t *)malloc((size_t)iw * (size_t)ih * (size_t)comp);
    if (!out) { jpeg_destroy_decompress(&cinfo); return NULL; }
    while (cinfo.output_scanline < cinfo.output_height) {
        JSAMPROW row = out + (size_t)cinfo.output_scanline * (size_t)iw * (size_t)comp;
        jpeg_read_scanlines(&cinfo, &row, 1);
    }
    jpeg_finish_decompress(&cinfo);
    jpeg_destroy_decompress(&cinfo);
    *out_w = iw; *out_h = ih; *out_comp = comp;
    return out;
}

static bool draw_image_xobject(NrCtx *ctx, uint32_t xobj_num) {
    HANDLE heap = ctx->rs->ft_heap;
    NiroBuf ob = {0}, dec = {0}, sm_ob = {0}, sm_dec = {0};
    niro_buf_init_heap(&ob, heap);
    niro_buf_init_heap(&dec, heap);
    niro_buf_init_heap(&sm_ob, heap);
    niro_buf_init_heap(&sm_dec, heap);
    NiroSpan body = {0}, dict = {0}, raw = {0}, v = {0};
    uint8_t *jpeg_rgb = NULL;
    uint8_t *sm_jpeg = NULL;
    bool ok = false;

    if (!niro_core_get_obj(ctx->doc, xobj_num, &ob, &body) ||
        !niro_core_read_stream(ctx->doc, body, &dict, &raw, NULL)) {
        goto done;
    }

    int64_t iw = 0, ih = 0, bpc = 8;
    if (!niro_pdf_dict_get(dict, "Width", &v) || !niro_pdf_parse_int(v, &iw, NULL) || iw <= 0 || iw > 8192) goto done;
    if (!niro_pdf_dict_get(dict, "Height", &v) || !niro_pdf_parse_int(v, &ih, NULL) || ih <= 0 || ih > 8192) goto done;
    if (niro_pdf_dict_get(dict, "BitsPerComponent", &v)) niro_pdf_parse_int(v, &bpc, NULL);
    if (niro_pdf_dict_get(dict, "Mask", &v) || niro_pdf_dict_get(dict, "ImageMask", &v)) goto done;

    NrGState *gs = &ctx->gs[ctx->gs_top];
    if (ctx->dry_run) {
        double p0x, p0y, p1x, p1y, p2x, p2y, p3x, p3y;
        nr_pt(gs->ctm, 0, 0, &p0x, &p0y); nr_pt(gs->ctm, 1, 0, &p1x, &p1y);
        nr_pt(gs->ctm, 0, 1, &p2x, &p2y); nr_pt(gs->ctm, 1, 1, &p3x, &p3y);
        expand_ink(ctx, p0x, p0y, p1x, p1y);
        expand_ink(ctx, p2x, p2y, p3x, p3y);
        ok = true;
        goto done;
    }

    /* Optional 8-bit grayscale Image /SMask */
    const uint8_t *sm_buf = NULL;
    int64_t sm_w = 0, sm_h = 0;
    if (niro_pdf_dict_get(dict, "SMask", &v)) {
        v = niro_pdf_skip_ws(v);
        char sm_nm[32] = {0};
        if (!(v.len >= 5 && niro_pdf_parse_name(v, sm_nm, sizeof(sm_nm), NULL) && strcmp(sm_nm, "None") == 0)) {
            uint32_t sm_obj = 0, sm_gen = 0;
            if (!niro_pdf_parse_ref(v, &sm_obj, &sm_gen, NULL) || sm_obj == 0) goto done;
            NiroSpan sb = {0}, sd = {0}, sraw = {0}, sv = {0};
            if (!niro_core_get_obj(ctx->doc, sm_obj, &sm_ob, &sb) ||
                !niro_core_read_stream(ctx->doc, sb, &sd, &sraw, NULL)) goto done;
            int64_t sbpc = 8;
            if (!niro_pdf_dict_get(sd, "Width", &sv) || !niro_pdf_parse_int(sv, &sm_w, NULL) || sm_w <= 0 || sm_w > 8192) goto done;
            if (!niro_pdf_dict_get(sd, "Height", &sv) || !niro_pdf_parse_int(sv, &sm_h, NULL) || sm_h <= 0 || sm_h > 8192) goto done;
            if (niro_pdf_dict_get(sd, "BitsPerComponent", &sv)) niro_pdf_parse_int(sv, &sbpc, NULL);
            if (sbpc != 8) goto done;
            char scs[32] = "DeviceGray";
            if (niro_pdf_dict_get(sd, "ColorSpace", &sv)) niro_pdf_parse_name(sv, scs, sizeof(scs), NULL);
            if (strcmp(scs, "DeviceGray") != 0 && strcmp(scs, "G") != 0) goto done;
            char sfn[32] = {0};
            bool shf = niro_pdf_dict_get(sd, "Filter", &sv) && niro_pdf_parse_name(sv, sfn, sizeof(sfn), NULL);
            if (shf && (strcmp(sfn, "DCTDecode") == 0 || strcmp(sfn, "DCT") == 0)) {
                int scomp = 1;
                sm_jpeg = decode_jpeg_buf(sraw, true, &sm_w, &sm_h, &scomp);
                if (!sm_jpeg || scomp != 1) goto done;
                sm_buf = sm_jpeg;
            } else if (!shf || strcmp(sfn, "FlateDecode") == 0 || strcmp(sfn, "Fl") == 0) {
                if (!niro_core_decompress_stream_z(ctx->doc, sd, sraw, &sm_dec, ctx->rs->ic) ||
                    sm_dec.len < (size_t)sm_w * (size_t)sm_h) goto done;
                sm_buf = sm_dec.data;
            } else {
                goto done;
            }
        }
    }

    char fname[32] = {0};
    bool has_filter = niro_pdf_dict_get(dict, "Filter", &v) && niro_pdf_parse_name(v, fname, sizeof(fname), NULL);
    int comp = 3;
    const uint8_t *rgb = NULL;

    if (has_filter && (strcmp(fname, "DCTDecode") == 0 || strcmp(fname, "DCT") == 0)) {
        jpeg_rgb = decode_jpeg_buf(raw, false, &iw, &ih, &comp);
        if (!jpeg_rgb) goto done;
        rgb = jpeg_rgb;
    } else if (bpc == 8 && (!has_filter || strcmp(fname, "FlateDecode") == 0 || strcmp(fname, "Fl") == 0)) {
        char cs[32] = "DeviceRGB";
        if (niro_pdf_dict_get(dict, "ColorSpace", &v)) niro_pdf_parse_name(v, cs, sizeof(cs), NULL);
        if (strcmp(cs, "DeviceGray") == 0 || strcmp(cs, "G") == 0) comp = 1;
        else if (strcmp(cs, "DeviceRGB") == 0 || strcmp(cs, "RGB") == 0) comp = 3;
        else if (strcmp(cs, "DeviceCMYK") == 0 || strcmp(cs, "CMYK") == 0) comp = 4;
        else goto done;
        if (!niro_core_decompress_stream_z(ctx->doc, dict, raw, &dec, ctx->rs->ic) ||
            dec.len < (size_t)iw * (size_t)ih * (size_t)comp) goto done;
        rgb = dec.data;
    } else {
        goto done;
    }

    /* Blit image quad via inverse CTM inside current band clip */
    double det = gs->ctm.a * gs->ctm.d - gs->ctm.b * gs->ctm.c;
    if (fabs(det) > 1e-8) {
        double p0x, p0y, p1x, p1y, p2x, p2y, p3x, p3y;
        nr_pt(gs->ctm, 0, 0, &p0x, &p0y); nr_pt(gs->ctm, 1, 0, &p1x, &p1y);
        nr_pt(gs->ctm, 0, 1, &p2x, &p2y); nr_pt(gs->ctm, 1, 1, &p3x, &p3y);
        int x0 = (int)floor(fmin(fmin(p0x, p1x), fmin(p2x, p3x)));
        int x1 = (int)ceil (fmax(fmax(p0x, p1x), fmax(p2x, p3x)));
        int y0 = (int)floor(fmin(fmin(p0y, p1y), fmin(p2y, p3y)));
        int y1 = (int)ceil (fmax(fmax(p0y, p1y), fmax(p2y, p3y)));
        if (x0 < gs->clip_x0) x0 = gs->clip_x0;
        if (x1 > gs->clip_x1) x1 = gs->clip_x1;
        if (y0 < gs->clip_y0) y0 = gs->clip_y0;
        if (y1 > gs->clip_y1) y1 = gs->clip_y1;

        double inv_det = 1.0 / det;
        uint32_t fa = (uint32_t)gs->fill_alpha;
        for (int y = y0; y < y1; y++) {
            double py = (double)y + 0.5 - gs->ctm.f;
            for (int x = x0; x < x1; x++) {
                double px = (double)x + 0.5 - gs->ctm.e;
                double u = (px * gs->ctm.d - py * gs->ctm.c) * inv_det;
                double vv = (py * gs->ctm.a - px * gs->ctm.b) * inv_det;
                if (u < 0.0 || u >= 1.0 || vv < 0.0 || vv >= 1.0) continue;
                int sx = (int)(u * (double)iw);
                int sy = (int)((1.0 - vv) * (double)ih); /* PDF images are top-to-bottom in unit square */
                if (sx >= iw) sx = (int)iw - 1;
                if (sy >= ih) sy = (int)ih - 1;
                if (sy < 0) sy = 0;
                uint32_t a = fa;
                if (sm_buf) {
                    int msx = (int)(u * (double)sm_w);
                    int msy = (int)((1.0 - vv) * (double)sm_h);
                    if (msx >= sm_w) msx = (int)sm_w - 1;
                    if (msy >= sm_h) msy = (int)sm_h - 1;
                    if (msy < 0) msy = 0;
                    uint32_t ma = sm_buf[(size_t)msy * (size_t)sm_w + (size_t)msx];
                    a = (ma * fa + 127u) / 255u;
                    if (a == 0) continue;
                }
                const uint8_t *sp = rgb + ((size_t)sy * (size_t)iw + (size_t)sx) * (size_t)comp;
                uint8_t r, g, b;
                if (comp == 1) { r = g = b = sp[0]; }
                else if (comp == 4) {
                    NrColor c = cmyk_to_rgb(sp[0] / 255.0, sp[1] / 255.0, sp[2] / 255.0, sp[3] / 255.0);
                    r = c.r; g = c.g; b = c.b;
                } else { r = sp[0]; g = sp[1]; b = sp[2]; }
                blend_px_bgra(ctx->bits, ctx->buf_w, ctx->buf_h, x, y, r, g, b, (uint8_t)a);
            }
        }
    }
    ok = true;

done:
    free(sm_jpeg);
    free(jpeg_rgb);
    niro_buf_free(&sm_dec);
    niro_buf_free(&sm_ob);
    niro_buf_free(&dec);
    niro_buf_free(&ob);
    return ok;
}

/* --- Native Shading (Type 2 Axial & Type 3 Radial, FunctionType 2 & 3) --- */

static int parse_num_array(const NiroCoreDoc *doc, NiroSpan val, HANDLE heap, double *out, int max_n) {
    NiroBuf tmp = {0};
    niro_buf_init_heap(&tmp, heap);
    NiroSpan arr = {0};
    int cnt = 0;
    if (niro_core_resolve_val(doc, val, &tmp, &arr)) {
        NiroSpan ac = arr, el = {0};
        while (cnt < max_n && niro_pdf_array_next(&ac, &el) && niro_pdf_parse_number(el, &out[cnt], NULL)) {
            cnt++;
        }
    }
    niro_buf_free(&tmp);
    return cnt;
}

static bool eval_pdf_function(const NiroCoreDoc *doc, HANDLE heap, NiroSpan fn_val, double t, double *out, int max_out, int *out_n, int depth) {
    if (depth > 4) return false;
    NiroBuf tmp = {0};
    niro_buf_init_heap(&tmp, heap);
    NiroSpan d = {0};
    bool ok = false;
    if (!niro_core_resolve_val(doc, fn_val, &tmp, &d)) goto done;

    int64_t ftype = 0;
    NiroSpan v = {0};
    if (!niro_pdf_dict_get(d, "FunctionType", &v) || !niro_pdf_parse_int(v, &ftype, NULL)) goto done;

    double dom[2] = { 0.0, 1.0 };
    if (niro_pdf_dict_get(d, "Domain", &v)) {
        double dt[2];
        if (parse_num_array(doc, v, heap, dt, 2) == 2) { dom[0] = dt[0]; dom[1] = dt[1]; }
    }
    if (t < dom[0]) t = dom[0];
    if (t > dom[1]) t = dom[1];

    if (ftype == 2) {
        double c0[4] = { 0.0, 0.0, 0.0, 0.0 };
        double c1[4] = { 1.0, 1.0, 1.0, 1.0 };
        int n0 = 1, n1 = 1;
        if (niro_pdf_dict_get(d, "C0", &v)) {
            int k = parse_num_array(doc, v, heap, c0, 4);
            if (k > 0) n0 = k;
        }
        if (niro_pdf_dict_get(d, "C1", &v)) {
            int k = parse_num_array(doc, v, heap, c1, 4);
            if (k > 0) n1 = k;
        }
        int n = n0 > n1 ? n0 : n1;
        if (n > max_out) n = max_out;
        double exp_n = 1.0;
        if (niro_pdf_dict_get(d, "N", &v)) niro_pdf_parse_number(v, &exp_n, NULL);
        double span = dom[1] - dom[0];
        double u = (fabs(span) > 1e-12) ? (t - dom[0]) / span : 0.0;
        if (u < 0.0) u = 0.0; else if (u > 1.0) u = 1.0;
        double p = pow(u, exp_n);
        for (int i = 0; i < n; i++) {
            double r = c0[i] + p * (c1[i] - c0[i]);
            if (r < 0.0) r = 0.0; else if (r > 1.0) r = 1.0;
            out[i] = r;
        }
        *out_n = n;
        ok = true;
    } else if (ftype == 3) {
        NiroBuf fb = {0}, bb = {0}, eb = {0};
        niro_buf_init_heap(&fb, heap);
        niro_buf_init_heap(&bb, heap);
        niro_buf_init_heap(&eb, heap);
        NiroSpan farr = {0};
        NiroSpan fn_items[16];
        int fn_cnt = 0;
        if (niro_pdf_dict_get(d, "Functions", &v) && niro_core_resolve_val(doc, v, &fb, &farr)) {
            NiroSpan ac = farr, el = {0};
            while (fn_cnt < 16 && niro_pdf_array_next(&ac, &el)) fn_items[fn_cnt++] = el;
        }
        double bounds[16]; int b_cnt = 0;
        if (niro_pdf_dict_get(d, "Bounds", &v)) b_cnt = parse_num_array(doc, v, heap, bounds, 16);
        double encode[32]; int e_cnt = 0;
        if (niro_pdf_dict_get(d, "Encode", &v)) e_cnt = parse_num_array(doc, v, heap, encode, 32);
        if (fn_cnt > 0 && b_cnt == fn_cnt - 1 && e_cnt >= fn_cnt * 2) {
            int k = 0;
            while (k < b_cnt && t >= bounds[k]) k++;
            double lo = (k == 0) ? dom[0] : bounds[k - 1];
            double hi = (k == b_cnt) ? dom[1] : bounds[k];
            double e0 = encode[k * 2], e1 = encode[k * 2 + 1];
            double span = hi - lo;
            double sub_t = (fabs(span) > 1e-12) ? (e0 + ((t - lo) / span) * (e1 - e0)) : e0;
            ok = eval_pdf_function(doc, heap, fn_items[k], sub_t, out, max_out, out_n, depth + 1);
        }
        niro_buf_free(&eb); niro_buf_free(&bb); niro_buf_free(&fb);
    }

done:
    niro_buf_free(&tmp);
    return ok;
}

static bool draw_shading(NrCtx *ctx, uint32_t sh_obj) {
    HANDLE heap = ctx->rs->ft_heap;
    NiroBuf sb = {0}, tmp = {0};
    niro_buf_init_heap(&sb, heap);
    niro_buf_init_heap(&tmp, heap);
    NiroSpan d = {0}, v = {0}, rv = {0};
    bool ok = false;

    if (!niro_core_get_obj(ctx->doc, sh_obj, &sb, &d)) goto done;
    int64_t sh_type = 0;
    if (!niro_pdf_dict_get(d, "ShadingType", &v) || !niro_pdf_parse_int(v, &sh_type, NULL)) goto done;
    if (sh_type != 2 && sh_type != 3) goto done;

    char cs[32] = {0};
    if (!niro_pdf_dict_get(d, "ColorSpace", &v) || !niro_core_resolve_val(ctx->doc, v, &tmp, &rv) ||
        !niro_pdf_parse_name(rv, cs, sizeof(cs), NULL)) goto done;
    int comp = 0;
    if (strcmp(cs, "DeviceGray") == 0 || strcmp(cs, "G") == 0) comp = 1;
    else if (strcmp(cs, "DeviceRGB") == 0 || strcmp(cs, "RGB") == 0) comp = 3;
    else if (strcmp(cs, "DeviceCMYK") == 0 || strcmp(cs, "CMYK") == 0) comp = 4;
    else goto done;

    double coords[6] = {0};
    int need_coords = (sh_type == 2) ? 4 : 6;
    if (!niro_pdf_dict_get(d, "Coords", &v) || parse_num_array(ctx->doc, v, heap, coords, 6) < need_coords) goto done;

    double dom[2] = { 0.0, 1.0 };
    if (niro_pdf_dict_get(d, "Domain", &v)) {
        double dt[2];
        if (parse_num_array(ctx->doc, v, heap, dt, 2) == 2) { dom[0] = dt[0]; dom[1] = dt[1]; }
    }

    bool ext0 = false, ext1 = false;
    if (niro_pdf_dict_get(d, "Extend", &v)) {
        NiroBuf eb = {0}; niro_buf_init_heap(&eb, heap);
        NiroSpan ea = {0};
        if (niro_core_resolve_val(ctx->doc, v, &eb, &ea)) {
            NiroSpan ac = ea, el = {0};
            if (niro_pdf_array_next(&ac, &el)) {
                el = niro_pdf_skip_ws(el);
                ext0 = (el.len >= 4 && memcmp(el.ptr, "true", 4) == 0);
            }
            if (niro_pdf_array_next(&ac, &el)) {
                el = niro_pdf_skip_ws(el);
                ext1 = (el.len >= 4 && memcmp(el.ptr, "true", 4) == 0);
            }
        }
        niro_buf_free(&eb);
    }

    double bbox[4] = {0};
    bool has_bbox = false;
    if (niro_pdf_dict_get(d, "BBox", &v) && parse_num_array(ctx->doc, v, heap, bbox, 4) == 4) {
        has_bbox = true;
    }

    NrGState *gs = &ctx->gs[ctx->gs_top];
    if (ctx->dry_run) {
        if (has_bbox) {
            double p0x, p0y, p1x, p1y, p2x, p2y, p3x, p3y;
            nr_pt(gs->ctm, bbox[0], bbox[1], &p0x, &p0y);
            nr_pt(gs->ctm, bbox[2], bbox[1], &p1x, &p1y);
            nr_pt(gs->ctm, bbox[0], bbox[3], &p2x, &p2y);
            nr_pt(gs->ctm, bbox[2], bbox[3], &p3x, &p3y);
            expand_ink(ctx, p0x, p0y, p1x, p1y);
            expand_ink(ctx, p2x, p2y, p3x, p3y);
        }
        ok = true;
        goto done;
    }

    NiroSpan fn_val = {0};
    if (!niro_pdf_dict_get(d, "Function", &fn_val)) goto done;

    /* Pre-sample function into 256-entry RGB LUT on stack */
    NrColor lut[256];
    for (int i = 0; i < 256; i++) {
        double t = dom[0] + (dom[1] - dom[0]) * ((double)i / 255.0);
        double fv[4] = {0}; int fn = 0;
        if (!eval_pdf_function(ctx->doc, heap, fn_val, t, fv, 4, &fn, 0) || fn < comp) goto done;
        if (comp == 1) {
            uint8_t g = (uint8_t)lround(fv[0] * 255.0);
            lut[i] = (NrColor){ g, g, g };
        } else if (comp == 4) {
            lut[i] = cmyk_to_rgb(fv[0], fv[1], fv[2], fv[3]);
        } else {
            lut[i] = (NrColor){
                (uint8_t)lround(fv[0] * 255.0),
                (uint8_t)lround(fv[1] * 255.0),
                (uint8_t)lround(fv[2] * 255.0)
            };
        }
    }

    double det = gs->ctm.a * gs->ctm.d - gs->ctm.b * gs->ctm.c;
    if (fabs(det) <= 1e-8) goto done;
    double inv_det = 1.0 / det;

    int x0 = gs->clip_x0, y0 = gs->clip_y0, x1 = gs->clip_x1, y1 = gs->clip_y1;
    if (has_bbox) {
        double p0x, p0y, p1x, p1y, p2x, p2y, p3x, p3y;
        nr_pt(gs->ctm, bbox[0], bbox[1], &p0x, &p0y);
        nr_pt(gs->ctm, bbox[2], bbox[1], &p1x, &p1y);
        nr_pt(gs->ctm, bbox[0], bbox[3], &p2x, &p2y);
        nr_pt(gs->ctm, bbox[2], bbox[3], &p3x, &p3y);
        int bx0 = (int)floor(fmin(fmin(p0x, p1x), fmin(p2x, p3x)));
        int bx1 = (int)ceil (fmax(fmax(p0x, p1x), fmax(p2x, p3x)));
        int by0 = (int)floor(fmin(fmin(p0y, p1y), fmin(p2y, p3y)));
        int by1 = (int)ceil (fmax(fmax(p0y, p1y), fmax(p2y, p3y)));
        if (bx0 > x0) x0 = bx0;
        if (bx1 < x1) x1 = bx1;
        if (by0 > y0) y0 = by0;
        if (by1 < y1) y1 = by1;
    }

    double cx0 = coords[0], cy0 = coords[1];
    double sdx = (sh_type == 2) ? (coords[2] - coords[0]) : (coords[3] - coords[0]);
    double sdy = (sh_type == 2) ? (coords[3] - coords[1]) : (coords[4] - coords[1]);
    double len2 = sdx * sdx + sdy * sdy;
    if (sh_type == 2 && len2 < 1e-12) goto done;
    double r0 = (sh_type == 3) ? coords[2] : 0.0;
    double r1 = (sh_type == 3) ? coords[5] : 0.0;
    double dr = r1 - r0;
    double qa = len2 - dr * dr;

    uint8_t fa = gs->fill_alpha;
    for (int y = y0; y < y1; y++) {
        double dy_dev = (double)y + 0.5 - gs->ctm.f;
        for (int x = x0; x < x1; x++) {
            double dx_dev = (double)x + 0.5 - gs->ctm.e;
            double ux = (dx_dev * gs->ctm.d - dy_dev * gs->ctm.c) * inv_det;
            double uy = (dy_dev * gs->ctm.a - dx_dev * gs->ctm.b) * inv_det;
            double s = 0.0;
            bool valid = false;

            if (sh_type == 2) {
                s = ((ux - cx0) * sdx + (uy - cy0) * sdy) / len2;
                if (s < 0.0) { if (!ext0) continue; s = 0.0; }
                else if (s > 1.0) { if (!ext1) continue; s = 1.0; }
                valid = true;
            } else {
                double ox = ux - cx0, oy = uy - cy0;
                double qb = -(ox * sdx + oy * sdy + r0 * dr);
                double qc = ox * ox + oy * oy - r0 * r0;
                if (fabs(qa) < 1e-12) {
                    if (fabs(qb) > 1e-12) {
                        double cand = -qc / (2.0 * qb);
                        if (r0 + cand * dr >= 0.0) {
                            if (cand >= 0.0 && cand <= 1.0) { s = cand; valid = true; }
                            else if (cand < 0.0 && ext0) { s = 0.0; valid = true; }
                            else if (cand > 1.0 && ext1) { s = 1.0; valid = true; }
                        }
                    }
                } else {
                    double disc = qb * qb - qa * qc;
                    if (disc >= 0.0) {
                        double sq = sqrt(disc);
                        double t1 = (-qb + sq) / qa;
                        double t2 = (-qb - sq) / qa;
                        if (t1 < t2) { double tmp_t = t1; t1 = t2; t2 = tmp_t; }
                        double cands[2] = { t1, t2 };
                        for (int k = 0; k < 2; k++) {
                            double cand = cands[k];
                            if (r0 + cand * dr < 0.0) continue;
                            if (cand >= 0.0 && cand <= 1.0) { s = cand; valid = true; break; }
                            if (cand < 0.0 && ext0) { s = 0.0; valid = true; break; }
                            if (cand > 1.0 && ext1) { s = 1.0; valid = true; break; }
                        }
                    }
                }
            }
            if (!valid) continue;
            int idx = (int)lround(s * 255.0);
            if (idx < 0) idx = 0; else if (idx > 255) idx = 255;
            NrColor c = lut[idx];
            blend_px_bgra(ctx->bits, ctx->buf_w, ctx->buf_h, x, y, c.r, c.g, c.b, fa);
        }
    }
    ok = true;

done:
    niro_buf_free(&tmp);
    niro_buf_free(&sb);
    return ok;
}

typedef struct NrOpArg {
    uint8_t kind;
    double num;
    NiroSpan span;
} NrOpArg;

static void exec_stream(NrCtx *ctx, const uint8_t *data, size_t len, const NrResMap *res, int depth) {
    if (depth > 8 || !data || len == 0 || ctx->bail) return;
    NiroSpan s = { data, len };
    NrOpArg args[32];
    int argc = 0;

    while (s.len > 0 && !ctx->bail) {
        s = niro_pdf_skip_ws(s);
        if (s.len == 0) break;
        uint8_t c = s.ptr[0];

        if (c == '(') {
            NiroSpan r = s; niro_pdf_parse_string(s, NULL, &r);
            if (argc < 32) { args[argc].kind = 2; args[argc].span = (NiroSpan){ s.ptr, (size_t)(r.ptr - s.ptr) }; argc++; }
            s = r; continue;
        }
        if (c == '<') {
            if (s.len >= 2 && s.ptr[1] == '<') { s = niro_pdf_skip_value(s); continue; }
            NiroSpan r = s; niro_pdf_parse_hex_string(s, NULL, &r);
            if (argc < 32) { args[argc].kind = 3; args[argc].span = (NiroSpan){ s.ptr, (size_t)(r.ptr - s.ptr) }; argc++; }
            s = r; continue;
        }
        if (c == '[') {
            NiroSpan r = niro_pdf_skip_value(s);
            if (argc < 32) { args[argc].kind = 4; args[argc].span = (NiroSpan){ s.ptr, (size_t)(r.ptr - s.ptr) }; argc++; }
            s = r; continue;
        }
        if (c == '/') {
            NiroSpan r = s; niro_pdf_parse_name(s, NULL, 0, &r);
            if (argc < 32) { args[argc].kind = 1; args[argc].span = (NiroSpan){ s.ptr, (size_t)(r.ptr - s.ptr) }; argc++; }
            s = r; continue;
        }
        if ((c >= '0' && c <= '9') || c == '-' || c == '+' || c == '.') {
            double num = 0.0; NiroSpan r = s;
            if (niro_pdf_parse_number(s, &num, &r)) {
                if (argc < 32) { args[argc].kind = 0; args[argc].num = num; argc++; }
                s = r; continue;
            }
        }

        const uint8_t *os = s.ptr;
        while (s.len > 0 && !isspace((unsigned char)s.ptr[0]) &&
               s.ptr[0] != '/' && s.ptr[0] != '(' && s.ptr[0] != ')' &&
               s.ptr[0] != '<' && s.ptr[0] != '>' && s.ptr[0] != '[' &&
               s.ptr[0] != ']' && s.ptr[0] != '%') { s.ptr++; s.len--; }
        size_t olen = (size_t)(s.ptr - os);
        if (olen == 0) { s.ptr++; s.len--; continue; }

        NrGState *gs = &ctx->gs[ctx->gs_top];

        /* Bail out cleanly on unsupported inline images */
        if (olen == 2 && os[0] == 'B' && os[1] == 'I') {
            ctx->bail = true;
            break;
        }

        if (olen == 2 && os[0] == 's' && os[1] == 'h' && argc >= 1 && args[argc-1].kind == 1) {
            char shname[32] = {0};
            uint32_t shobj = 0;
            if (niro_pdf_parse_name(args[argc-1].span, shname, sizeof(shname), NULL)) {
                shobj = find_res(res->shadings, res->shading_cnt, shname);
            }
            if (shobj == 0 || !draw_shading(ctx, shobj)) { ctx->bail = true; break; }
        } else if (olen == 1 && os[0] == 'q') {
            if (ctx->gs_top < NR_MAX_GS_STACK - 1) { ctx->gs[ctx->gs_top + 1] = ctx->gs[ctx->gs_top]; ctx->gs_top++; }
        } else if (olen == 1 && os[0] == 'Q') {
            if (ctx->gs_top > 0) ctx->gs_top--;
        } else if (olen == 2 && os[0] == 'c' && os[1] == 'm' && argc >= 6) {
            NrMat m = { args[argc-6].num, args[argc-5].num, args[argc-4].num, args[argc-3].num, args[argc-2].num, args[argc-1].num };
            gs->ctm = nr_mul(m, gs->ctm);
        } else if (olen == 2 && os[0] == 'g' && os[1] == 's' && argc >= 1 && args[argc-1].kind == 1) {
            char gname[32] = {0};
            if (niro_pdf_parse_name(args[argc-1].span, gname, sizeof(gname), NULL)) {
                uint32_t gobj = find_res(res->gs, res->gs_cnt, gname);
                if (gobj > 0 && !apply_extgstate(ctx->doc, gobj, ctx->rs->ft_heap, gs)) { ctx->bail = true; break; }
            }
        } else if (olen == 1 && os[0] == 'w' && argc >= 1) {
            gs->line_width = args[argc-1].num;
        } else if (olen == 1 && os[0] == 'g' && argc >= 1) {
            uint8_t v = (uint8_t)lround(fmax(0.0, fmin(1.0, args[argc-1].num)) * 255.0);
            gs->fill = (NrColor){ v, v, v };
        } else if (olen == 1 && os[0] == 'G' && argc >= 1) {
            uint8_t v = (uint8_t)lround(fmax(0.0, fmin(1.0, args[argc-1].num)) * 255.0);
            gs->stroke = (NrColor){ v, v, v };
        } else if (olen == 2 && os[0] == 'r' && os[1] == 'g' && argc >= 3) {
            gs->fill.r = (uint8_t)lround(fmax(0.0, fmin(1.0, args[argc-3].num)) * 255.0);
            gs->fill.g = (uint8_t)lround(fmax(0.0, fmin(1.0, args[argc-2].num)) * 255.0);
            gs->fill.b = (uint8_t)lround(fmax(0.0, fmin(1.0, args[argc-1].num)) * 255.0);
        } else if (olen == 2 && os[0] == 'R' && os[1] == 'G' && argc >= 3) {
            gs->stroke.r = (uint8_t)lround(fmax(0.0, fmin(1.0, args[argc-3].num)) * 255.0);
            gs->stroke.g = (uint8_t)lround(fmax(0.0, fmin(1.0, args[argc-2].num)) * 255.0);
            gs->stroke.b = (uint8_t)lround(fmax(0.0, fmin(1.0, args[argc-1].num)) * 255.0);
        } else if (olen == 1 && os[0] == 'k' && argc >= 4) {
            gs->fill = cmyk_to_rgb(args[argc-4].num, args[argc-3].num, args[argc-2].num, args[argc-1].num);
        } else if (olen == 1 && os[0] == 'K' && argc >= 4) {
            gs->stroke = cmyk_to_rgb(args[argc-4].num, args[argc-3].num, args[argc-2].num, args[argc-1].num);
        } else if ((olen == 2 && os[0] == 's' && os[1] == 'c') || (olen == 3 && os[0] == 's' && os[1] == 'c' && os[2] == 'n')) {
            if (argc == 1 && args[0].kind == 0) {
                uint8_t v = (uint8_t)lround(fmax(0.0, fmin(1.0, args[0].num)) * 255.0);
                gs->fill = (NrColor){ v, v, v };
            } else if (argc >= 3 && args[argc-1].kind == 0) {
                if (argc >= 4) gs->fill = cmyk_to_rgb(args[argc-4].num, args[argc-3].num, args[argc-2].num, args[argc-1].num);
                else {
                    gs->fill.r = (uint8_t)lround(fmax(0.0, fmin(1.0, args[argc-3].num)) * 255.0);
                    gs->fill.g = (uint8_t)lround(fmax(0.0, fmin(1.0, args[argc-2].num)) * 255.0);
                    gs->fill.b = (uint8_t)lround(fmax(0.0, fmin(1.0, args[argc-1].num)) * 255.0);
                }
            } else if (argc > 0 && args[argc-1].kind == 1) { ctx->bail = true; break; }
        } else if (olen == 2 && os[0] == 'r' && os[1] == 'e' && argc >= 4) {
            double rx = args[argc-4].num, ry = args[argc-3].num, rw = args[argc-2].num, rh = args[argc-1].num;
            path_moveto(ctx, rx, ry);
            path_lineto(ctx, rx + rw, ry);
            path_lineto(ctx, rx + rw, ry + rh);
            path_lineto(ctx, rx, ry + rh);
            path_close(ctx);
        } else if (olen == 1 && os[0] == 'm' && argc >= 2) {
            path_moveto(ctx, args[argc-2].num, args[argc-1].num);
        } else if (olen == 1 && os[0] == 'l' && argc >= 2) {
            path_lineto(ctx, args[argc-2].num, args[argc-1].num);
        } else if (olen == 1 && os[0] == 'c' && argc >= 6) {
            path_curveto(ctx, args[argc-6].num, args[argc-5].num, args[argc-4].num, args[argc-3].num, args[argc-2].num, args[argc-1].num);
        } else if (olen == 1 && os[0] == 'v' && argc >= 4 && ctx->path_cnt > 0) {
            path_curveto(ctx, ctx->last_pdf_x, ctx->last_pdf_y,
                         args[argc-4].num, args[argc-3].num, args[argc-2].num, args[argc-1].num);
        } else if (olen == 1 && os[0] == 'y' && argc >= 4) {
            path_curveto(ctx, args[argc-4].num, args[argc-3].num, args[argc-2].num, args[argc-1].num, args[argc-2].num, args[argc-1].num);
        } else if (olen == 1 && os[0] == 'h') {
            path_close(ctx);
        } else if (olen == 1 && os[0] == 'W') {
            ctx->clip_pending = true; ctx->clip_evenodd = false;
        } else if (olen == 2 && os[0] == 'W' && os[1] == '*') {
            ctx->clip_pending = true; ctx->clip_evenodd = true;
        } else if (olen == 1 && (os[0] == 'f' || os[0] == 'F' || os[0] == 'S' || os[0] == 's' || os[0] == 'B' || os[0] == 'b' || os[0] == 'n')) {
            if (ctx->clip_pending && !ctx->dry_run && ctx->path_cnt >= 2) {
                float lx = 1e9f, ly = 1e9f, rx = -1e9f, ry = -1e9f;
                for (int i = 0; i < ctx->path_cnt; i++) {
                    if (ctx->path_pts[i].x < lx) lx = ctx->path_pts[i].x;
                    if (ctx->path_pts[i].y < ly) ly = ctx->path_pts[i].y;
                    if (ctx->path_pts[i].x > rx) rx = ctx->path_pts[i].x;
                    if (ctx->path_pts[i].y > ry) ry = ctx->path_pts[i].y;
                }
                if ((int)floorf(lx) > gs->clip_x0) gs->clip_x0 = (int)floorf(lx);
                if ((int)floorf(ly) > gs->clip_y0) gs->clip_y0 = (int)floorf(ly);
                if ((int)ceilf(rx) < gs->clip_x1)  gs->clip_x1 = (int)ceilf(rx);
                if ((int)ceilf(ry) < gs->clip_y1)  gs->clip_y1 = (int)ceilf(ry);
                ctx->clip_pending = false;
            }
            if (os[0] == 'f' || os[0] == 'F') fill_current_path(ctx, false);
            else if (os[0] == 'S') stroke_current_path(ctx);
            else if (os[0] == 's') { path_close(ctx); stroke_current_path(ctx); }
            else if (os[0] == 'B') { fill_current_path(ctx, false); stroke_current_path(ctx); }
            else if (os[0] == 'b') { path_close(ctx); fill_current_path(ctx, false); stroke_current_path(ctx); }
            path_clear(ctx);
        } else if (olen == 2 && os[0] == 'f' && os[1] == '*') {
            fill_current_path(ctx, true);
            path_clear(ctx);
        } else if (olen == 2 && os[0] == 'B' && os[1] == '*') {
            fill_current_path(ctx, true); stroke_current_path(ctx);
            path_clear(ctx);
        } else if (olen == 2 && os[0] == 'b' && os[1] == '*') {
            path_close(ctx); fill_current_path(ctx, true); stroke_current_path(ctx);
            path_clear(ctx);
        } else if (olen == 2 && os[0] == 'B' && os[1] == 'T') {
            ctx->tm = nr_id(); ctx->tlm = nr_id();
        } else if (olen == 2 && os[0] == 'E' && os[1] == 'T') {
            /* end text */
        } else if (olen == 2 && os[0] == 'T' && os[1] == 'f' && argc >= 2 && args[argc-2].kind == 1) {
            char fname[32] = {0};
            if (niro_pdf_parse_name(args[argc-2].span, fname, sizeof(fname), NULL)) {
                uint32_t fobj = find_res(res->fonts, res->font_cnt, fname);
                gs->font = fobj ? niro_font_cache_get_ex(&ctx->rs->font_cache, ctx->doc, fobj, !ctx->dry_run, ctx->rs->ic) : NULL;
                if (gs->font && gs->font->is_type3) { ctx->bail = true; break; }
                gs->ft_slot = (gs->font && !ctx->dry_run) ? get_ft_face(ctx->rs, ctx->doc, gs->font) : NULL;
            }
            gs->font_size = args[argc-1].num;
        } else if (olen == 2 && os[0] == 'T' && os[1] == 'm' && argc >= 6) {
            ctx->tm = (NrMat){ args[argc-6].num, args[argc-5].num, args[argc-4].num, args[argc-3].num, args[argc-2].num, args[argc-1].num };
            ctx->tlm = ctx->tm;
        } else if (olen == 2 && os[0] == 'T' && os[1] == 'd' && argc >= 2) {
            ctx->tlm = nr_mul((NrMat){ 1, 0, 0, 1, args[argc-2].num, args[argc-1].num }, ctx->tlm);
            ctx->tm = ctx->tlm;
        } else if (olen == 2 && os[0] == 'T' && os[1] == 'D' && argc >= 2) {
            gs->leading = -args[argc-1].num;
            ctx->tlm = nr_mul((NrMat){ 1, 0, 0, 1, args[argc-2].num, args[argc-1].num }, ctx->tlm);
            ctx->tm = ctx->tlm;
        } else if (olen == 2 && os[0] == 'T' && os[1] == '*') {
            ctx->tlm = nr_mul((NrMat){ 1, 0, 0, 1, 0, -gs->leading }, ctx->tlm);
            ctx->tm = ctx->tlm;
        } else if (olen == 2 && os[0] == 'T' && os[1] == 'L' && argc >= 1) {
            gs->leading = args[argc-1].num;
        } else if (olen == 2 && os[0] == 'T' && os[1] == 'c' && argc >= 1) {
            gs->char_space = args[argc-1].num;
        } else if (olen == 2 && os[0] == 'T' && os[1] == 'w' && argc >= 1) {
            gs->word_space = args[argc-1].num;
        } else if (olen == 2 && os[0] == 'T' && os[1] == 'z' && argc >= 1) {
            gs->horiz_scale = args[argc-1].num * 0.01;
        } else if (olen == 2 && os[0] == 'T' && os[1] == 's' && argc >= 1) {
            gs->rise = args[argc-1].num;
        } else if (olen == 2 && os[0] == 'T' && os[1] == 'r' && argc >= 1) {
            gs->render_mode = (int)lround(args[argc-1].num);
        } else if (olen == 2 && os[0] == 'T' && os[1] == 'j' && argc >= 1) {
            bool ok = false;
            if (args[argc-1].kind == 2) ok = niro_pdf_parse_string(args[argc-1].span, &ctx->rs->str_buf, NULL);
            else if (args[argc-1].kind == 3) ok = niro_pdf_parse_hex_string(args[argc-1].span, &ctx->rs->str_buf, NULL);
            if (ok) render_pdf_bytes(ctx, ctx->rs->str_buf.data, ctx->rs->str_buf.len);
        } else if (olen == 2 && os[0] == 'T' && os[1] == 'J' && argc >= 1 && args[argc-1].kind == 4) {
            NiroSpan ac = args[argc-1].span, elem = {0};
            while (!ctx->bail && niro_pdf_array_next(&ac, &elem)) {
                elem = niro_pdf_skip_ws(elem);
                if (elem.len == 0) continue;
                if (elem.ptr[0] == '(') {
                    if (niro_pdf_parse_string(elem, &ctx->rs->str_buf, NULL))
                        render_pdf_bytes(ctx, ctx->rs->str_buf.data, ctx->rs->str_buf.len);
                } else if (elem.ptr[0] == '<') {
                    if (niro_pdf_parse_hex_string(elem, &ctx->rs->str_buf, NULL))
                        render_pdf_bytes(ctx, ctx->rs->str_buf.data, ctx->rs->str_buf.len);
                } else {
                    double adj = 0.0;
                    if (niro_pdf_parse_number(elem, &adj, NULL)) {
                        double dx = (-adj * 0.001) * gs->font_size * gs->horiz_scale;
                        ctx->tm = nr_mul((NrMat){ 1, 0, 0, 1, dx, 0 }, ctx->tm);
                    }
                }
            }
        } else if (olen == 1 && os[0] == '\'' && argc >= 1) {
            ctx->tlm = nr_mul((NrMat){ 1, 0, 0, 1, 0, -gs->leading }, ctx->tlm);
            ctx->tm = ctx->tlm;
            bool ok = false;
            if (args[argc-1].kind == 2) ok = niro_pdf_parse_string(args[argc-1].span, &ctx->rs->str_buf, NULL);
            else if (args[argc-1].kind == 3) ok = niro_pdf_parse_hex_string(args[argc-1].span, &ctx->rs->str_buf, NULL);
            if (ok) render_pdf_bytes(ctx, ctx->rs->str_buf.data, ctx->rs->str_buf.len);
        } else if (olen == 1 && os[0] == '"' && argc >= 3) {
            gs->word_space = args[argc-3].num;
            gs->char_space = args[argc-2].num;
            ctx->tlm = nr_mul((NrMat){ 1, 0, 0, 1, 0, -gs->leading }, ctx->tlm);
            ctx->tm = ctx->tlm;
            bool ok = false;
            if (args[argc-1].kind == 2) ok = niro_pdf_parse_string(args[argc-1].span, &ctx->rs->str_buf, NULL);
            else if (args[argc-1].kind == 3) ok = niro_pdf_parse_hex_string(args[argc-1].span, &ctx->rs->str_buf, NULL);
            if (ok) render_pdf_bytes(ctx, ctx->rs->str_buf.data, ctx->rs->str_buf.len);
        } else if (olen == 2 && os[0] == 'D' && os[1] == 'o' && argc >= 1 && args[argc-1].kind == 1) {
            char xname[32] = {0};
            if (niro_pdf_parse_name(args[argc-1].span, xname, sizeof(xname), NULL)) {
                uint32_t xobj = find_res(res->xobjs, res->xobj_cnt, xname);
                if (xobj > 0) {
                    NiroBuf xb = {0}, xd = {0}, xrb = {0};
                    NiroSpan body = {0}, dict = {0}, raw = {0}, sub = {0};
                    char sname[32] = {0};
                    if (niro_core_get_obj(ctx->doc, xobj, &xb, &body) &&
                        niro_core_read_stream(ctx->doc, body, &dict, &raw, NULL) &&
                        niro_pdf_dict_get(dict, "Subtype", &sub) &&
                        niro_pdf_parse_name(sub, sname, sizeof(sname), NULL)) {
                        if (strcmp(sname, "Image") == 0) {
                            if (!draw_image_xobject(ctx, xobj)) ctx->bail = true;
                        } else if (strcmp(sname, "Form") == 0) {
                            if (niro_core_decompress_stream(ctx->doc, dict, raw, &xd)) {
                                if (ctx->gs_top < NR_MAX_GS_STACK - 1) {
                                    ctx->gs[ctx->gs_top + 1] = ctx->gs[ctx->gs_top];
                                    ctx->gs_top++;
                                }
                                NiroSpan mv = {0};
                                if (niro_pdf_dict_get(dict, "Matrix", &mv)) {
                                    NiroSpan mc = mv, el = {0};
                                    double m[6] = {1,0,0,1,0,0}; int k = 0;
                                    while (k < 6 && niro_pdf_array_next(&mc, &el) && niro_pdf_parse_number(el, &m[k], NULL)) k++;
                                    if (k == 6) {
                                        NrMat fm = { m[0], m[1], m[2], m[3], m[4], m[5] };
                                        ctx->gs[ctx->gs_top].ctm = nr_mul(fm, ctx->gs[ctx->gs_top].ctm);
                                    }
                                }
                                NrResMap f_res = *res;
                                NiroSpan rv = {0}, rd = {0};
                                if (niro_pdf_dict_get(dict, "Resources", &rv) && niro_core_resolve_val(ctx->doc, rv, &xrb, &rd)) {
                                    parse_nr_res(ctx->doc, rd, &f_res);
                                }
                                exec_stream(ctx, xd.data, xd.len, &f_res, depth + 1);
                                if (ctx->gs_top > 0) ctx->gs_top--;
                            } else {
                                ctx->bail = true;
                            }
                        }
                    }
                    niro_buf_free(&xb); niro_buf_free(&xd); niro_buf_free(&xrb);
                }
            }
        }
        argc = 0;
    }
}

/* --- Visible /Annots appearance stream (/AP /N) renderer (PDF 1.7 §12.5.5) --- */

static void render_page_annotations(NrCtx *ctx, const NrResMap *page_res) {
    if (!ctx || ctx->bail) return;
    HANDLE heap = ctx->rs->ft_heap;
    NiroBuf pb = {0}, ab = {0}, eb = {0}, apb = {0}, nb = {0}, xd = {0}, rb = {0};
    niro_buf_init_heap(&pb, heap);
    niro_buf_init_heap(&ab, heap);
    niro_buf_init_heap(&eb, heap);
    niro_buf_init_heap(&apb, heap);
    niro_buf_init_heap(&nb, heap);
    niro_buf_init_heap(&xd, heap);
    niro_buf_init_heap(&rb, heap);

    NiroSpan pbody = {0}, av = {0}, arr = {0};
    if (!niro_core_get_obj(ctx->doc, ctx->pinfo.obj_num, &pb, &pbody) ||
        !niro_pdf_dict_get(pbody, "Annots", &av) ||
        !niro_core_resolve_val(ctx->doc, av, &ab, &arr) ||
        arr.len == 0 || arr.ptr[0] != '[') {
        goto done;
    }

    NiroSpan ac = arr, elem = {0};
    while (!ctx->bail && niro_pdf_array_next(&ac, &elem)) {
        NiroSpan adict = {0}, fv = {0}, rv = {0}, apv = {0}, apd = {0}, nv = {0};
        if (!niro_core_resolve_val(ctx->doc, elem, &eb, &adict)) continue;
        /* Quickly skip /Link annotations without /AP */
        if (!niro_pdf_dict_get(adict, "AP", &apv)) continue;
        int64_t flags = 0;
        if (niro_pdf_dict_get(adict, "F", &fv) && niro_pdf_parse_int(fv, &flags, NULL)) {
            if (flags & (0x02 | 0x20)) continue; /* Hidden or NoView */
        }
        NiroRectF rect = {0};
        if (!niro_pdf_dict_get(adict, "Rect", &rv) || !niro_pdf_parse_rect(rv, &rect)) continue;
        double rx0 = rect.x0 < rect.x1 ? rect.x0 : rect.x1;
        double rx1 = rect.x0 < rect.x1 ? rect.x1 : rect.x0;
        double ry0 = rect.y0 < rect.y1 ? rect.y0 : rect.y1;
        double ry1 = rect.y0 < rect.y1 ? rect.y1 : rect.y0;
        double rw = rx1 - rx0, rh = ry1 - ry0;
        if (rw < 0.5 || rh < 0.5) continue;

        if (!niro_core_resolve_val(ctx->doc, apv, &apb, &apd)) continue;
        if (!niro_pdf_dict_get(apd, "N", &nv)) continue;

        NiroSpan nbody = {0};
        if (!niro_core_resolve_val(ctx->doc, nv, &nb, &nbody)) continue;
        NiroSpan sdict = {0}, sraw = {0};
        if (!niro_core_read_stream(ctx->doc, nbody, &sdict, &sraw, NULL)) {
            /* Sub-dictionary of appearance states keyed by /AS */
            NiroSpan asv = {0}, state_ref = {0};
            char as_name[64] = {0};
            if (!niro_pdf_dict_get(adict, "AS", &asv) ||
                !niro_pdf_parse_name(asv, as_name, sizeof(as_name), NULL) ||
                !niro_pdf_dict_get(nbody, as_name, &state_ref)) continue;
            NiroBuf sb2 = {0}; niro_buf_init_heap(&sb2, heap);
            NiroSpan sbody2 = {0};
            bool got_st = niro_core_resolve_val(ctx->doc, state_ref, &sb2, &sbody2) &&
                          niro_core_read_stream(ctx->doc, sbody2, &sdict, &sraw, NULL);
            if (!got_st) { niro_buf_free(&sb2); continue; }
            niro_buf_reset(&xd);
            if (!niro_core_decompress_stream_z(ctx->doc, sdict, sraw, &xd, ctx->rs->ic)) {
                niro_buf_free(&sb2); continue;
            }
            /* Execute state stream below using sb2 kept alive */
            double fm_arr[6] = {1, 0, 0, 1, 0, 0};
            NiroSpan mv = {0};
            if (niro_pdf_dict_get(sdict, "Matrix", &mv)) parse_num_array(ctx->doc, mv, heap, fm_arr, 6);
            NrMat fm = { fm_arr[0], fm_arr[1], fm_arr[2], fm_arr[3], fm_arr[4], fm_arr[5] };
            double bbox[4] = {0, 0, rw, rh};
            NiroSpan bbv = {0};
            if (niro_pdf_dict_get(sdict, "BBox", &bbv)) parse_num_array(ctx->doc, bbv, heap, bbox, 4);
            double tx0, ty0, tx1, ty1, tx2, ty2, tx3, ty3;
            nr_pt(fm, bbox[0], bbox[1], &tx0, &ty0); nr_pt(fm, bbox[2], bbox[1], &tx1, &ty1);
            nr_pt(fm, bbox[0], bbox[3], &tx2, &ty2); nr_pt(fm, bbox[2], bbox[3], &tx3, &ty3);
            double bx0 = fmin(fmin(tx0, tx1), fmin(tx2, tx3));
            double bx1 = fmax(fmax(tx0, tx1), fmax(tx2, tx3));
            double by0 = fmin(fmin(ty0, ty1), fmin(ty2, ty3));
            double by1 = fmax(fmax(ty0, ty1), fmax(ty2, ty3));
            double bw = bx1 - bx0, bh = by1 - by0;
            if (bw > 1e-4 && bh > 1e-4 && ctx->gs_top < NR_MAX_GS_STACK - 1) {
                double sx = rw / bw, sy = rh / bh;
                NrMat fit = { sx, 0, 0, sy, rx0 - bx0 * sx, ry0 - by0 * sy };
                ctx->gs[ctx->gs_top + 1] = ctx->gs[ctx->gs_top];
                ctx->gs_top++;
                ctx->gs[ctx->gs_top].ctm = nr_mul(nr_mul(fm, fit), ctx->gs[ctx->gs_top].ctm);
                NrResMap a_res = *page_res;
                NiroSpan rsv = {0}, rsd = {0};
                if (niro_pdf_dict_get(sdict, "Resources", &rsv) && niro_core_resolve_val(ctx->doc, rsv, &rb, &rsd)) {
                    parse_nr_res(ctx->doc, rsd, &a_res);
                }
                exec_stream(ctx, xd.data, xd.len, &a_res, 1);
                ctx->gs_top--;
            }
            niro_buf_free(&sb2);
            continue;
        }

        niro_buf_reset(&xd);
        if (!niro_core_decompress_stream_z(ctx->doc, sdict, sraw, &xd, ctx->rs->ic)) continue;

        double fm_arr[6] = {1, 0, 0, 1, 0, 0};
        NiroSpan mv = {0};
        if (niro_pdf_dict_get(sdict, "Matrix", &mv)) parse_num_array(ctx->doc, mv, heap, fm_arr, 6);
        NrMat fm = { fm_arr[0], fm_arr[1], fm_arr[2], fm_arr[3], fm_arr[4], fm_arr[5] };
        double bbox[4] = {0, 0, rw, rh};
        NiroSpan bbv = {0};
        if (niro_pdf_dict_get(sdict, "BBox", &bbv)) parse_num_array(ctx->doc, bbv, heap, bbox, 4);
        double tx0, ty0, tx1, ty1, tx2, ty2, tx3, ty3;
        nr_pt(fm, bbox[0], bbox[1], &tx0, &ty0); nr_pt(fm, bbox[2], bbox[1], &tx1, &ty1);
        nr_pt(fm, bbox[0], bbox[3], &tx2, &ty2); nr_pt(fm, bbox[2], bbox[3], &tx3, &ty3);
        double bx0 = fmin(fmin(tx0, tx1), fmin(tx2, tx3));
        double bx1 = fmax(fmax(tx0, tx1), fmax(tx2, tx3));
        double by0 = fmin(fmin(ty0, ty1), fmin(ty2, ty3));
        double by1 = fmax(fmax(ty0, ty1), fmax(ty2, ty3));
        double bw = bx1 - bx0, bh = by1 - by0;
        if (bw > 1e-4 && bh > 1e-4 && ctx->gs_top < NR_MAX_GS_STACK - 1) {
            double sx = rw / bw, sy = rh / bh;
            NrMat fit = { sx, 0, 0, sy, rx0 - bx0 * sx, ry0 - by0 * sy };
            ctx->gs[ctx->gs_top + 1] = ctx->gs[ctx->gs_top];
            ctx->gs_top++;
            ctx->gs[ctx->gs_top].ctm = nr_mul(nr_mul(fm, fit), ctx->gs[ctx->gs_top].ctm);
            NrResMap a_res = *page_res;
            NiroSpan rsv = {0}, rsd = {0};
            if (niro_pdf_dict_get(sdict, "Resources", &rsv) && niro_core_resolve_val(ctx->doc, rsv, &rb, &rsd)) {
                parse_nr_res(ctx->doc, rsd, &a_res);
            }
            exec_stream(ctx, xd.data, xd.len, &a_res, 1);
            ctx->gs_top--;
        }
    }

done:
    niro_buf_free(&rb); niro_buf_free(&xd); niro_buf_free(&nb);
    niro_buf_free(&apb); niro_buf_free(&eb); niro_buf_free(&ab); niro_buf_free(&pb);
}

static NrMat build_pdf_to_pixel_mat(NiroRectF crop, int rot_steps, double px_per_pt, double origin_x, double origin_y) {
    /* 1. PDF user space (Y-up) -> top-down crop-relative coords */
    NrMat m = { 1, 0, 0, -1, -crop.x0, crop.y1 };
    double w = crop.x1 - crop.x0;
    double h = crop.y1 - crop.y0;
    int nr = ((rot_steps % 4) + 4) % 4;
    if (nr == 1)      m = nr_mul(m, (NrMat){  0,  1, -1,  0, h, 0 });
    else if (nr == 2) m = nr_mul(m, (NrMat){ -1,  0,  0, -1, w, h });
    else if (nr == 3) m = nr_mul(m, (NrMat){  0, -1,  1,  0, 0, w });
    m = nr_mul(m, (NrMat){ px_per_pt, 0, 0, px_per_pt, origin_x, origin_y });
    return m;
}

NiroRenderStatus niro_render_page_to_bgra(
    NiroRenderState *rs,
    const NiroCoreDoc *doc,
    int32_t page_index,
    uint8_t *bits,
    int buf_w,
    int buf_h,
    int rot_steps,
    double px_per_pt,
    int origin_x,
    int origin_y,
    NiroRectF crop_override,
    bool use_crop_override,
    int band_y0,
    int band_y1)
{
    if (!rs || !doc || !bits || buf_w <= 0 || buf_h <= 0) return NIRO_RENDER_NEEDS_FALLBACK;
    if (!ensure_ft_ready(rs)) return NIRO_RENDER_NEEDS_FALLBACK;
    NiroPageInfo pi;
    if (!niro_core_get_page_info(doc, page_index, &pi)) return NIRO_RENDER_NEEDS_FALLBACK;

    bool unsupported = false;
    if (!niro_core_get_page_contents_z(doc, page_index, &rs->content_buf, &rs->tmp_buf, &unsupported, rs->ic) || unsupported) {
        return NIRO_RENDER_NEEDS_FALLBACK;
    }

    NiroSpan res_dict = {0};
    niro_core_get_page_resources(doc, page_index, &rs->res_buf, &res_dict);
    NrResMap res;
    parse_nr_res(doc, res_dict, &res);

    /* Apply page intrinsic rotation + viewer rotation */
    int total_rot = ((rot_steps + (pi.rotate / 90)) % 4 + 4) % 4;
    NiroRectF eff_crop = use_crop_override ? crop_override : pi.crop_box;

    NrCtx ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.rs = rs;
    ctx.doc = doc;
    ctx.pinfo = pi;
    ctx.crop = eff_crop;
    ctx.dry_run = false;
    ctx.bits = bits;
    ctx.buf_w = buf_w;
    ctx.buf_h = buf_h;
    ctx.band_y0 = band_y0 < 0 ? 0 : band_y0;
    ctx.band_y1 = band_y1 > buf_h ? buf_h : band_y1;
    ctx.base_mat = build_pdf_to_pixel_mat(eff_crop, total_rot, px_per_pt, (double)origin_x, (double)origin_y);
    ctx.gs[0].ctm = ctx.base_mat;
    ctx.gs[0].fill_alpha = 255;
    ctx.gs[0].stroke_alpha = 255;
    ctx.gs[0].line_width = 1.0;
    ctx.gs[0].horiz_scale = 1.0;
    ctx.gs[0].clip_x0 = 0;
    ctx.gs[0].clip_y0 = ctx.band_y0;
    ctx.gs[0].clip_x1 = buf_w;
    ctx.gs[0].clip_y1 = ctx.band_y1;
    ctx.tm = nr_id();
    ctx.tlm = nr_id();

    /* Clear page area to white inside this band */
    double pw = (total_rot == 1 || total_rot == 3) ? (eff_crop.y1 - eff_crop.y0) : (eff_crop.x1 - eff_crop.x0);
    double ph = (total_rot == 1 || total_rot == 3) ? (eff_crop.x1 - eff_crop.x0) : (eff_crop.y1 - eff_crop.y0);
    int px1 = origin_x + (int)ceil(pw * px_per_pt);
    int py1 = origin_y + (int)ceil(ph * px_per_pt);
    int cy0 = origin_y > ctx.band_y0 ? origin_y : ctx.band_y0;
    int cy1 = py1 < ctx.band_y1 ? py1 : ctx.band_y1;
    for (int y = cy0; y < cy1; y++) {
        fill_span_bgra(bits, buf_w, buf_h, origin_x, px1, y, 255, 255, 255, 255);
    }

    if (rs->content_buf.len > 0) {
        exec_stream(&ctx, rs->content_buf.data, rs->content_buf.len, &res, 0);
    }
    if (!ctx.bail) render_page_annotations(&ctx, &res);
    return ctx.bail ? NIRO_RENDER_NEEDS_FALLBACK : NIRO_RENDER_OK;
}

NiroRenderStatus niro_render_compute_ink_bbox(
    NiroRenderState *rs,
    const NiroCoreDoc *doc,
    int32_t page_index,
    NiroRectF *out_ink)
{
    if (!rs || !doc || !out_ink) return NIRO_RENDER_NEEDS_FALLBACK;
    if (!ensure_ft_ready(rs)) return NIRO_RENDER_NEEDS_FALLBACK;
    NiroPageInfo pi;
    if (!niro_core_get_page_info(doc, page_index, &pi)) return NIRO_RENDER_NEEDS_FALLBACK;

    bool unsupported = false;
    if (!niro_core_get_page_contents_z(doc, page_index, &rs->content_buf, &rs->tmp_buf, &unsupported, rs->ic) || unsupported) {
        return NIRO_RENDER_NEEDS_FALLBACK;
    }
    NiroSpan res_dict = {0};
    niro_core_get_page_resources(doc, page_index, &rs->res_buf, &res_dict);
    NrResMap res;
    parse_nr_res(doc, res_dict, &res);

    NrCtx ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.rs = rs;
    ctx.doc = doc;
    ctx.pinfo = pi;
    ctx.crop = pi.crop_box;
    ctx.dry_run = true;
    /* Work directly in top-down crop-relative PDF points */
    ctx.gs[0].ctm = (NrMat){ 1, 0, 0, -1, -pi.crop_box.x0, pi.crop_box.y1 };
    ctx.gs[0].fill_alpha = 255;
    ctx.gs[0].stroke_alpha = 255;
    ctx.gs[0].line_width = 1.0;
    ctx.gs[0].horiz_scale = 1.0;
    ctx.tm = nr_id();
    ctx.tlm = nr_id();

    if (rs->content_buf.len > 0) {
        exec_stream(&ctx, rs->content_buf.data, rs->content_buf.len, &res, 0);
    }
    if (!ctx.bail) render_page_annotations(&ctx, &res);
    if (ctx.bail || !ctx.has_ink) return NIRO_RENDER_NEEDS_FALLBACK;
    *out_ink = ctx.ink;
    return NIRO_RENDER_OK;
}
