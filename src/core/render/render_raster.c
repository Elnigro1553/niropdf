#include "render_internal.h"

void nr_fill_span_bgra(uint8_t *bits, int bw, int bh, int x0, int x1, int y, uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
    if (y < 0 || y >= bh) return;
    if (x0 < 0) x0 = 0;
    if (x1 > bw) x1 = bw;
    if (x0 >= x1) return;
    if (a == 255) {
        uint32_t c = 0xFF000000u | ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)b;
        uint32_t *row = (uint32_t *)(bits + (size_t)y * (size_t)bw * 4);
        for (int x = x0; x < x1; x++) row[x] = c;
    } else {
        for (int x = x0; x < x1; x++) nr_blend_px_bgra(bits, bw, bh, x, y, r, g, b, a);
    }
}

NrColor nr_cmyk_to_rgb(double c, double m, double y, double k) {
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

bool nr_apply_extgstate(const NiroCoreDoc *doc, uint32_t obj_num, HANDLE heap, NrGState *gs) {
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

static void merge_nr_subdict(const NiroCoreDoc *doc, NiroSpan res_dict, const char *key, NrResEntry *out, int *out_cnt, int max_cnt) {
    NiroBuf tmp = {0};
    NiroSpan v = {0}, sub = {0};
    if (!niro_pdf_dict_get(res_dict, key, &v) || !niro_core_resolve_val(doc, v, &tmp, &sub)) {
        niro_buf_free(&tmp);
        return;
    }
    NiroSpan p = niro_pdf_skip_ws(sub);
    if (p.len >= 4 && p.ptr[0] == '<' && p.ptr[1] == '<') {
        p.ptr += 2; p.len -= 2;
        while (p.len > 0) {
            p = niro_pdf_skip_ws(p);
            if (p.len >= 2 && p.ptr[0] == '>' && p.ptr[1] == '>') break;
            char k[32]; NiroSpan ak = p;
            if (!niro_pdf_parse_name(p, k, sizeof(k), &ak)) break;
            NiroSpan ve = niro_pdf_skip_value(ak);
            uint32_t o = 0, g = 0;
            if (niro_pdf_parse_ref((NiroSpan){ ak.ptr, (size_t)(ve.ptr - ak.ptr) }, &o, &g, NULL)) {
                int existing = -1;
                for (int i = 0; i < *out_cnt; i++) {
                    if (strcmp(out[i].name, k) == 0) { existing = i; break; }
                }
                if (existing >= 0) {
                    out[existing].obj_num = o;
                } else if (*out_cnt < max_cnt) {
                    strncpy_s(out[*out_cnt].name, 32, k, _TRUNCATE);
                    out[*out_cnt].obj_num = o;
                    (*out_cnt)++;
                }
            }
            p = ve;
        }
    }
    niro_buf_free(&tmp);
}

void nr_merge_res(const NiroCoreDoc *doc, NiroSpan res_dict, NrResMap *map) {
    if (!res_dict.ptr || res_dict.len < 4) return;
    merge_nr_subdict(doc, res_dict, "Font", map->fonts, &map->font_cnt, 64);
    merge_nr_subdict(doc, res_dict, "XObject", map->xobjs, &map->xobj_cnt, 64);
    merge_nr_subdict(doc, res_dict, "ExtGState", map->gs, &map->gs_cnt, 32);
    merge_nr_subdict(doc, res_dict, "Shading", map->shadings, &map->shading_cnt, 32);
}

void nr_parse_res(const NiroCoreDoc *doc, NiroSpan res_dict, NrResMap *map) {
    memset(map, 0, sizeof(*map));
    nr_merge_res(doc, res_dict, map);
}

uint32_t nr_find_res(const NrResEntry *arr, int cnt, const char *name) {
    for (int i = 0; i < cnt; i++) if (strcmp(arr[i].name, name) == 0) return arr[i].obj_num;
    return 0;
}

void nr_expand_ink(NrCtx *ctx, double px0, double py0, double px1, double py1) {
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

static bool ensure_path_cap(NrCtx *ctx, int need_pts, int need_sp) {
    HANDLE heap = ctx->rs->ft_heap;
    if (need_pts > ctx->path_cap) {
        if (need_pts > NR_MAX_PATH_PTS_CAP) return false;
        int ncap = ctx->path_cap ? ctx->path_cap * 2 : 1024;
        while (ncap < need_pts) ncap *= 2;
        if (ncap > NR_MAX_PATH_PTS_CAP) ncap = NR_MAX_PATH_PTS_CAP;
        NrPt *np = (NrPt *)(ctx->path_pts ? HeapReAlloc(heap, 0, ctx->path_pts, (SIZE_T)ncap * sizeof(NrPt))
                                          : HeapAlloc(heap, 0, (SIZE_T)ncap * sizeof(NrPt)));
        if (!np) return false;
        ctx->path_pts = np;
        ctx->path_cap = ncap;
    }
    if (need_sp > ctx->sp_cap) {
        if (need_sp > NR_MAX_SUBPATHS_CAP) return false;
        int ncap = ctx->sp_cap ? ctx->sp_cap * 2 : 128;
        while (ncap < need_sp) ncap *= 2;
        if (ncap > NR_MAX_SUBPATHS_CAP) ncap = NR_MAX_SUBPATHS_CAP;
        NrSubpath *ns = (NrSubpath *)(ctx->subpaths ? HeapReAlloc(heap, 0, ctx->subpaths, (SIZE_T)ncap * sizeof(NrSubpath))
                                                    : HeapAlloc(heap, 0, (SIZE_T)ncap * sizeof(NrSubpath)));
        if (!ns) return false;
        ctx->subpaths = ns;
        ctx->sp_cap = ncap;
    }
    return true;
}

void nr_path_clear(NrCtx *ctx) {
    ctx->path_cnt = 0;
    ctx->sp_cnt = 0;
}

void nr_path_free(NrCtx *ctx) {
    if (!ctx || !ctx->rs || !ctx->rs->ft_heap) return;
    if (ctx->path_pts) { HeapFree(ctx->rs->ft_heap, 0, ctx->path_pts); ctx->path_pts = NULL; }
    if (ctx->subpaths) { HeapFree(ctx->rs->ft_heap, 0, ctx->subpaths); ctx->subpaths = NULL; }
    ctx->path_cnt = ctx->path_cap = 0;
    ctx->sp_cnt = ctx->sp_cap = 0;
}

void nr_free_gs_clip(NrCtx *ctx, NrGState *gs) {
    if (!ctx || !gs) return;
    if (gs->owns_clip_mask && gs->clip_mask && ctx->rs && ctx->rs->ft_heap) {
        HeapFree(ctx->rs->ft_heap, 0, gs->clip_mask);
    }
    gs->clip_mask = NULL;
    gs->owns_clip_mask = false;
    gs->clip_mask_w = gs->clip_mask_h = 0;
}

void nr_path_moveto(NrCtx *ctx, double x, double y) {
    if (!ensure_path_cap(ctx, ctx->path_cnt + 1, ctx->sp_cnt + 1)) return;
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
    if (ctx->sp_cnt <= 0 || !ensure_path_cap(ctx, ctx->path_cnt + 1, ctx->sp_cnt)) return;
    ctx->path_pts[ctx->path_cnt++] = (NrPt){ (float)ox, (float)oy };
    ctx->subpaths[ctx->sp_cnt - 1].count++;
}

void nr_path_lineto(NrCtx *ctx, double x, double y) {
    double ox, oy;
    nr_pt(ctx->gs[ctx->gs_top].ctm, x, y, &ox, &oy);
    path_lineto_dev(ctx, ox, oy);
    ctx->last_pdf_x = x;
    ctx->last_pdf_y = y;
}

void nr_path_curveto(NrCtx *ctx, double x1, double y1, double x2, double y2, double x3, double y3) {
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

void nr_path_close(NrCtx *ctx) {
    if (ctx->sp_cnt <= 0) return;
    ctx->subpaths[ctx->sp_cnt - 1].closed = true;
}

static void rasterize_path_cb(NrCtx *ctx, bool even_odd, int x0, int y0, int x1, int y1,
                              uint8_t *out_mask, int mask_x0, int mask_y0, int mask_w) {
    NrGState *gs = &ctx->gs[ctx->gs_top];
    float xs_stack[256];
    int dirs_stack[256];
    float *xs = xs_stack;
    int *dirs = dirs_stack;
    int xcap = 256;
    bool dyn_x = false;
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
                            if (nx >= xcap && xcap < 16384) {
                                int ncap = xcap * 2;
                                float *nxp = (float *)HeapAlloc(ctx->rs->ft_heap, 0, (SIZE_T)ncap * sizeof(float));
                                int *ndp = nxp ? (int *)HeapAlloc(ctx->rs->ft_heap, 0, (SIZE_T)ncap * sizeof(int)) : NULL;
                                if (nxp && ndp) {
                                    memcpy(nxp, xs, (size_t)nx * sizeof(float));
                                    memcpy(ndp, dirs, (size_t)nx * sizeof(int));
                                    if (dyn_x) { HeapFree(ctx->rs->ft_heap, 0, xs); HeapFree(ctx->rs->ft_heap, 0, dirs); }
                                    xs = nxp; dirs = ndp; xcap = ncap; dyn_x = true;
                                } else {
                                    if (nxp) HeapFree(ctx->rs->ft_heap, 0, nxp);
                                    if (ndp) HeapFree(ctx->rs->ft_heap, 0, ndp);
                                }
                            }
                            if (nx < xcap) { xs[nx] = ix; dirs[nx] = (b.y > a.y) ? 1 : -1; nx++; }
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
                        int lx = (int)floorf(xs[i] + 0.5f), rx = (int)floorf(xs[i + 1] + 0.5f);
                        if (lx < tx0) lx = tx0; if (rx > tx1) rx = tx1;
                        if (lx < rx) any_hit = true;
                        for (int px = lx; px < rx; px++) cov[px - tx0]++;
                    }
                } else {
                    int wind = 0;
                    for (int i = 0; i + 1 < nx; i++) {
                        wind += dirs[i];
                        if (wind != 0) {
                            int lx = (int)floorf(xs[i] + 0.5f), rx = (int)floorf(xs[i + 1] + 0.5f);
                            if (lx < tx0) lx = tx0; if (rx > tx1) rx = tx1;
                            if (lx < rx) any_hit = true;
                            for (int px = lx; px < rx; px++) cov[px - tx0]++;
                        }
                    }
                }
            }
            if (!any_hit) continue;
            if (out_mask) {
                uint8_t *mrow = out_mask + (size_t)(y - mask_y0) * (size_t)mask_w + (size_t)(tx0 - mask_x0);
                for (int i = 0; i < tw; i++) {
                    if (cov[i] > 0) mrow[i] = (cov[i] == 4) ? 255 : (uint8_t)((cov[i] * 255u + 2u) / 4u);
                }
            } else {
                uint32_t fa = (uint32_t)gs->fill_alpha;
                for (int i = 0; i < tw; i++) {
                    uint8_t c = cov[i];
                    if (c == 0) continue;
                    uint8_t a = (c == 4) ? gs->fill_alpha : (uint8_t)(((uint32_t)c * fa + 2u) / 4u);
                    nr_blend_px_clipped(ctx, tx0 + i, y, gs->fill.r, gs->fill.g, gs->fill.b, a, 255);
                }
            }
        }
    }
    if (dyn_x) {
        HeapFree(ctx->rs->ft_heap, 0, xs);
        HeapFree(ctx->rs->ft_heap, 0, dirs);
    }
}

static bool is_axis_aligned_rect(const NrCtx *ctx) {
    if (ctx->sp_cnt != 1 || ctx->subpaths[0].count < 4 || ctx->subpaths[0].count > 5) return false;
    int n = ctx->subpaths[0].count;
    float min_x = 1e9f, min_y = 1e9f, max_x = -1e9f, max_y = -1e9f;
    for (int i = 0; i < n; i++) {
        NrPt p = ctx->path_pts[ctx->subpaths[0].start + i];
        if (p.x < min_x) min_x = p.x; if (p.y < min_y) min_y = p.y;
        if (p.x > max_x) max_x = p.x; if (p.y > max_y) max_y = p.y;
    }
    for (int i = 0; i < n; i++) {
        NrPt p = ctx->path_pts[ctx->subpaths[0].start + i];
        bool on_x = (fabsf(p.x - min_x) < 0.1f || fabsf(p.x - max_x) < 0.1f);
        bool on_y = (fabsf(p.y - min_y) < 0.1f || fabsf(p.y - max_y) < 0.1f);
        if (!on_x || !on_y) return false;
    }
    return true;
}

void nr_apply_clip_path(NrCtx *ctx, bool even_odd) {
    if (!ctx || ctx->dry_run || ctx->path_cnt < 2) return;
    NrGState *gs = &ctx->gs[ctx->gs_top];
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
    if (gs->clip_x0 >= gs->clip_x1 || gs->clip_y0 >= gs->clip_y1) return;

    if (is_axis_aligned_rect(ctx)) return; /* fast path: zero allocation */

    int mw = gs->clip_x1 - gs->clip_x0;
    int mh = gs->clip_y1 - gs->clip_y0;
    size_t msz = (size_t)mw * (size_t)mh;
    if (msz == 0 || msz > (16u * 1024u * 1024u)) return;
    uint8_t *nmask = (uint8_t *)HeapAlloc(ctx->rs->ft_heap, HEAP_ZERO_MEMORY, msz);
    if (!nmask) return;
    rasterize_path_cb(ctx, even_odd, gs->clip_x0, gs->clip_y0, gs->clip_x1, gs->clip_y1,
                      nmask, gs->clip_x0, gs->clip_y0, mw);
    if (gs->clip_mask) {
        /* Multiply with parent mask */
        for (int y = 0; y < mh; y++) {
            int py = gs->clip_y0 + y - gs->clip_mask_y0;
            for (int x = 0; x < mw; x++) {
                int px = gs->clip_x0 + x - gs->clip_mask_x0;
                uint8_t pm = (px >= 0 && py >= 0 && px < gs->clip_mask_w && py < gs->clip_mask_h)
                    ? gs->clip_mask[(size_t)py * (size_t)gs->clip_mask_w + (size_t)px] : 0;
                nmask[(size_t)y * (size_t)mw + (size_t)x] =
                    (uint8_t)(((uint32_t)nmask[(size_t)y * (size_t)mw + (size_t)x] * pm + 127u) / 255u);
            }
        }
        nr_free_gs_clip(ctx, gs);
    }
    gs->clip_mask = nmask;
    gs->clip_mask_x0 = gs->clip_x0;
    gs->clip_mask_y0 = gs->clip_y0;
    gs->clip_mask_w = mw;
    gs->clip_mask_h = mh;
    gs->owns_clip_mask = true;
}

void nr_fill_current_path(NrCtx *ctx, bool even_odd) {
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
        double cw = ctx->crop.x1 - ctx->crop.x0;
        double ch = ctx->crop.y1 - ctx->crop.y0;
        if (!((max_x - min_x) >= cw * 0.92 && (max_y - min_y) >= ch * 0.92)) {
            nr_expand_ink(ctx, min_x, min_y, max_x, max_y);
        }
        return;
    }

    int y0 = (int)floorf(min_y), y1 = (int)ceilf(max_y);
    int x0 = (int)floorf(min_x), x1 = (int)ceilf(max_x);
    if (y0 < gs->clip_y0) y0 = gs->clip_y0;
    if (y1 > gs->clip_y1) y1 = gs->clip_y1;
    if (x0 < gs->clip_x0) x0 = gs->clip_x0;
    if (x1 > gs->clip_x1) x1 = gs->clip_x1;
    if (y0 >= y1 || x0 >= x1) return;
    rasterize_path_cb(ctx, even_odd, x0, y0, x1, y1, NULL, 0, 0, 0);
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

    float inv_len = 1.0f / len;
    float ux = dx * inv_len, uy = dy * inv_len;
    float nx = -uy, ny = ux;
    for (int y = by0; y < by1; y++) {
        float py = (float)y + 0.5f;
        for (int x = bx0; x < bx1; x++) {
            float px = (float)x + 0.5f;
            float along = (px - x0) * ux + (py - y0) * uy;
            float d = 0.0f;
            if (gs->line_cap == 0) { /* butt */
                if (along < 0.0f || along > len) continue;
                d = fabsf((px - x0) * nx + (py - y0) * ny);
            } else if (gs->line_cap == 2) { /* square cap extends half-width at both ends */
                if (along < -r || along > len + r) continue;
                d = fabsf((px - x0) * nx + (py - y0) * ny);
            } else { /* round cap */
                float cl = along < 0.0f ? 0.0f : (along > len ? len : along);
                float cx = x0 + ux * cl, cy = y0 + uy * cl;
                d = sqrtf((px - cx) * (px - cx) + (py - cy) * (py - cy));
            }
            if (d <= r + 0.5f) {
                float cov = r + 0.5f - d;
                if (cov > 1.0f) cov = 1.0f;
                uint32_t ca = (uint32_t)lroundf(cov * 255.0f);
                uint8_t a = (uint8_t)((ca * (uint32_t)gs->stroke_alpha + 127u) / 255u);
                nr_blend_px_clipped(ctx, x, y, col.r, col.g, col.b, a, 255);
            }
        }
    }
}

static void draw_line_join(NrCtx *ctx, NrPt prev, NrPt cur, NrPt next, float lw, NrColor col) {
    NrGState *gs = &ctx->gs[ctx->gs_top];
    if (gs->line_cap == 1 && gs->line_join == 1) return; /* round cap already covers round join */
    float dx1 = cur.x - prev.x, dy1 = cur.y - prev.y;
    float dx2 = next.x - cur.x, dy2 = next.y - cur.y;
    float l1 = sqrtf(dx1 * dx1 + dy1 * dy1), l2 = sqrtf(dx2 * dx2 + dy2 * dy2);
    if (l1 < 0.1f || l2 < 0.1f) return;
    float ux1 = dx1 / l1, uy1 = dy1 / l1, ux2 = dx2 / l2, uy2 = dy2 / l2;
    float cross = ux1 * uy2 - uy1 * ux2;
    if (fabsf(cross) < 0.01f) return;
    float r = fmaxf(0.5f, lw * 0.5f);
    float sgn = (cross > 0.0f) ? -1.0f : 1.0f;
    float n1x = -uy1 * sgn, n1y = ux1 * sgn;
    float n2x = -uy2 * sgn, n2y = ux2 * sgn;
    float p1x = cur.x + n1x * r, p1y = cur.y + n1y * r;
    float p2x = cur.x + n2x * r, p2y = cur.y + n2y * r;
    /* Fill bevel triangle (cur, p1, p2) or miter quad if within miter_limit */
    float mx = p1x, my = p1y;
    bool use_miter = false;
    if (gs->line_join == 0) {
        float denom = ux1 * uy2 - uy1 * ux2;
        if (fabsf(denom) > 1e-4f) {
            float t = ((p2x - p1x) * uy2 - (p2y - p1y) * ux2) / denom;
            mx = p1x + ux1 * t; my = p1y + uy1 * t;
            float mdist = sqrtf((mx - cur.x) * (mx - cur.x) + (my - cur.y) * (my - cur.y));
            float limit = gs->miter_limit > 0.0f ? gs->miter_limit : 10.0f;
            if (mdist <= r * limit) use_miter = true;
        }
    }
    int bx0 = (int)floorf(fminf(fminf(cur.x, p1x), fminf(p2x, use_miter ? mx : cur.x)) - 1.0f);
    int bx1 = (int)ceilf (fmaxf(fmaxf(cur.x, p1x), fmaxf(p2x, use_miter ? mx : cur.x)) + 1.0f);
    int by0 = (int)floorf(fminf(fminf(cur.y, p1y), fminf(p2y, use_miter ? my : cur.y)) - 1.0f);
    int by1 = (int)ceilf (fmaxf(fmaxf(cur.y, p1y), fmaxf(p2y, use_miter ? my : cur.y)) + 1.0f);
    if (bx0 < gs->clip_x0) bx0 = gs->clip_x0; if (bx1 > gs->clip_x1) bx1 = gs->clip_x1;
    if (by0 < gs->clip_y0) by0 = gs->clip_y0; if (by1 > gs->clip_y1) by1 = gs->clip_y1;
    NrPt poly[4] = { cur, { p1x, p1y }, use_miter ? (NrPt){ mx, my } : (NrPt){ p2x, p2y }, { p2x, p2y } };
    int nv = use_miter ? 4 : 3;
    for (int y = by0; y < by1; y++) {
        float py = (float)y + 0.5f;
        for (int x = bx0; x < bx1; x++) {
            float px = (float)x + 0.5f;
            int pos = 0, neg = 0;
            for (int k = 0; k < nv; k++) {
                NrPt a = poly[k], b = poly[(k + 1) % nv];
                float c = (b.x - a.x) * (py - a.y) - (b.y - a.y) * (px - a.x);
                if (c >= 0.0f) pos++; if (c <= 0.0f) neg++;
            }
            if (pos == nv || neg == nv) {
                nr_blend_px_clipped(ctx, x, y, col.r, col.g, col.b, gs->stroke_alpha, 255);
            }
        }
    }
}

void nr_stroke_current_path(NrCtx *ctx) {
    NrGState *gs = &ctx->gs[ctx->gs_top];
    double sx = sqrt(gs->ctm.a * gs->ctm.a + gs->ctm.b * gs->ctm.b);
    float scale = (float)(sx > 0.01 ? sx : 1.0);
    float lw = (float)(gs->line_width * scale);
    if (lw < 0.6f) lw = 0.6f;

    float total_dash = 0.0f;
    if (gs->dash_cnt > 0) {
        for (int di = 0; di < gs->dash_cnt; di++) total_dash += gs->dash_arr[di] * scale;
    }

    for (int si = 0; si < ctx->sp_cnt; si++) {
        NrSubpath sp = ctx->subpaths[si];
        int segs = sp.closed ? sp.count : (sp.count - 1);
        float dash_pos = gs->dash_phase * scale;
        int dash_idx = 0;
        if (total_dash > 0.5f) {
            dash_pos = fmodf(dash_pos, total_dash);
            if (dash_pos < 0.0f) dash_pos += total_dash;
            while (dash_idx < gs->dash_cnt && dash_pos >= gs->dash_arr[dash_idx] * scale) {
                dash_pos -= gs->dash_arr[dash_idx] * scale;
                dash_idx++;
            }
            if (dash_idx >= gs->dash_cnt) dash_idx = 0;
        }
        for (int k = 0; k < segs; k++) {
            NrPt a = ctx->path_pts[sp.start + k];
            NrPt b = ctx->path_pts[sp.start + ((k + 1) % sp.count)];
            if (ctx->dry_run) { nr_expand_ink(ctx, a.x, a.y, b.x, b.y); continue; }
            if (total_dash <= 0.5f) {
                draw_thick_segment(ctx, a.x, a.y, b.x, b.y, lw, gs->stroke);
                if (lw >= 2.0f && (sp.closed || k + 1 < segs)) {
                    NrPt c = ctx->path_pts[sp.start + ((k + 2) % sp.count)];
                    draw_line_join(ctx, a, b, c, lw, gs->stroke);
                }
            } else {
                float dx = b.x - a.x, dy = b.y - a.y;
                float slen = sqrtf(dx * dx + dy * dy);
                float walked = 0.0f;
                int guard = 0;
                while (walked < slen && guard++ < 4096) {
                    float dlen = gs->dash_arr[dash_idx] * scale - dash_pos;
                    if (dlen <= 0.01f) { dash_idx = (dash_idx + 1) % gs->dash_cnt; dash_pos = 0.0f; continue; }
                    float step = (walked + dlen > slen) ? (slen - walked) : dlen;
                    if ((dash_idx & 1) == 0) {
                        float t0 = walked / slen, t1 = (walked + step) / slen;
                        draw_thick_segment(ctx, a.x + dx * t0, a.y + dy * t0, a.x + dx * t1, a.y + dy * t1, lw, gs->stroke);
                    }
                    walked += step;
                    dash_pos += step;
                    if (dash_pos >= gs->dash_arr[dash_idx] * scale - 0.001f) {
                        dash_idx = (dash_idx + 1) % gs->dash_cnt;
                        dash_pos = 0.0f;
                    }
                }
            }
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
            nr_expand_ink(ctx, x0, y0, x1, y1);
        }
        return;
    }

    if (!gs->ft_slot || !gs->ft_slot->face) return;
    FT_Face face = gs->ft_slot->face;
    /* PDF spec §9.10.2: embedded simple fonts MUST resolve glyphs via /Encoding, not /ToUnicode */
    uint32_t render_uni = (!gs->ft_slot->is_fallback && gs->font && !gs->font->is_type0)
                          ? niro_font_decode_encoding(gs->font, code)
                          : uni;
    FT_UInt gidx = nr_resolve_glyph_index(gs->ft_slot, gs->font, code, render_uni);
    if (gidx == 0 && render_uni != uni) {
        gidx = nr_resolve_glyph_index(gs->ft_slot, gs->font, code, uni);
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

    /* Normalize scale into 26.6 char size and rotation/skew into FT_Matrix (raised cap 1024 px) */
    double base_px = sx > sy ? sx : sy;
    if (base_px > 2048.0) { ctx->bail = true; return; }
    if (base_px > 1024.0) base_px = 1024.0;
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
                nr_blend_px_clipped(ctx, dx, dy, col.r, col.g, col.b, a, 255);
            }
        }
    }
}

void nr_render_pdf_bytes(NrCtx *ctx, const uint8_t *bytes, size_t len) {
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

