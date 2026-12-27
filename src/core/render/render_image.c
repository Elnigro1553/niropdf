#include "render_internal.h"
#include "jpeglib.h"
#include <setjmp.h>

/* --- JPEG decoding (libjpeg), Flate, Indexed/ICCBased/Separation & Inline Images --- */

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

static bool resolve_cs_comp(const NiroCoreDoc *doc, NiroSpan cs_val, HANDLE heap, NiroInflateCtx *ic,
                            int *out_comp, bool *out_indexed, int *out_base_comp, int *out_hival, NiroBuf *out_pal) {
    *out_comp = 3;
    *out_indexed = false;
    *out_base_comp = 3;
    *out_hival = 0;

    NiroBuf tmp = {0}; niro_buf_init_heap(&tmp, heap);
    NiroSpan rv = {0};
    bool ok = false;
    if (!niro_core_resolve_val(doc, cs_val, &tmp, &rv)) goto done;
    rv = niro_pdf_skip_ws(rv);
    if (rv.len == 0) goto done;

    if (rv.ptr[0] == '/') {
        char nm[32] = {0};
        niro_pdf_parse_name(rv, nm, sizeof(nm), NULL);
        if (strcmp(nm, "DeviceGray") == 0 || strcmp(nm, "G") == 0 || strcmp(nm, "CalGray") == 0) *out_comp = 1;
        else if (strcmp(nm, "DeviceRGB") == 0 || strcmp(nm, "RGB") == 0 || strcmp(nm, "CalRGB") == 0) *out_comp = 3;
        else if (strcmp(nm, "DeviceCMYK") == 0 || strcmp(nm, "CMYK") == 0) *out_comp = 4;
        else goto done;
        ok = true;
    } else if (rv.ptr[0] == '[') {
        NiroSpan ac = rv, el = {0};
        char kind[32] = {0};
        if (!niro_pdf_array_next(&ac, &el) || !niro_pdf_parse_name(el, kind, sizeof(kind), NULL)) goto done;
        if (strcmp(kind, "ICCBased") == 0) {
            NiroSpan icc_ref = {0}, icc_body = {0}, icc_dict = {0}, nv = {0};
            NiroBuf ib = {0}; niro_buf_init_heap(&ib, heap);
            int64_t n = 0;
            if (niro_pdf_array_next(&ac, &icc_ref) &&
                niro_core_resolve_val(doc, icc_ref, &ib, &icc_body) &&
                niro_core_read_stream(doc, icc_body, &icc_dict, NULL, NULL) &&
                niro_pdf_dict_get(icc_dict, "N", &nv) &&
                niro_pdf_parse_int(nv, &n, NULL) && (n == 1 || n == 3 || n == 4)) {
                *out_comp = (int)n;
                ok = true;
            }
            niro_buf_free(&ib);
        } else if (strcmp(kind, "Indexed") == 0 || strcmp(kind, "I") == 0) {
            NiroSpan base_v = {0}, hival_v = {0}, lookup_v = {0};
            int64_t hival = 0;
            if (niro_pdf_array_next(&ac, &base_v) &&
                niro_pdf_array_next(&ac, &hival_v) &&
                niro_pdf_array_next(&ac, &lookup_v) &&
                niro_pdf_parse_int(hival_v, &hival, NULL) && hival >= 0 && hival <= 255) {
                int bc = 3; bool bi = false; int bbc = 3; int bh = 0;
                NiroBuf bp = {0}; niro_buf_init_heap(&bp, heap);
                if (resolve_cs_comp(doc, base_v, heap, ic, &bc, &bi, &bbc, &bh, &bp) && !bi) {
                    NiroBuf lb = {0}; niro_buf_init_heap(&lb, heap);
                    NiroSpan lres = {0};
                    if (niro_core_resolve_val(doc, lookup_v, &lb, &lres)) {
                        lres = niro_pdf_skip_ws(lres);
                        if (lres.len > 0 && lres.ptr[0] == '(') ok = niro_pdf_parse_string(lres, out_pal, NULL);
                        else if (lres.len >= 2 && lres.ptr[0] == '<' && lres.ptr[1] != '<') ok = niro_pdf_parse_hex_string(lres, out_pal, NULL);
                        else {
                            NiroSpan ld = {0}, lr = {0};
                            if (niro_core_read_stream(doc, lres, &ld, &lr, NULL))
                                ok = niro_core_decompress_stream_z(doc, ld, lr, out_pal, ic);
                        }
                    }
                    niro_buf_free(&lb);
                    if (ok && out_pal->len >= (size_t)(hival + 1) * (size_t)bc) {
                        *out_comp = 1;
                        *out_indexed = true;
                        *out_base_comp = bc;
                        *out_hival = (int)hival;
                    } else ok = false;
                }
                niro_buf_free(&bp);
            }
        } else if (strcmp(kind, "Separation") == 0) {
            *out_comp = 1;
            ok = true;
        }
    }
done:
    niro_buf_free(&tmp);
    return ok;
}

static bool blit_image_data(NrCtx *ctx, int64_t iw, int64_t ih, int comp,
                            const uint8_t *rgb, bool is_indexed, int base_comp, int hival, const uint8_t *pal,
                            const uint8_t *sm_buf, int64_t sm_w, int64_t sm_h, bool is_photo) {
    NrGState *gs = &ctx->gs[ctx->gs_top];
    double det = gs->ctm.a * gs->ctm.d - gs->ctm.b * gs->ctm.c;
    if (fabs(det) <= 1e-8) return true;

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
    uint8_t tag_alpha = is_photo ? 254 : 255;

    for (int y = y0; y < y1; y++) {
        double py = (double)y + 0.5 - gs->ctm.f;
        for (int x = x0; x < x1; x++) {
            double px = (double)x + 0.5 - gs->ctm.e;
            double u = (px * gs->ctm.d - py * gs->ctm.c) * inv_det;
            double vv = (py * gs->ctm.a - px * gs->ctm.b) * inv_det;
            if (u < 0.0 || u >= 1.0 || vv < 0.0 || vv >= 1.0) continue;
            int sx = (int)(u * (double)iw);
            int sy = (int)((1.0 - vv) * (double)ih);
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
            int eff_comp = comp;
            if (is_indexed && pal) {
                int idx = sp[0];
                if (idx > hival) idx = hival;
                sp = pal + (size_t)idx * (size_t)base_comp;
                eff_comp = base_comp;
            }
            uint8_t r, g, b;
            if (eff_comp == 1) { r = g = b = sp[0]; }
            else if (eff_comp == 4) {
                NrColor c = nr_cmyk_to_rgb(sp[0] / 255.0, sp[1] / 255.0, sp[2] / 255.0, sp[3] / 255.0);
                r = c.r; g = c.g; b = c.b;
            } else { r = sp[0]; g = sp[1]; b = sp[2]; }
            nr_blend_px_clipped(ctx, x, y, r, g, b, (uint8_t)a, (a >= 200) ? tag_alpha : 255);
        }
    }
    return true;
}

static bool draw_image_dict_raw(NrCtx *ctx, NiroSpan dict, NiroSpan raw) {
    HANDLE heap = ctx->rs->ft_heap;
    NiroBuf dec = {0}, sm_ob = {0}, sm_dec = {0}, pal_buf = {0};
    niro_buf_init_heap(&dec, heap);
    niro_buf_init_heap(&sm_ob, heap);
    niro_buf_init_heap(&sm_dec, heap);
    niro_buf_init_heap(&pal_buf, heap);
    NiroSpan v = {0};
    uint8_t *jpeg_rgb = NULL;
    uint8_t *sm_jpeg = NULL;
    bool ok = false;

    int64_t iw = 0, ih = 0, bpc = 8;
    if (!((niro_pdf_dict_get(dict, "Width", &v) || niro_pdf_dict_get(dict, "W", &v)) &&
          niro_pdf_parse_int(v, &iw, NULL) && iw > 0 && iw <= 8192)) goto done;
    if (!((niro_pdf_dict_get(dict, "Height", &v) || niro_pdf_dict_get(dict, "H", &v)) &&
          niro_pdf_parse_int(v, &ih, NULL) && ih > 0 && ih <= 8192)) goto done;
    if (niro_pdf_dict_get(dict, "BitsPerComponent", &v) || niro_pdf_dict_get(dict, "BPC", &v))
        niro_pdf_parse_int(v, &bpc, NULL);
    bool is_stencil = false;
    bool invert_mask = false;
    if (niro_pdf_dict_get(dict, "Mask", &v)) goto done;
    if (niro_pdf_dict_get(dict, "ImageMask", &v) || niro_pdf_dict_get(dict, "IM", &v)) {
        v = niro_pdf_skip_ws(v);
        if (v.len >= 4 && memcmp(v.ptr, "true", 4) == 0) {
            is_stencil = true;
            NiroSpan decv = {0};
            if (niro_pdf_dict_get(dict, "Decode", &decv) || niro_pdf_dict_get(dict, "D", &decv)) {
                double dm[2] = {0, 1};
                if (nr_parse_num_array(ctx->doc, decv, heap, dm, 2) >= 2 && dm[0] > dm[1]) invert_mask = true;
            }
        }
    }

    NrGState *gs = &ctx->gs[ctx->gs_top];
    if (ctx->dry_run) {
        double p0x, p0y, p1x, p1y, p2x, p2y, p3x, p3y;
        nr_pt(gs->ctm, 0, 0, &p0x, &p0y); nr_pt(gs->ctm, 1, 0, &p1x, &p1y);
        nr_pt(gs->ctm, 0, 1, &p2x, &p2y); nr_pt(gs->ctm, 1, 1, &p3x, &p3y);
        nr_expand_ink(ctx, p0x, p0y, p1x, p1y);
        nr_expand_ink(ctx, p2x, p2y, p3x, p3y);
        ok = true;
        goto done;
    }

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
            } else goto done;
        }
    }

    char fname[32] = {0};
    bool has_filter = (niro_pdf_dict_get(dict, "Filter", &v) || niro_pdf_dict_get(dict, "F", &v)) &&
                      niro_pdf_parse_name(v, fname, sizeof(fname), NULL);
    int comp = 3, base_comp = 3, hival = 0;
    bool is_indexed = false;
    const uint8_t *rgb = NULL;
    bool is_photo = false;
    NiroBuf unpack_buf = {0};
    niro_buf_init_heap(&unpack_buf, heap);

    if (has_filter && (strcmp(fname, "DCTDecode") == 0 || strcmp(fname, "DCT") == 0) && !is_stencil) {
        jpeg_rgb = decode_jpeg_buf(raw, false, &iw, &ih, &comp);
        if (!jpeg_rgb) goto done;
        rgb = jpeg_rgb;
        is_photo = (comp >= 3);
    } else if ((!has_filter ||
                strcmp(fname, "FlateDecode") == 0 || strcmp(fname, "Fl") == 0 ||
                strcmp(fname, "LZWDecode") == 0 || strcmp(fname, "LZW") == 0 ||
                strcmp(fname, "CCITTFaxDecode") == 0 || strcmp(fname, "CCF") == 0 ||
                strcmp(fname, "ASCIIHexDecode") == 0 || strcmp(fname, "AHx") == 0 ||
                strcmp(fname, "ASCII85Decode") == 0 || strcmp(fname, "A85") == 0) &&
               (bpc == 1 || bpc == 2 || bpc == 4 || bpc == 8)) {
        if (is_stencil) {
            bpc = 1; comp = 1;
        } else {
            NiroSpan cs_v = {0};
            if (niro_pdf_dict_get(dict, "ColorSpace", &cs_v) || niro_pdf_dict_get(dict, "CS", &cs_v)) {
                if (!resolve_cs_comp(ctx->doc, cs_v, heap, ctx->rs->ic, &comp, &is_indexed, &base_comp, &hival, &pal_buf))
                    goto done;
            }
        }
        if (!niro_core_decompress_stream_z(ctx->doc, dict, raw, &dec, ctx->rs->ic)) goto done;

        if (bpc == 8) {
            if (dec.len < (size_t)iw * (size_t)ih * (size_t)comp) goto done;
            rgb = dec.data;
            is_photo = ((is_indexed ? base_comp : comp) >= 3 && iw >= 64 && ih >= 64);
        } else {
            /* Unpack 1/2/4-bit packed rows into 8-bit samples */
            int samples_per_row = (int)iw * comp;
            size_t row_bytes = (size_t)(((int64_t)samples_per_row * bpc + 7) / 8);
            if (dec.len < row_bytes * (size_t)ih) goto done;
            size_t out_sz = (size_t)iw * (size_t)ih * (size_t)comp;
            if (!niro_buf_reserve(&unpack_buf, out_sz)) goto done;
            int mask = (1 << (int)bpc) - 1;
            int scale_up = (is_indexed || is_stencil) ? 1 : (255 / mask);
            for (int64_t r = 0; r < ih; r++) {
                const uint8_t *srow = dec.data + (size_t)r * row_bytes;
                uint8_t *drow = unpack_buf.data + (size_t)r * (size_t)samples_per_row;
                for (int s = 0; s < samples_per_row; s++) {
                    int bit_off = s * (int)bpc;
                    int byte_i = bit_off >> 3;
                    int shift = 8 - (int)bpc - (bit_off & 7);
                    int val = (srow[byte_i] >> shift) & mask;
                    drow[s] = (uint8_t)(val * scale_up);
                }
            }
            unpack_buf.len = out_sz;
            if (is_stencil) {
                /* Render 1-bit stencil directly with current fill color & alpha */
                double det = gs->ctm.a * gs->ctm.d - gs->ctm.b * gs->ctm.c;
                if (fabs(det) > 1e-8) {
                    double p0x, p0y, p1x, p1y, p2x, p2y, p3x, p3y;
                    nr_pt(gs->ctm, 0, 0, &p0x, &p0y); nr_pt(gs->ctm, 1, 0, &p1x, &p1y);
                    nr_pt(gs->ctm, 0, 1, &p2x, &p2y); nr_pt(gs->ctm, 1, 1, &p3x, &p3y);
                    int x0 = (int)floor(fmin(fmin(p0x, p1x), fmin(p2x, p3x)));
                    int x1 = (int)ceil (fmax(fmax(p0x, p1x), fmax(p2x, p3x)));
                    int y0 = (int)floor(fmin(fmin(p0y, p1y), fmin(p2y, p3y)));
                    int y1 = (int)ceil (fmax(fmax(p0y, p1y), fmax(p2y, p3y)));
                    if (x0 < gs->clip_x0) x0 = gs->clip_x0; if (x1 > gs->clip_x1) x1 = gs->clip_x1;
                    if (y0 < gs->clip_y0) y0 = gs->clip_y0; if (y1 > gs->clip_y1) y1 = gs->clip_y1;
                    double inv_det = 1.0 / det;
                    for (int y = y0; y < y1; y++) {
                        double py = (double)y + 0.5 - gs->ctm.f;
                        for (int x = x0; x < x1; x++) {
                            double px = (double)x + 0.5 - gs->ctm.e;
                            double u = (px * gs->ctm.d - py * gs->ctm.c) * inv_det;
                            double vv = (py * gs->ctm.a - px * gs->ctm.b) * inv_det;
                            if (u < 0.0 || u >= 1.0 || vv < 0.0 || vv >= 1.0) continue;
                            int sx = (int)(u * (double)iw); if (sx >= iw) sx = (int)iw - 1;
                            int sy = (int)((1.0 - vv) * (double)ih); if (sy >= ih) sy = (int)ih - 1; if (sy < 0) sy = 0;
                            uint8_t bit = unpack_buf.data[(size_t)sy * (size_t)iw + (size_t)sx];
                            bool paint = invert_mask ? (bit != 0) : (bit == 0);
                            if (paint) nr_blend_px_clipped(ctx, x, y, gs->fill.r, gs->fill.g, gs->fill.b, gs->fill_alpha, 255);
                        }
                    }
                }
                ok = true;
                niro_buf_free(&unpack_buf);
                goto done;
            }
            rgb = unpack_buf.data;
        }
    } else {
        goto done;
    }

    ok = blit_image_data(ctx, iw, ih, comp, rgb, is_indexed, base_comp, hival, pal_buf.data,
                         sm_buf, sm_w, sm_h, is_photo);
    niro_buf_free(&unpack_buf);

done:
    free(sm_jpeg);
    free(jpeg_rgb);
    niro_buf_free(&pal_buf);
    niro_buf_free(&sm_dec);
    niro_buf_free(&sm_ob);
    niro_buf_free(&dec);
    return ok;
}

bool nr_draw_image_xobject(NrCtx *ctx, uint32_t xobj_num) {
    NiroBuf ob = {0}; niro_buf_init_heap(&ob, ctx->rs->ft_heap);
    NiroSpan body = {0}, dict = {0}, raw = {0};
    bool ok = false;
    if (niro_core_get_obj(ctx->doc, xobj_num, &ob, &body) &&
        niro_core_read_stream(ctx->doc, body, &dict, &raw, NULL)) {
        ok = draw_image_dict_raw(ctx, dict, raw);
    }
    niro_buf_free(&ob);
    return ok;
}

bool nr_draw_inline_image(NrCtx *ctx, NiroSpan dict, NiroSpan raw) {
    return draw_image_dict_raw(ctx, dict, raw);
}
