#include "render_internal.h"

static bool is_ws_byte(uint8_t c) {
    return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\f' || c == 0;
}

static bool parse_and_draw_inline_image(NrCtx *ctx, NiroSpan *s) {
    if (!ctx || !s || s->len < 4) return false;
    const uint8_t *p = s->ptr, *end = s->ptr + s->len;
    /* Find ID operator separating inline dict from image bytes */
    const uint8_t *id_pos = NULL;
    for (const uint8_t *q = p; q + 2 <= end; q++) {
        if (q[0] == 'I' && q[1] == 'D' &&
            (q == p || is_ws_byte(q[-1]) || q[-1] == '/' || q[-1] == ']') &&
            (q + 2 < end && is_ws_byte(q[2]))) {
            id_pos = q;
            break;
        }
    }
    if (!id_pos) return false;
    size_t dlen = (size_t)(id_pos - p);
    if (dlen > 4096) return false;

    const uint8_t *data_start = id_pos + 2;
    if (data_start < end && data_start[0] == '\r' && data_start + 1 < end && data_start[1] == '\n') {
        data_start += 2;
    } else if (data_start < end && is_ws_byte(data_start[0])) {
        data_start += 1;
    }

    /* Wrap inline dict entries in << ... >> for niro_pdf_dict_get */
    char dict_buf[4104];
    dict_buf[0] = '<'; dict_buf[1] = '<';
    memcpy(dict_buf + 2, p, dlen);
    dict_buf[2 + dlen] = '>'; dict_buf[3 + dlen] = '>';
    NiroSpan dict = { (const uint8_t *)dict_buf, dlen + 4 };

    /* Find EI marker; if uncompressed dims are known, jump past expected payload first */
    size_t start_off = 0;
    NiroSpan fv = {0};
    bool has_f = niro_pdf_dict_get(dict, "F", &fv) || niro_pdf_dict_get(dict, "Filter", &fv);
    if (!has_f) {
        int64_t iw = 0, ih = 0, bpc = 8;
        NiroSpan wv = {0}, hv = {0}, bv = {0}, csv = {0};
        if ((niro_pdf_dict_get(dict, "W", &wv) || niro_pdf_dict_get(dict, "Width", &wv)) && niro_pdf_parse_int(wv, &iw, NULL) &&
            (niro_pdf_dict_get(dict, "H", &hv) || niro_pdf_dict_get(dict, "Height", &hv)) && niro_pdf_parse_int(hv, &ih, NULL)) {
            if (niro_pdf_dict_get(dict, "BPC", &bv) || niro_pdf_dict_get(dict, "BitsPerComponent", &bv))
                niro_pdf_parse_int(bv, &bpc, NULL);
            int comp = 3;
            char csn[32] = {0};
            if ((niro_pdf_dict_get(dict, "CS", &csv) || niro_pdf_dict_get(dict, "ColorSpace", &csv)) &&
                niro_pdf_parse_name(csv, csn, sizeof(csn), NULL)) {
                if (strcmp(csn, "G") == 0 || strcmp(csn, "DeviceGray") == 0) comp = 1;
                else if (strcmp(csn, "CMYK") == 0 || strcmp(csn, "DeviceCMYK") == 0) comp = 4;
            }
            if (iw > 0 && ih > 0 && iw <= 8192 && ih <= 8192 && bpc == 8) {
                size_t exp_sz = (size_t)iw * (size_t)ih * (size_t)comp;
                if (data_start + exp_sz <= end) start_off = exp_sz;
            }
        }
    }

    const uint8_t *ei_pos = NULL;
    for (const uint8_t *q = data_start + start_off; q + 2 <= end; q++) {
        if (q[0] == 'E' && q[1] == 'I' &&
            (q == data_start || is_ws_byte(q[-1])) &&
            (q + 2 == end || is_ws_byte(q[2]))) {
            ei_pos = q;
            break;
        }
    }
    if (!ei_pos) return false;
    const uint8_t *data_end = ei_pos;
    if (data_end > data_start && is_ws_byte(data_end[-1])) {
        if (data_end - 2 >= data_start && data_end[-2] == '\r' && data_end[-1] == '\n') data_end -= 2;
        else data_end -= 1;
    }

    NiroSpan raw = { data_start, (size_t)(data_end - data_start) };
    s->ptr = ei_pos + 2;
    s->len = (size_t)(end - (ei_pos + 2));
    return nr_draw_inline_image(ctx, dict, raw);
}

static void exec_stream(NrCtx *ctx, const uint8_t *data, size_t len, const NrResMap *res, int depth) {
    if (depth > 8 || !data || len == 0 || ctx->bail) return;
    NiroSpan s = { data, len };
    PdfCsArg args[32];
    int argc = 0;
    const uint8_t *os = NULL;
    size_t olen = 0;

    while (!ctx->bail && pdf_cs_next_op(&s, args, 32, &argc, &os, &olen)) {
        NrGState *gs = &ctx->gs[ctx->gs_top];

        /* Inline images (BI ... ID <raw> EI) */
        if (olen == 2 && os[0] == 'B' && os[1] == 'I') {
            if (!parse_and_draw_inline_image(ctx, &s)) { ctx->bail = true; break; }
            argc = 0;
            continue;
        }

        if (olen == 2 && os[0] == 's' && os[1] == 'h' && argc >= 1 && args[argc-1].kind == 1) {
            char shname[32] = {0};
            uint32_t shobj = 0;
            if (niro_pdf_parse_name(args[argc-1].span, shname, sizeof(shname), NULL)) {
                shobj = nr_find_res(res->shadings, res->shading_cnt, shname);
            }
            if (shobj == 0 || !nr_draw_shading(ctx, shobj)) { ctx->bail = true; break; }
        } else if (olen == 1 && os[0] == 'q') {
            if (ctx->gs_top < NR_MAX_GS_STACK - 1) {
                ctx->gs[ctx->gs_top + 1] = ctx->gs[ctx->gs_top];
                ctx->gs[ctx->gs_top + 1].owns_clip_mask = false;
                ctx->gs_top++;
            }
        } else if (olen == 1 && os[0] == 'Q') {
            if (ctx->gs_top > 0) {
                nr_free_gs_clip(ctx, &ctx->gs[ctx->gs_top]);
                ctx->gs_top--;
            }
        } else if (olen == 2 && os[0] == 'c' && os[1] == 'm' && argc >= 6) {
            NrMat m = { args[argc-6].num, args[argc-5].num, args[argc-4].num, args[argc-3].num, args[argc-2].num, args[argc-1].num };
            gs->ctm = nr_mul(m, gs->ctm);
        } else if (olen == 2 && os[0] == 'g' && os[1] == 's' && argc >= 1 && args[argc-1].kind == 1) {
            char gname[32] = {0};
            if (niro_pdf_parse_name(args[argc-1].span, gname, sizeof(gname), NULL)) {
                uint32_t gobj = nr_find_res(res->gs, res->gs_cnt, gname);
                if (gobj > 0 && !nr_apply_extgstate(ctx->doc, gobj, ctx->rs->ft_heap, gs)) { ctx->bail = true; break; }
            }
        } else if (olen == 1 && os[0] == 'w' && argc >= 1) {
            gs->line_width = args[argc-1].num;
        } else if (olen == 1 && os[0] == 'J' && argc >= 1) {
            int cap = (int)lround(args[argc-1].num);
            gs->line_cap = (uint8_t)((cap >= 0 && cap <= 2) ? cap : 0);
        } else if (olen == 1 && os[0] == 'j' && argc >= 1) {
            int join = (int)lround(args[argc-1].num);
            gs->line_join = (uint8_t)((join >= 0 && join <= 2) ? join : 0);
        } else if (olen == 1 && os[0] == 'M' && argc >= 1) {
            if (args[argc-1].num > 0.0) gs->miter_limit = (float)args[argc-1].num;
        } else if (olen == 1 && os[0] == 'd' && argc >= 2 && args[argc-2].kind == 4) {
            NiroSpan ac = args[argc-2].span, el = {0};
            uint8_t cnt = 0;
            while (cnt < 8 && niro_pdf_array_next(&ac, &el)) {
                double dv = 0.0;
                if (!niro_pdf_parse_number(el, &dv, NULL)) break;
                gs->dash_arr[cnt++] = (float)(dv > 0.0 ? dv : 0.0);
            }
            gs->dash_cnt = cnt;
            gs->dash_phase = (float)args[argc-1].num;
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
            gs->fill = nr_cmyk_to_rgb(args[argc-4].num, args[argc-3].num, args[argc-2].num, args[argc-1].num);
        } else if (olen == 1 && os[0] == 'K' && argc >= 4) {
            gs->stroke = nr_cmyk_to_rgb(args[argc-4].num, args[argc-3].num, args[argc-2].num, args[argc-1].num);
        } else if ((olen == 2 && os[0] == 's' && os[1] == 'c') || (olen == 3 && os[0] == 's' && os[1] == 'c' && os[2] == 'n')) {
            if (argc == 1 && args[0].kind == 0) {
                uint8_t v = (uint8_t)lround(fmax(0.0, fmin(1.0, args[0].num)) * 255.0);
                gs->fill = (NrColor){ v, v, v };
            } else if (argc >= 3 && args[argc-1].kind == 0) {
                if (argc >= 4) gs->fill = nr_cmyk_to_rgb(args[argc-4].num, args[argc-3].num, args[argc-2].num, args[argc-1].num);
                else {
                    gs->fill.r = (uint8_t)lround(fmax(0.0, fmin(1.0, args[argc-3].num)) * 255.0);
                    gs->fill.g = (uint8_t)lround(fmax(0.0, fmin(1.0, args[argc-2].num)) * 255.0);
                    gs->fill.b = (uint8_t)lround(fmax(0.0, fmin(1.0, args[argc-1].num)) * 255.0);
                }
            } else if (argc > 0 && args[argc-1].kind == 1) { ctx->bail = true; break; }
        } else if ((olen == 2 && os[0] == 'S' && os[1] == 'C') || (olen == 3 && os[0] == 'S' && os[1] == 'C' && os[2] == 'N')) {
            if (argc == 1 && args[0].kind == 0) {
                uint8_t v = (uint8_t)lround(fmax(0.0, fmin(1.0, args[0].num)) * 255.0);
                gs->stroke = (NrColor){ v, v, v };
            } else if (argc >= 3 && args[argc-1].kind == 0) {
                if (argc >= 4) gs->stroke = nr_cmyk_to_rgb(args[argc-4].num, args[argc-3].num, args[argc-2].num, args[argc-1].num);
                else {
                    gs->stroke.r = (uint8_t)lround(fmax(0.0, fmin(1.0, args[argc-3].num)) * 255.0);
                    gs->stroke.g = (uint8_t)lround(fmax(0.0, fmin(1.0, args[argc-2].num)) * 255.0);
                    gs->stroke.b = (uint8_t)lround(fmax(0.0, fmin(1.0, args[argc-1].num)) * 255.0);
                }
            } else if (argc > 0 && args[argc-1].kind == 1) { ctx->bail = true; break; }
        } else if (olen == 2 && os[0] == 'r' && os[1] == 'e' && argc >= 4) {
            double rx = args[argc-4].num, ry = args[argc-3].num, rw = args[argc-2].num, rh = args[argc-1].num;
            nr_path_moveto(ctx, rx, ry);
            nr_path_lineto(ctx, rx + rw, ry);
            nr_path_lineto(ctx, rx + rw, ry + rh);
            nr_path_lineto(ctx, rx, ry + rh);
            nr_path_close(ctx);
        } else if (olen == 1 && os[0] == 'm' && argc >= 2) {
            nr_path_moveto(ctx, args[argc-2].num, args[argc-1].num);
        } else if (olen == 1 && os[0] == 'l' && argc >= 2) {
            nr_path_lineto(ctx, args[argc-2].num, args[argc-1].num);
        } else if (olen == 1 && os[0] == 'c' && argc >= 6) {
            nr_path_curveto(ctx, args[argc-6].num, args[argc-5].num, args[argc-4].num, args[argc-3].num, args[argc-2].num, args[argc-1].num);
        } else if (olen == 1 && os[0] == 'v' && argc >= 4 && ctx->path_cnt > 0) {
            nr_path_curveto(ctx, ctx->last_pdf_x, ctx->last_pdf_y,
                         args[argc-4].num, args[argc-3].num, args[argc-2].num, args[argc-1].num);
        } else if (olen == 1 && os[0] == 'y' && argc >= 4) {
            nr_path_curveto(ctx, args[argc-4].num, args[argc-3].num, args[argc-2].num, args[argc-1].num, args[argc-2].num, args[argc-1].num);
        } else if (olen == 1 && os[0] == 'h') {
            nr_path_close(ctx);
        } else if (olen == 1 && os[0] == 'W') {
            ctx->clip_pending = true; ctx->clip_evenodd = false;
        } else if (olen == 2 && os[0] == 'W' && os[1] == '*') {
            ctx->clip_pending = true; ctx->clip_evenodd = true;
        } else if (olen == 1 && (os[0] == 'f' || os[0] == 'F' || os[0] == 'S' || os[0] == 's' || os[0] == 'B' || os[0] == 'b' || os[0] == 'n')) {
            if (ctx->clip_pending) {
                nr_apply_clip_path(ctx, ctx->clip_evenodd);
                ctx->clip_pending = false;
            }
            if (os[0] == 'f' || os[0] == 'F') nr_fill_current_path(ctx, false);
            else if (os[0] == 'S') nr_stroke_current_path(ctx);
            else if (os[0] == 's') { nr_path_close(ctx); nr_stroke_current_path(ctx); }
            else if (os[0] == 'B') { nr_fill_current_path(ctx, false); nr_stroke_current_path(ctx); }
            else if (os[0] == 'b') { nr_path_close(ctx); nr_fill_current_path(ctx, false); nr_stroke_current_path(ctx); }
            nr_path_clear(ctx);
        } else if (olen == 2 && os[0] == 'f' && os[1] == '*') {
            if (ctx->clip_pending) { nr_apply_clip_path(ctx, ctx->clip_evenodd); ctx->clip_pending = false; }
            nr_fill_current_path(ctx, true);
            nr_path_clear(ctx);
        } else if (olen == 2 && os[0] == 'B' && os[1] == '*') {
            if (ctx->clip_pending) { nr_apply_clip_path(ctx, ctx->clip_evenodd); ctx->clip_pending = false; }
            nr_fill_current_path(ctx, true); nr_stroke_current_path(ctx);
            nr_path_clear(ctx);
        } else if (olen == 2 && os[0] == 'b' && os[1] == '*') {
            if (ctx->clip_pending) { nr_apply_clip_path(ctx, ctx->clip_evenodd); ctx->clip_pending = false; }
            nr_path_close(ctx); nr_fill_current_path(ctx, true); nr_stroke_current_path(ctx);
            nr_path_clear(ctx);
        } else if (olen == 2 && os[0] == 'B' && os[1] == 'T') {
            ctx->tm = nr_id(); ctx->tlm = nr_id();
        } else if (olen == 2 && os[0] == 'E' && os[1] == 'T') {
            /* end text */
        } else if (olen == 2 && os[0] == 'T' && os[1] == 'f' && argc >= 2 && args[argc-2].kind == 1) {
            char fname[32] = {0};
            if (niro_pdf_parse_name(args[argc-2].span, fname, sizeof(fname), NULL)) {
                uint32_t fobj = nr_find_res(res->fonts, res->font_cnt, fname);
                gs->font = fobj ? niro_font_cache_get_ex(&ctx->rs->font_cache, ctx->doc, fobj, !ctx->dry_run, ctx->rs->ic) : NULL;
                if (gs->font && gs->font->is_type3) { ctx->bail = true; break; }
                gs->ft_slot = (gs->font && !ctx->dry_run) ? nr_get_ft_face(ctx->rs, ctx->doc, gs->font) : NULL;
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
            if (ok) nr_render_pdf_bytes(ctx, ctx->rs->str_buf.data, ctx->rs->str_buf.len);
        } else if (olen == 2 && os[0] == 'T' && os[1] == 'J' && argc >= 1 && args[argc-1].kind == 4) {
            NiroSpan ac = args[argc-1].span, elem = {0};
            while (!ctx->bail && niro_pdf_array_next(&ac, &elem)) {
                elem = niro_pdf_skip_ws(elem);
                if (elem.len == 0) continue;
                if (elem.ptr[0] == '(') {
                    if (niro_pdf_parse_string(elem, &ctx->rs->str_buf, NULL))
                        nr_render_pdf_bytes(ctx, ctx->rs->str_buf.data, ctx->rs->str_buf.len);
                } else if (elem.ptr[0] == '<') {
                    if (niro_pdf_parse_hex_string(elem, &ctx->rs->str_buf, NULL))
                        nr_render_pdf_bytes(ctx, ctx->rs->str_buf.data, ctx->rs->str_buf.len);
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
            if (ok) nr_render_pdf_bytes(ctx, ctx->rs->str_buf.data, ctx->rs->str_buf.len);
        } else if (olen == 1 && os[0] == '"' && argc >= 3) {
            gs->word_space = args[argc-3].num;
            gs->char_space = args[argc-2].num;
            ctx->tlm = nr_mul((NrMat){ 1, 0, 0, 1, 0, -gs->leading }, ctx->tlm);
            ctx->tm = ctx->tlm;
            bool ok = false;
            if (args[argc-1].kind == 2) ok = niro_pdf_parse_string(args[argc-1].span, &ctx->rs->str_buf, NULL);
            else if (args[argc-1].kind == 3) ok = niro_pdf_parse_hex_string(args[argc-1].span, &ctx->rs->str_buf, NULL);
            if (ok) nr_render_pdf_bytes(ctx, ctx->rs->str_buf.data, ctx->rs->str_buf.len);
        } else if (olen == 2 && os[0] == 'D' && os[1] == 'o' && argc >= 1 && args[argc-1].kind == 1) {
            char xname[32] = {0};
            if (niro_pdf_parse_name(args[argc-1].span, xname, sizeof(xname), NULL)) {
                uint32_t xobj = nr_find_res(res->xobjs, res->xobj_cnt, xname);
                if (xobj > 0) {
                    NiroBuf xb = {0}, xd = {0}, xrb = {0};
                    NiroSpan body = {0}, dict = {0}, raw = {0}, sub = {0};
                    char sname[32] = {0};
                    if (niro_core_get_obj(ctx->doc, xobj, &xb, &body) &&
                        niro_core_read_stream(ctx->doc, body, &dict, &raw, NULL) &&
                        niro_pdf_dict_get(dict, "Subtype", &sub) &&
                        niro_pdf_parse_name(sub, sname, sizeof(sname), NULL)) {
                        if (strcmp(sname, "Image") == 0) {
                            if (!nr_draw_image_xobject(ctx, xobj)) ctx->bail = true;
                        } else if (strcmp(sname, "Form") == 0) {
                            if (niro_core_decompress_stream(ctx->doc, dict, raw, &xd)) {
                                if (ctx->gs_top < NR_MAX_GS_STACK - 1) {
                                    ctx->gs[ctx->gs_top + 1] = ctx->gs[ctx->gs_top];
                                    ctx->gs[ctx->gs_top + 1].owns_clip_mask = false;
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
                                /* Clip Form XObject to its /BBox per PDF 1.7 §8.10.2 */
                                NiroSpan bbv = {0};
                                if (!ctx->dry_run && niro_pdf_dict_get(dict, "BBox", &bbv)) {
                                    double bb[4] = {0};
                                    if (nr_parse_num_array(ctx->doc, bbv, ctx->rs->ft_heap, bb, 4) == 4 &&
                                        bb[2] > bb[0] && bb[3] > bb[1]) {
                                        NrGState *fgs = &ctx->gs[ctx->gs_top];
                                        double tx0, ty0, tx1, ty1, tx2, ty2, tx3, ty3;
                                        nr_pt(fgs->ctm, bb[0], bb[1], &tx0, &ty0);
                                        nr_pt(fgs->ctm, bb[2], bb[1], &tx1, &ty1);
                                        nr_pt(fgs->ctm, bb[2], bb[3], &tx2, &ty2);
                                        nr_pt(fgs->ctm, bb[0], bb[3], &tx3, &ty3);
                                        int cx0 = (int)floor(fmin(fmin(tx0, tx1), fmin(tx2, tx3)));
                                        int cy0 = (int)floor(fmin(fmin(ty0, ty1), fmin(ty2, ty3)));
                                        int cx1 = (int)ceil (fmax(fmax(tx0, tx1), fmax(tx2, tx3)));
                                        int cy1 = (int)ceil (fmax(fmax(ty0, ty1), fmax(ty2, ty3)));
                                        if (cx0 > fgs->clip_x0) fgs->clip_x0 = cx0;
                                        if (cy0 > fgs->clip_y0) fgs->clip_y0 = cy0;
                                        if (cx1 < fgs->clip_x1) fgs->clip_x1 = cx1;
                                        if (cy1 < fgs->clip_y1) fgs->clip_y1 = cy1;
                                    }
                                }
                                NrResMap f_res = *res;
                                NiroSpan rv = {0}, rd = {0};
                                if (niro_pdf_dict_get(dict, "Resources", &rv) && niro_core_resolve_val(ctx->doc, rv, &xrb, &rd)) {
                                    nr_merge_res(ctx->doc, rd, &f_res);
                                }
                                exec_stream(ctx, xd.data, xd.len, &f_res, depth + 1);
                                if (ctx->gs_top > 0) {
                                    nr_free_gs_clip(ctx, &ctx->gs[ctx->gs_top]);
                                    ctx->gs_top--;
                                }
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
            if (niro_pdf_dict_get(sdict, "Matrix", &mv)) nr_parse_num_array(ctx->doc, mv, heap, fm_arr, 6);
            NrMat fm = { fm_arr[0], fm_arr[1], fm_arr[2], fm_arr[3], fm_arr[4], fm_arr[5] };
            double bbox[4] = {0, 0, rw, rh};
            NiroSpan bbv = {0};
            if (niro_pdf_dict_get(sdict, "BBox", &bbv)) nr_parse_num_array(ctx->doc, bbv, heap, bbox, 4);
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
                ctx->gs[ctx->gs_top + 1].owns_clip_mask = false;
                ctx->gs_top++;
                ctx->gs[ctx->gs_top].ctm = nr_mul(nr_mul(fm, fit), ctx->gs[ctx->gs_top].ctm);
                NrResMap a_res = *page_res;
                NiroSpan rsv = {0}, rsd = {0};
                if (niro_pdf_dict_get(sdict, "Resources", &rsv) && niro_core_resolve_val(ctx->doc, rsv, &rb, &rsd)) {
                    nr_merge_res(ctx->doc, rsd, &a_res);
                }
                exec_stream(ctx, xd.data, xd.len, &a_res, 1);
                nr_free_gs_clip(ctx, &ctx->gs[ctx->gs_top]);
                ctx->gs_top--;
            }
            niro_buf_free(&sb2);
            continue;
        }

        niro_buf_reset(&xd);
        if (!niro_core_decompress_stream_z(ctx->doc, sdict, sraw, &xd, ctx->rs->ic)) continue;

        double fm_arr[6] = {1, 0, 0, 1, 0, 0};
        NiroSpan mv = {0};
        if (niro_pdf_dict_get(sdict, "Matrix", &mv)) nr_parse_num_array(ctx->doc, mv, heap, fm_arr, 6);
        NrMat fm = { fm_arr[0], fm_arr[1], fm_arr[2], fm_arr[3], fm_arr[4], fm_arr[5] };
        double bbox[4] = {0, 0, rw, rh};
        NiroSpan bbv = {0};
        if (niro_pdf_dict_get(sdict, "BBox", &bbv)) nr_parse_num_array(ctx->doc, bbv, heap, bbox, 4);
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
            ctx->gs[ctx->gs_top + 1].owns_clip_mask = false;
            ctx->gs_top++;
            ctx->gs[ctx->gs_top].ctm = nr_mul(nr_mul(fm, fit), ctx->gs[ctx->gs_top].ctm);
            NrResMap a_res = *page_res;
            NiroSpan rsv = {0}, rsd = {0};
            if (niro_pdf_dict_get(sdict, "Resources", &rsv) && niro_core_resolve_val(ctx->doc, rsv, &rb, &rsd)) {
                nr_merge_res(ctx->doc, rsd, &a_res);
            }
            exec_stream(ctx, xd.data, xd.len, &a_res, 1);
            nr_free_gs_clip(ctx, &ctx->gs[ctx->gs_top]);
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
    if (!nr_ensure_ft_ready(rs)) return NIRO_RENDER_NEEDS_FALLBACK;
    NiroPageInfo pi;
    if (!niro_core_get_page_info(doc, page_index, &pi)) return NIRO_RENDER_NEEDS_FALLBACK;

    bool unsupported = false;
    if (!niro_core_get_page_contents_z(doc, page_index, &rs->content_buf, &rs->tmp_buf, &unsupported, rs->ic) || unsupported) {
        return NIRO_RENDER_NEEDS_FALLBACK;
    }

    NiroSpan res_dict = {0};
    niro_core_get_page_resources(doc, page_index, &rs->res_buf, &res_dict);
    NrResMap res;
    nr_parse_res(doc, res_dict, &res);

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
    ctx.gs[0].miter_limit = 10.0f;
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
        nr_fill_span_bgra(bits, buf_w, buf_h, origin_x, px1, y, 255, 255, 255, 255);
    }

    if (rs->content_buf.len > 0) {
        exec_stream(&ctx, rs->content_buf.data, rs->content_buf.len, &res, 0);
    }
    if (!ctx.bail) render_page_annotations(&ctx, &res);
    for (int i = ctx.gs_top; i >= 0; i--) nr_free_gs_clip(&ctx, &ctx.gs[i]);
    nr_path_free(&ctx);
    return ctx.bail ? NIRO_RENDER_NEEDS_FALLBACK : NIRO_RENDER_OK;
}

NiroRenderStatus niro_render_compute_ink_bbox(
    NiroRenderState *rs,
    const NiroCoreDoc *doc,
    int32_t page_index,
    NiroRectF *out_ink)
{
    if (!rs || !doc || !out_ink) return NIRO_RENDER_NEEDS_FALLBACK;
    if (!nr_ensure_ft_ready(rs)) return NIRO_RENDER_NEEDS_FALLBACK;
    NiroPageInfo pi;
    if (!niro_core_get_page_info(doc, page_index, &pi)) return NIRO_RENDER_NEEDS_FALLBACK;

    bool unsupported = false;
    if (!niro_core_get_page_contents_z(doc, page_index, &rs->content_buf, &rs->tmp_buf, &unsupported, rs->ic) || unsupported) {
        return NIRO_RENDER_NEEDS_FALLBACK;
    }
    NiroSpan res_dict = {0};
    niro_core_get_page_resources(doc, page_index, &rs->res_buf, &res_dict);
    NrResMap res;
    nr_parse_res(doc, res_dict, &res);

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
    ctx.gs[0].miter_limit = 10.0f;
    ctx.gs[0].line_width = 1.0;
    ctx.gs[0].horiz_scale = 1.0;
    ctx.tm = nr_id();
    ctx.tlm = nr_id();

    if (rs->content_buf.len > 0) {
        exec_stream(&ctx, rs->content_buf.data, rs->content_buf.len, &res, 0);
    }
    if (!ctx.bail) render_page_annotations(&ctx, &res);
    for (int i = ctx.gs_top; i >= 0; i--) nr_free_gs_clip(&ctx, &ctx.gs[i]);
    nr_path_free(&ctx);
    if (ctx.bail || !ctx.has_ink) return NIRO_RENDER_NEEDS_FALLBACK;
    *out_ink = ctx.ink;
    return NIRO_RENDER_OK;
}
