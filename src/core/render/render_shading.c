#include "render_internal.h"

/* --- Native Shading (Type 2 Axial & Type 3 Radial, FunctionType 2 & 3) --- */

int nr_parse_num_array(const NiroCoreDoc *doc, NiroSpan val, HANDLE heap, double *out, int max_n) {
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
        if (nr_parse_num_array(doc, v, heap, dt, 2) == 2) { dom[0] = dt[0]; dom[1] = dt[1]; }
    }
    if (t < dom[0]) t = dom[0];
    if (t > dom[1]) t = dom[1];

    if (ftype == 2) {
        double c0[4] = { 0.0, 0.0, 0.0, 0.0 };
        double c1[4] = { 1.0, 1.0, 1.0, 1.0 };
        int n0 = 1, n1 = 1;
        if (niro_pdf_dict_get(d, "C0", &v)) {
            int k = nr_parse_num_array(doc, v, heap, c0, 4);
            if (k > 0) n0 = k;
        }
        if (niro_pdf_dict_get(d, "C1", &v)) {
            int k = nr_parse_num_array(doc, v, heap, c1, 4);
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
        if (niro_pdf_dict_get(d, "Bounds", &v)) b_cnt = nr_parse_num_array(doc, v, heap, bounds, 16);
        double encode[32]; int e_cnt = 0;
        if (niro_pdf_dict_get(d, "Encode", &v)) e_cnt = nr_parse_num_array(doc, v, heap, encode, 32);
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

bool nr_draw_shading(NrCtx *ctx, uint32_t sh_obj) {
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
    if (!niro_pdf_dict_get(d, "Coords", &v) || nr_parse_num_array(ctx->doc, v, heap, coords, 6) < need_coords) goto done;

    double dom[2] = { 0.0, 1.0 };
    if (niro_pdf_dict_get(d, "Domain", &v)) {
        double dt[2];
        if (nr_parse_num_array(ctx->doc, v, heap, dt, 2) == 2) { dom[0] = dt[0]; dom[1] = dt[1]; }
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
    if (niro_pdf_dict_get(d, "BBox", &v) && nr_parse_num_array(ctx->doc, v, heap, bbox, 4) == 4) {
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
            nr_expand_ink(ctx, p0x, p0y, p1x, p1y);
            nr_expand_ink(ctx, p2x, p2y, p3x, p3y);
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
            lut[i] = nr_cmyk_to_rgb(fv[0], fv[1], fv[2], fv[3]);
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
            nr_blend_px_bgra(ctx->bits, ctx->buf_w, ctx->buf_h, x, y, c.r, c.g, c.b, fa);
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

