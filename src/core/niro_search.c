#include "niro_search.h"
#include <ctype.h>

/* 2D affine matrix: [a b c d e f] matching PDF spec (row vector [x y 1] * M) */
typedef struct PdfMat {
    double a, b, c, d, e, f;
} PdfMat;

static inline PdfMat mat_id(void) { return (PdfMat){ 1, 0, 0, 1, 0, 0 }; }

static inline PdfMat mat_mul(PdfMat m1, PdfMat m2) {
    PdfMat r;
    r.a = m1.a * m2.a + m1.b * m2.c;
    r.b = m1.a * m2.b + m1.b * m2.d;
    r.c = m1.c * m2.a + m1.d * m2.c;
    r.d = m1.c * m2.b + m1.d * m2.d;
    r.e = m1.e * m2.a + m1.f * m2.c + m2.e;
    r.f = m1.e * m2.b + m1.f * m2.d + m2.f;
    return r;
}

static inline void mat_pt(PdfMat m, double x, double y, double *ox, double *oy) {
    *ox = x * m.a + y * m.c + m.e;
    *oy = x * m.b + y * m.d + m.f;
}

typedef struct ResFontSlot {
    char name[32];
    uint32_t obj_num;
} ResFontSlot;

typedef struct ResXObjSlot {
    char name[32];
    uint32_t obj_num;
} ResXObjSlot;

typedef struct PageResMap {
    ResFontSlot fonts[64];
    int font_count;
    ResXObjSlot xobjs[64];
    int xobj_count;
} PageResMap;

typedef struct TextGState {
    PdfMat ctm;
    double font_size;
    double char_space;
    double word_space;
    double horiz_scale; /* fraction, default 1.0 */
    double leading;
    double rise;
    const NiroFontInfo *font;
} TextGState;

typedef struct ExtractCtx {
    const NiroCoreDoc *doc;
    NiroPageInfo pinfo;
    bool match_case;
    bool collapse_ws;
    bool last_space;
    bool in_text;
    NiroSearchScratch *scratch;
    NiroCharVec *out;

    TextGState gs_stack[32];
    int gs_top;
    PdfMat tm;
    PdfMat tlm;
    double prev_x;
    double prev_y;
    double prev_end_px;
    double prev_end_py;
    double prev_eff_h;
    bool has_prev;
    bool pending_dehyphen;
    double prev_h;
} ExtractCtx;

static void parse_page_res_map(const NiroCoreDoc *doc, NiroSpan res_dict, PageResMap *map) {
    memset(map, 0, sizeof(*map));
    if (!res_dict.ptr || res_dict.len < 4) return;
    NiroBuf tmp = {0};
    NiroSpan fval = {0}, fdict = {0};
    if (niro_pdf_dict_get(res_dict, "Font", &fval) && niro_core_resolve_val(doc, fval, &tmp, &fdict)) {
        NiroSpan p = niro_pdf_skip_ws(fdict);
        if (p.len >= 4 && p.ptr[0] == '<' && p.ptr[1] == '<') {
            p.ptr += 2; p.len -= 2;
            while (p.len > 0 && map->font_count < 64) {
                p = niro_pdf_skip_ws(p);
                if (p.len >= 2 && p.ptr[0] == '>' && p.ptr[1] == '>') break;
                char k[32];
                NiroSpan ak = p;
                if (!niro_pdf_parse_name(p, k, sizeof(k), &ak)) break;
                NiroSpan ve = niro_pdf_skip_value(ak);
                uint32_t o = 0, g = 0;
                if (niro_pdf_parse_ref((NiroSpan){ ak.ptr, (size_t)(ve.ptr - ak.ptr) }, &o, &g, NULL)) {
                    strncpy_s(map->fonts[map->font_count].name, 32, k, _TRUNCATE);
                    map->fonts[map->font_count].obj_num = o;
                    map->font_count++;
                }
                p = ve;
            }
        }
    }
    NiroSpan xval = {0}, xdict = {0};
    if (niro_pdf_dict_get(res_dict, "XObject", &xval) && niro_core_resolve_val(doc, xval, &tmp, &xdict)) {
        NiroSpan p = niro_pdf_skip_ws(xdict);
        if (p.len >= 4 && p.ptr[0] == '<' && p.ptr[1] == '<') {
            p.ptr += 2; p.len -= 2;
            while (p.len > 0 && map->xobj_count < 64) {
                p = niro_pdf_skip_ws(p);
                if (p.len >= 2 && p.ptr[0] == '>' && p.ptr[1] == '>') break;
                char k[32];
                NiroSpan ak = p;
                if (!niro_pdf_parse_name(p, k, sizeof(k), &ak)) break;
                NiroSpan ve = niro_pdf_skip_value(ak);
                uint32_t o = 0, g = 0;
                if (niro_pdf_parse_ref((NiroSpan){ ak.ptr, (size_t)(ve.ptr - ak.ptr) }, &o, &g, NULL)) {
                    strncpy_s(map->xobjs[map->xobj_count].name, 32, k, _TRUNCATE);
                    map->xobjs[map->xobj_count].obj_num = o;
                    map->xobj_count++;
                }
                p = ve;
            }
        }
    }
    niro_buf_free(&tmp);
}

static uint32_t lookup_font_obj(const PageResMap *map, const char *name) {
    for (int i = 0; i < map->font_count; i++) {
        if (strcmp(map->fonts[i].name, name) == 0) return map->fonts[i].obj_num;
    }
    return 0;
}

static uint32_t lookup_xobj_obj(const PageResMap *map, const char *name) {
    for (int i = 0; i < map->xobj_count; i++) {
        if (strcmp(map->xobjs[i].name, name) == 0) return map->xobjs[i].obj_num;
    }
    return 0;
}

static bool char_vec_push(NiroCharVec *v, NiroExtractedChar ch) {
    if (v->len >= v->cap) {
        size_t ncap = v->cap ? v->cap * 2 : 1024;
        NiroExtractedChar *ni;
        if (v->heap) {
            ni = (NiroExtractedChar *)(v->items ? HeapReAlloc(v->heap, 0, v->items, ncap * sizeof(NiroExtractedChar))
                                                : HeapAlloc(v->heap, 0, ncap * sizeof(NiroExtractedChar)));
        } else {
            ni = (NiroExtractedChar *)realloc(v->items, ncap * sizeof(NiroExtractedChar));
        }
        if (!ni) return false;
        v->items = ni;
        v->cap = ncap;
    }
    v->items[v->len++] = ch;
    return true;
}

static void emit_space_if_needed(ExtractCtx *ctx, float x0, float y0, float x1, float y1) {
    if (!ctx->collapse_ws) return;
    if (!ctx->last_space) {
        NiroExtractedChar sp = { ' ', ' ', x0, y0, x1, y1, 0 };
        char_vec_push(ctx->out, sp);
        ctx->last_space = true;
    }
}

static void emit_glyph(ExtractCtx *ctx, uint32_t code, bool is_space_code) {
    TextGState *gs = &ctx->gs_stack[ctx->gs_top];
    float w1000 = 500.0f;
    uint32_t cp = niro_font_decode_code(gs->font, code, &w1000);
    if (cp == 0 && !is_space_code) return;

    double fsz = gs->font_size;
    double tx = ((double)w1000 * 0.001 * fsz + gs->char_space + (is_space_code ? gs->word_space : 0.0)) * gs->horiz_scale;
    double char_w_em = (double)w1000 * 0.001 * fsz;

    PdfMat trm = mat_mul((PdfMat){ 1, 0, 0, 1, 0, gs->rise }, mat_mul(ctx->tm, gs->ctm));
    double px0 = 0, py0 = 0, px1 = 0, py1 = 0;
    mat_pt(trm, 0.0, 0.0, &px0, &py0);
    mat_pt(trm, char_w_em, fsz * 0.85, &px1, &py1);

    /* Advance text matrix */
    ctx->tm = mat_mul((PdfMat){ 1, 0, 0, 1, tx, 0 }, ctx->tm);

    /* Convert bottom-up PDF coords to top-down crop-relative coords matching MuPDF */
    double cx0 = px0 - ctx->pinfo.crop_box.x0;
    double cx1 = px1 - ctx->pinfo.crop_box.x0;
    double cy0 = ctx->pinfo.crop_box.y1 - py1;
    double cy1 = ctx->pinfo.crop_box.y1 - py0;
    if (cx0 > cx1) { double t = cx0; cx0 = cx1; cx1 = t; }
    if (cy0 > cy1) { double t = cy0; cy0 = cy1; cy1 = t; }

    /* Rotation-invariant line-break & word-gap detection along glyph baseline frame */
    double ulen = hypot(trm.a, trm.b);
    double vlen = hypot(trm.c, trm.d);
    double eff_h = fabs(fsz) * (vlen > 1e-6 ? vlen : (ulen > 1e-6 ? ulen : 1.0));
    if (eff_h < 2.0) eff_h = fabs(fsz);
    double cur_h = eff_h;
    double ex_pdf = px0, ey_pdf = py0;
    mat_pt(trm, char_w_em, 0.0, &ex_pdf, &ey_pdf);

    if (ctx->has_prev && ulen > 1e-6) {
        double bx = trm.a / ulen;
        double by = trm.b / ulen;
        double nx = -by;
        double ny = bx;
        double vx = px0 - ctx->prev_end_px;
        double vy = py0 - ctx->prev_end_py;
        double gap_along = vx * bx + vy * by;
        double gap_perp = fabs(vx * nx + vy * ny);
        double ref_h = ctx->prev_eff_h > 2.0 ? ctx->prev_eff_h : eff_h;
        if (gap_perp > ref_h * 0.55) {
            if (!ctx->collapse_ws && ctx->out->len > 0) {
                ctx->out->items[ctx->out->len - 1].newline_after = 1;
            }
            /* Check for line-break hyphenation (e.g. "Je-\nsus") when searching */
            if (ctx->collapse_ws && ctx->out->len >= 2) {
                uint32_t last_cp = ctx->out->items[ctx->out->len - 1].orig_cp;
                uint32_t prev_cp = ctx->out->items[ctx->out->len - 2].orig_cp;
                bool last_hyph = (last_cp == '-' || last_cp == 0x2010);
                bool prev_alpha = (prev_cp >= 'A' && prev_cp <= 'Z') || (prev_cp >= 'a' && prev_cp <= 'z') || (prev_cp >= 0xC0 && prev_cp <= 0x24F);
                if (last_hyph && prev_alpha) {
                    ctx->pending_dehyphen = true;
                } else {
                    emit_space_if_needed(ctx, (float)cx0, (float)cy0, (float)cx0, (float)cy1);
                }
            } else {
                emit_space_if_needed(ctx, (float)cx0, (float)cy0, (float)cx0, (float)cy1);
            }
        } else if (gap_along > eff_h * 0.28 || gap_along < -eff_h * 0.80) {
            emit_space_if_needed(ctx, (float)ctx->prev_x, (float)cy0, (float)cx0, (float)cy1);
        }
    }
    ctx->prev_x = cx1;
    ctx->prev_y = cy1;
    ctx->prev_end_px = ex_pdf;
    ctx->prev_end_py = ey_pdf;
    ctx->prev_eff_h = eff_h;
    ctx->prev_h = cur_h;
    ctx->has_prev = true;

    if (cp == 0x00AD) return; /* soft hyphen */

    if (ctx->pending_dehyphen) {
        ctx->pending_dehyphen = false;
        bool cur_alpha = (cp >= 'A' && cp <= 'Z') || (cp >= 'a' && cp <= 'z') || (cp >= 0xC0 && cp <= 0x24F);
        if (cur_alpha && ctx->out->len > 0) {
            ctx->out->len--; /* drop line-break hyphen and join word */
            ctx->last_space = false;
        } else {
            emit_space_if_needed(ctx, (float)cx0, (float)cy0, (float)cx0, (float)cy1);
        }
    }

    /* Expand common ligatures for accurate search */
    uint32_t lig[3];
    int lig_n = 0;
    if (ctx->collapse_ws) {
        if (cp == 0xFB01) { lig[0] = 'f'; lig[1] = 'i'; lig_n = 2; }
        else if (cp == 0xFB02) { lig[0] = 'f'; lig[1] = 'l'; lig_n = 2; }
        else if (cp == 0xFB00) { lig[0] = 'f'; lig[1] = 'f'; lig_n = 2; }
        else if (cp == 0xFB03) { lig[0] = 'f'; lig[1] = 'f'; lig[2] = 'i'; lig_n = 3; }
        else if (cp == 0xFB04) { lig[0] = 'f'; lig[1] = 'f'; lig[2] = 'l'; lig_n = 3; }
    }
    if (lig_n > 0) {
        float lw = (float)((cx1 - cx0) / lig_n);
        for (int k = 0; k < lig_n; k++) {
            NiroExtractedChar ec;
            ec.orig_cp = lig[k];
            ec.norm_cp = niro_normalize_char(lig[k], ctx->match_case);
            ec.x0 = (float)(cx0 + lw * k);
            ec.x1 = (float)(cx0 + lw * (k + 1));
            ec.y0 = (float)cy0;
            ec.y1 = (float)cy1;
            ec.newline_after = 0;
            char_vec_push(ctx->out, ec);
            ctx->last_space = false;
        }
        return;
    }

    if (ctx->collapse_ws && niro_is_space(cp)) {
        emit_space_if_needed(ctx, (float)cx0, (float)cy0, (float)cx1, (float)cy1);
        return;
    }
    ctx->last_space = false;
    NiroExtractedChar ec;
    ec.orig_cp = cp;
    ec.norm_cp = niro_normalize_char(cp, ctx->match_case);
    ec.x0 = (float)cx0;
    ec.y0 = (float)cy0;
    ec.x1 = (float)cx1;
    ec.y1 = (float)cy1;
    ec.newline_after = 0;
    char_vec_push(ctx->out, ec);
}

static void emit_pdf_bytes(ExtractCtx *ctx, const uint8_t *bytes, size_t len) {
    TextGState *gs = &ctx->gs_stack[ctx->gs_top];
    if (gs->font && gs->font->is_type0) {
        for (size_t i = 0; i + 1 < len; i += 2) {
            uint32_t cid = ((uint32_t)bytes[i] << 8) | bytes[i + 1];
            emit_glyph(ctx, cid, cid == 0x0020);
        }
    } else {
        for (size_t i = 0; i < len; i++) {
            uint8_t b = bytes[i];
            emit_glyph(ctx, b, b == 0x20);
        }
    }
}

typedef struct OpArg {
    uint8_t kind; /* 0=num, 1=name, 2=str, 3=hex, 4=array */
    double num;
    NiroSpan span;
} OpArg;

static void parse_content_stream(ExtractCtx *ctx, const uint8_t *data, size_t len, const PageResMap *res, int depth) {
    if (depth > 4 || !data || len == 0) return;
    NiroSpan s = { data, len };
    OpArg args[32];
    int argc = 0;

    while (s.len > 0) {
        s = niro_pdf_skip_ws(s);
        if (s.len == 0) break;
        uint8_t c = s.ptr[0];

        if (c == '(') {
            NiroSpan r = s;
            niro_pdf_parse_string(s, NULL, &r);
            if (argc < 32) { args[argc].kind = 2; args[argc].span = (NiroSpan){ s.ptr, (size_t)(r.ptr - s.ptr) }; argc++; }
            s = r; continue;
        }
        if (c == '<') {
            if (s.len >= 2 && s.ptr[1] == '<') {
                s = niro_pdf_skip_value(s);
                continue;
            }
            NiroSpan r = s;
            niro_pdf_parse_hex_string(s, NULL, &r);
            if (argc < 32) { args[argc].kind = 3; args[argc].span = (NiroSpan){ s.ptr, (size_t)(r.ptr - s.ptr) }; argc++; }
            s = r; continue;
        }
        if (c == '[') {
            NiroSpan r = niro_pdf_skip_value(s);
            if (argc < 32) { args[argc].kind = 4; args[argc].span = (NiroSpan){ s.ptr, (size_t)(r.ptr - s.ptr) }; argc++; }
            s = r; continue;
        }
        if (c == '/') {
            NiroSpan r = s;
            niro_pdf_parse_name(s, NULL, 0, &r);
            if (argc < 32) { args[argc].kind = 1; args[argc].span = (NiroSpan){ s.ptr, (size_t)(r.ptr - s.ptr) }; argc++; }
            s = r; continue;
        }
        if ((c >= '0' && c <= '9') || c == '-' || c == '+' || c == '.') {
            double num = 0.0;
            NiroSpan r = s;
            if (niro_pdf_parse_number(s, &num, &r)) {
                if (argc < 32) { args[argc].kind = 0; args[argc].num = num; argc++; }
                s = r; continue;
            }
        }

        /* Operator token */
        const uint8_t *os = s.ptr;
        while (s.len > 0 && !isspace((unsigned char)s.ptr[0]) &&
               s.ptr[0] != '/' && s.ptr[0] != '(' && s.ptr[0] != ')' &&
               s.ptr[0] != '<' && s.ptr[0] != '>' && s.ptr[0] != '[' &&
               s.ptr[0] != ']' && s.ptr[0] != '%') {
            s.ptr++; s.len--;
        }
        size_t olen = (size_t)(s.ptr - os);
        if (olen == 0) { s.ptr++; s.len--; continue; }

        if (olen == 2 && os[0] == 'B' && os[1] == 'T') {
            ctx->in_text = true;
            ctx->tm = mat_id();
            ctx->tlm = mat_id();
        } else if (olen == 2 && os[0] == 'E' && os[1] == 'T') {
            ctx->in_text = false;
        } else if (olen == 1 && os[0] == 'q') {
            if (ctx->gs_top < 31) {
                ctx->gs_stack[ctx->gs_top + 1] = ctx->gs_stack[ctx->gs_top];
                ctx->gs_top++;
            }
        } else if (olen == 1 && os[0] == 'Q') {
            if (ctx->gs_top > 0) ctx->gs_top--;
        } else if (olen == 2 && os[0] == 'c' && os[1] == 'm' && argc >= 6) {
            PdfMat m = { args[argc-6].num, args[argc-5].num, args[argc-4].num, args[argc-3].num, args[argc-2].num, args[argc-1].num };
            ctx->gs_stack[ctx->gs_top].ctm = mat_mul(m, ctx->gs_stack[ctx->gs_top].ctm);
        } else if (olen == 2 && os[0] == 'T' && os[1] == 'f' && argc >= 2) {
            char fname[32] = {0};
            if (args[argc-2].kind == 1 && niro_pdf_parse_name(args[argc-2].span, fname, sizeof(fname), NULL)) {
                uint32_t fobj = lookup_font_obj(res, fname);
                ctx->gs_stack[ctx->gs_top].font = fobj ? niro_font_cache_get_ex(&ctx->scratch->fonts, ctx->doc, fobj, false, ctx->scratch->ic) : NULL;
            }
            ctx->gs_stack[ctx->gs_top].font_size = args[argc-1].num;
        } else if (olen == 2 && os[0] == 'T' && os[1] == 'm' && argc >= 6) {
            ctx->tm = (PdfMat){ args[argc-6].num, args[argc-5].num, args[argc-4].num, args[argc-3].num, args[argc-2].num, args[argc-1].num };
            ctx->tlm = ctx->tm;
        } else if (olen == 2 && os[0] == 'T' && os[1] == 'd' && argc >= 2) {
            ctx->tlm = mat_mul((PdfMat){ 1, 0, 0, 1, args[argc-2].num, args[argc-1].num }, ctx->tlm);
            ctx->tm = ctx->tlm;
        } else if (olen == 2 && os[0] == 'T' && os[1] == 'D' && argc >= 2) {
            ctx->gs_stack[ctx->gs_top].leading = -args[argc-1].num;
            ctx->tlm = mat_mul((PdfMat){ 1, 0, 0, 1, args[argc-2].num, args[argc-1].num }, ctx->tlm);
            ctx->tm = ctx->tlm;
        } else if (olen == 2 && os[0] == 'T' && os[1] == '*') {
            ctx->tlm = mat_mul((PdfMat){ 1, 0, 0, 1, 0, -ctx->gs_stack[ctx->gs_top].leading }, ctx->tlm);
            ctx->tm = ctx->tlm;
        } else if (olen == 2 && os[0] == 'T' && os[1] == 'L' && argc >= 1) {
            ctx->gs_stack[ctx->gs_top].leading = args[argc-1].num;
        } else if (olen == 2 && os[0] == 'T' && os[1] == 'c' && argc >= 1) {
            ctx->gs_stack[ctx->gs_top].char_space = args[argc-1].num;
        } else if (olen == 2 && os[0] == 'T' && os[1] == 'w' && argc >= 1) {
            ctx->gs_stack[ctx->gs_top].word_space = args[argc-1].num;
        } else if (olen == 2 && os[0] == 'T' && os[1] == 'z' && argc >= 1) {
            ctx->gs_stack[ctx->gs_top].horiz_scale = args[argc-1].num * 0.01;
        } else if (olen == 2 && os[0] == 'T' && os[1] == 's' && argc >= 1) {
            ctx->gs_stack[ctx->gs_top].rise = args[argc-1].num;
        } else if (olen == 2 && os[0] == 'T' && os[1] == 'j' && argc >= 1) {
            OpArg a = args[argc - 1];
            bool ok = false;
            if (a.kind == 2) ok = niro_pdf_parse_string(a.span, &ctx->scratch->str_buf, NULL);
            else if (a.kind == 3) ok = niro_pdf_parse_hex_string(a.span, &ctx->scratch->str_buf, NULL);
            if (ok) emit_pdf_bytes(ctx, ctx->scratch->str_buf.data, ctx->scratch->str_buf.len);
        } else if (olen == 2 && os[0] == 'T' && os[1] == 'J' && argc >= 1 && args[argc-1].kind == 4) {
            NiroSpan ac = args[argc-1].span, elem = {0};
            TextGState *gs = &ctx->gs_stack[ctx->gs_top];
            while (niro_pdf_array_next(&ac, &elem)) {
                elem = niro_pdf_skip_ws(elem);
                if (elem.len == 0) continue;
                if (elem.ptr[0] == '(') {
                    if (niro_pdf_parse_string(elem, &ctx->scratch->str_buf, NULL))
                        emit_pdf_bytes(ctx, ctx->scratch->str_buf.data, ctx->scratch->str_buf.len);
                } else if (elem.ptr[0] == '<') {
                    if (niro_pdf_parse_hex_string(elem, &ctx->scratch->str_buf, NULL))
                        emit_pdf_bytes(ctx, ctx->scratch->str_buf.data, ctx->scratch->str_buf.len);
                } else {
                    double adj = 0.0;
                    if (niro_pdf_parse_number(elem, &adj, NULL)) {
                        double dx = (-adj * 0.001) * gs->font_size * gs->horiz_scale;
                        ctx->tm = mat_mul((PdfMat){ 1, 0, 0, 1, dx, 0 }, ctx->tm);
                        if (adj < -180.0) {
                            emit_space_if_needed(ctx, (float)ctx->prev_x, (float)(ctx->prev_y - ctx->prev_h),
                                                 (float)(ctx->prev_x + fabs(dx)), (float)ctx->prev_y);
                        }
                    }
                }
            }
        } else if (olen == 1 && os[0] == '\'' && argc >= 1) {
            ctx->tlm = mat_mul((PdfMat){ 1, 0, 0, 1, 0, -ctx->gs_stack[ctx->gs_top].leading }, ctx->tlm);
            ctx->tm = ctx->tlm;
            OpArg a = args[argc - 1];
            bool ok = false;
            if (a.kind == 2) ok = niro_pdf_parse_string(a.span, &ctx->scratch->str_buf, NULL);
            else if (a.kind == 3) ok = niro_pdf_parse_hex_string(a.span, &ctx->scratch->str_buf, NULL);
            if (ok) emit_pdf_bytes(ctx, ctx->scratch->str_buf.data, ctx->scratch->str_buf.len);
        } else if (olen == 1 && os[0] == '"' && argc >= 3) {
            ctx->gs_stack[ctx->gs_top].word_space = args[argc-3].num;
            ctx->gs_stack[ctx->gs_top].char_space = args[argc-2].num;
            ctx->tlm = mat_mul((PdfMat){ 1, 0, 0, 1, 0, -ctx->gs_stack[ctx->gs_top].leading }, ctx->tlm);
            ctx->tm = ctx->tlm;
            OpArg a = args[argc - 1];
            bool ok = false;
            if (a.kind == 2) ok = niro_pdf_parse_string(a.span, &ctx->scratch->str_buf, NULL);
            else if (a.kind == 3) ok = niro_pdf_parse_hex_string(a.span, &ctx->scratch->str_buf, NULL);
            if (ok) emit_pdf_bytes(ctx, ctx->scratch->str_buf.data, ctx->scratch->str_buf.len);
        } else if (olen == 2 && os[0] == 'D' && os[1] == 'o' && argc >= 1 && args[argc-1].kind == 1) {
            char xname[32] = {0};
            if (niro_pdf_parse_name(args[argc-1].span, xname, sizeof(xname), NULL)) {
                uint32_t xobj = lookup_xobj_obj(res, xname);
                if (xobj > 0) {
                    NiroBuf xb = {0}, xd = {0}, xrb = {0};
                    niro_buf_init_heap(&xb, ctx->scratch->heap);
                    niro_buf_init_heap(&xd, ctx->scratch->heap);
                    niro_buf_init_heap(&xrb, ctx->scratch->heap);
                    NiroSpan body = {0}, dict = {0}, raw = {0}, sub = {0};
                    char sname[32] = {0};
                    if (niro_core_get_obj(ctx->doc, xobj, &xb, &body) &&
                        niro_core_read_stream(ctx->doc, body, &dict, &raw, NULL) &&
                        niro_pdf_dict_get(dict, "Subtype", &sub) &&
                        niro_pdf_parse_name(sub, sname, sizeof(sname), NULL) &&
                        strcmp(sname, "Form") == 0 &&
                        niro_core_decompress_stream_z(ctx->doc, dict, raw, &xd, ctx->scratch->ic)) {
                        if (ctx->gs_top < 31) {
                            ctx->gs_stack[ctx->gs_top + 1] = ctx->gs_stack[ctx->gs_top];
                            ctx->gs_top++;
                        }
                        NiroSpan mv = {0};
                        if (niro_pdf_dict_get(dict, "Matrix", &mv)) {
                            NiroSpan mc = mv, el = {0};
                            double m[6] = {1,0,0,1,0,0};
                            int k = 0;
                            while (k < 6 && niro_pdf_array_next(&mc, &el) && niro_pdf_parse_number(el, &m[k], NULL)) k++;
                            if (k == 6) {
                                PdfMat fm = { m[0], m[1], m[2], m[3], m[4], m[5] };
                                ctx->gs_stack[ctx->gs_top].ctm = mat_mul(fm, ctx->gs_stack[ctx->gs_top].ctm);
                            }
                        }
                        PageResMap f_res = *res;
                        NiroSpan rv = {0}, rd = {0};
                        if (niro_pdf_dict_get(dict, "Resources", &rv) && niro_core_resolve_val(ctx->doc, rv, &xrb, &rd)) {
                            parse_page_res_map(ctx->doc, rd, &f_res);
                        }
                        parse_content_stream(ctx, xd.data, xd.len, &f_res, depth + 1);
                        if (ctx->gs_top > 0) ctx->gs_top--;
                    }
                    niro_buf_free(&xb); niro_buf_free(&xd); niro_buf_free(&xrb);
                }
            }
        }
        argc = 0;
    }
}

void niro_search_scratch_init_heap(NiroSearchScratch *sc, HANDLE heap) {
    if (!sc) return;
    memset(sc, 0, sizeof(*sc));
    sc->heap = heap;
    sc->ic = niro_inflate_ctx_create(heap);
    niro_buf_init_heap(&sc->content_buf, heap);
    niro_buf_init_heap(&sc->tmp_buf, heap);
    niro_buf_init_heap(&sc->res_buf, heap);
    niro_buf_init_heap(&sc->str_buf, heap);
    niro_font_cache_init_heap(&sc->fonts, heap);
}

void niro_search_scratch_init(NiroSearchScratch *sc) {
    niro_search_scratch_init_heap(sc, NULL);
}

void niro_search_scratch_free(NiroSearchScratch *sc) {
    if (!sc) return;
    niro_inflate_ctx_destroy(sc->ic);
    niro_buf_free(&sc->content_buf);
    niro_buf_free(&sc->tmp_buf);
    niro_buf_free(&sc->res_buf);
    niro_buf_free(&sc->str_buf);
    niro_font_cache_free(&sc->fonts);
    memset(sc, 0, sizeof(*sc));
}

bool niro_search_extract_page(
    const NiroCoreDoc *doc,
    int32_t page_index,
    bool match_case,
    bool collapse_ws,
    NiroSearchScratch *scratch,
    NiroCharVec *out_chars)
{
    if (!doc || !scratch || !out_chars) return false;
    niro_char_vec_reset(out_chars);

    NiroPageInfo pi;
    if (!niro_core_get_page_info(doc, page_index, &pi)) return false;

    bool unsupported = false;
    if (!niro_core_get_page_contents_z(doc, page_index, &scratch->content_buf, &scratch->tmp_buf, &unsupported, scratch->ic))
        return false;
    if (scratch->content_buf.len == 0) return true;

    PageResMap res;
    NiroSpan res_dict = {0};
    niro_core_get_page_resources(doc, page_index, &scratch->res_buf, &res_dict);
    parse_page_res_map(doc, res_dict, &res);

    ExtractCtx ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.doc = doc;
    ctx.pinfo = pi;
    ctx.match_case = match_case;
    ctx.collapse_ws = collapse_ws;
    ctx.last_space = true;
    ctx.scratch = scratch;
    ctx.out = out_chars;
    ctx.gs_top = 0;
    ctx.gs_stack[0].ctm = mat_id();
    ctx.gs_stack[0].horiz_scale = 1.0;
    ctx.tm = mat_id();
    ctx.tlm = mat_id();

    parse_content_stream(&ctx, scratch->content_buf.data, scratch->content_buf.len, &res, 0);
    return true;
}
