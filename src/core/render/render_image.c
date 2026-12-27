#include "render_internal.h"
#include "jpeglib.h"
#include <setjmp.h>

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

bool nr_draw_image_xobject(NrCtx *ctx, uint32_t xobj_num) {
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
        nr_expand_ink(ctx, p0x, p0y, p1x, p1y);
        nr_expand_ink(ctx, p2x, p2y, p3x, p3y);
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
                    NrColor c = nr_cmyk_to_rgb(sp[0] / 255.0, sp[1] / 255.0, sp[2] / 255.0, sp[3] / 255.0);
                    r = c.r; g = c.g; b = c.b;
                } else { r = sp[0]; g = sp[1]; b = sp[2]; }
                nr_blend_px_bgra(ctx->bits, ctx->buf_w, ctx->buf_h, x, y, r, g, b, (uint8_t)a);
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

