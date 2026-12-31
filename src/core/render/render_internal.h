#ifndef NIRO_RENDER_INTERNAL_H
#define NIRO_RENDER_INTERNAL_H

#include "niro_render.h"
#include "pdf_cs_lexer.h"
#include <ctype.h>
#include <ft2build.h>
#include FT_FREETYPE_H
#include FT_GLYPH_H
#include FT_MODULE_H
#include <freetype/ftsystem.h>

#define NR_FACE_CACHE_SLOTS 6
#define NR_MAX_PATH_PTS_CAP 262144
#define NR_MAX_SUBPATHS_CAP 32768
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
    NiroBuf font_bytes;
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

    NiroBuf content_buf;
    NiroBuf tmp_buf;
    NiroBuf res_buf;
    NiroBuf str_buf;
};

typedef struct NrColor { uint8_t r, g, b; } NrColor;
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
    uint8_t line_cap;    /* 0=butt, 1=round, 2=square */
    uint8_t line_join;   /* 0=miter, 1=round, 2=bevel */
    float miter_limit;
    float dash_arr[8];
    uint8_t dash_cnt;
    float dash_phase;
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
    uint8_t *clip_mask;  /* lazy 1-byte/px alpha mask inside [clip_mask_x0..x1, y0..y1] */
    int clip_mask_x0, clip_mask_y0, clip_mask_w, clip_mask_h;
    bool owns_clip_mask;
} NrGState;

typedef struct NrPt { float x, y; } NrPt;
typedef struct NrSubpath { int start, count; bool closed; } NrSubpath;

typedef struct NrCtx {
    NiroRenderState *rs;
    const NiroCoreDoc *doc;
    NiroPageInfo pinfo;
    NiroRectF crop;
    bool dry_run;
    bool bail;

    uint8_t *bits;
    int buf_w, buf_h;
    int band_y0, band_y1;
    NrMat base_mat;
    NrMat ink_mat;
    NiroRectF ink;
    bool has_ink;

    NrGState gs[NR_MAX_GS_STACK];
    int gs_top;
    NrMat tm, tlm;

    NrPt *path_pts;
    int path_cnt;
    int path_cap;
    double last_pdf_x, last_pdf_y;
    NrSubpath *subpaths;
    int sp_cnt;
    int sp_cap;
    bool clip_pending;
    bool clip_evenodd;
} NrCtx;

static inline void nr_blend_px_bgra(uint8_t *bits, int bw, int bh, int x, int y, uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
    if (x < 0 || y < 0 || x >= bw || y >= bh || a == 0) return;
    uint8_t *p = bits + ((size_t)y * (size_t)bw + (size_t)x) * 4;
    if (a == 255) { p[0] = b; p[1] = g; p[2] = r; p[3] = 255; return; }
    uint32_t inv = 255u - (uint32_t)a;
    p[0] = (uint8_t)((p[0] * inv + b * a + 127u) / 255u);
    p[1] = (uint8_t)((p[1] * inv + g * a + 127u) / 255u);
    p[2] = (uint8_t)((p[2] * inv + r * a + 127u) / 255u);
    p[3] = 255;
}

static inline void nr_blend_px_clipped(const NrCtx *ctx, int x, int y, uint8_t r, uint8_t g, uint8_t b, uint8_t a, uint8_t tag_alpha) {
    const NrGState *gs = &ctx->gs[ctx->gs_top];
    if (x < gs->clip_x0 || y < gs->clip_y0 || x >= gs->clip_x1 || y >= gs->clip_y1 || a == 0) return;
    if (gs->clip_mask != NULL) {
        int mx = x - gs->clip_mask_x0, my = y - gs->clip_mask_y0;
        if (mx < 0 || my < 0 || mx >= gs->clip_mask_w || my >= gs->clip_mask_h) return;
        uint8_t ma = gs->clip_mask[(size_t)my * (size_t)gs->clip_mask_w + (size_t)mx];
        if (ma == 0) return;
        if (ma < 255) a = (uint8_t)(((uint32_t)a * (uint32_t)ma + 127u) / 255u);
        if (a == 0) return;
    }
    uint8_t *p = ctx->bits + ((size_t)y * (size_t)ctx->buf_w + (size_t)x) * 4;
    if (a == 255) { p[0] = b; p[1] = g; p[2] = r; p[3] = tag_alpha; return; }
    uint32_t inv = 255u - (uint32_t)a;
    p[0] = (uint8_t)((p[0] * inv + b * a + 127u) / 255u);
    p[1] = (uint8_t)((p[1] * inv + g * a + 127u) / 255u);
    p[2] = (uint8_t)((p[2] * inv + r * a + 127u) / 255u);
    p[3] = tag_alpha;
}

bool nr_ensure_ft_ready(NiroRenderState *rs);
NrFaceSlot *nr_get_ft_face(NiroRenderState *rs, const NiroCoreDoc *doc, const NiroFontInfo *fi);
FT_UInt nr_resolve_glyph_index(NrFaceSlot *slot, const NiroFontInfo *fi, uint32_t code, uint32_t uni);

void nr_fill_span_bgra(uint8_t *bits, int bw, int bh, int x0, int x1, int y, uint8_t r, uint8_t g, uint8_t b, uint8_t a);
NrColor nr_cmyk_to_rgb(double c, double m, double y, double k);
bool nr_apply_extgstate(const NiroCoreDoc *doc, uint32_t obj_num, HANDLE heap, NrGState *gs);
void nr_parse_res(const NiroCoreDoc *doc, NiroSpan res_dict, NrResMap *map);
void nr_merge_res(const NiroCoreDoc *doc, NiroSpan res_dict, NrResMap *map);
uint32_t nr_find_res(const NrResEntry *arr, int cnt, const char *name);
void nr_expand_ink(NrCtx *ctx, double px0, double py0, double px1, double py1);
void nr_path_clear(NrCtx *ctx);
void nr_path_free(NrCtx *ctx);
void nr_path_moveto(NrCtx *ctx, double x, double y);
void nr_path_lineto(NrCtx *ctx, double x, double y);
void nr_path_curveto(NrCtx *ctx, double x1, double y1, double x2, double y2, double x3, double y3);
void nr_path_close(NrCtx *ctx);
void nr_apply_clip_path(NrCtx *ctx, bool even_odd);
void nr_free_gs_clip(NrCtx *ctx, NrGState *gs);
void nr_fill_current_path(NrCtx *ctx, bool even_odd);
void nr_stroke_current_path(NrCtx *ctx);
void nr_render_pdf_bytes(NrCtx *ctx, const uint8_t *bytes, size_t len);

bool nr_draw_image_xobject(NrCtx *ctx, uint32_t xobj_num);
bool nr_draw_inline_image(NrCtx *ctx, NiroSpan dict, NiroSpan raw);

int nr_parse_num_array(const NiroCoreDoc *doc, NiroSpan val, HANDLE heap, double *out, int max_n);
bool nr_draw_shading(NrCtx *ctx, uint32_t sh_obj);

#endif /* NIRO_RENDER_INTERNAL_H */