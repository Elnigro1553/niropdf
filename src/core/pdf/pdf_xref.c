#include "niro_core_internal.h"

/* --- XRef parsing (classic + PDF 1.5+ /Type /XRef streams) --- */

static bool grow_xref(NiroCoreDoc *doc, uint32_t min_count) {
    if (min_count <= doc->xref_count) return true;
    if (min_count > 4000000u) return false; /* sanity cap: 32 MB */
    uint32_t ncap = doc->xref_count ? doc->xref_count : 1024;
    while (ncap < min_count) {
        if (ncap > 2000000u) { ncap = min_count; break; }
        ncap *= 2;
    }
    if (ncap < min_count) ncap = min_count;
    uint64_t *nx = (uint64_t *)realloc(doc->xref, (size_t)ncap * sizeof(uint64_t));
    if (!nx) return false;
    memset(nx + doc->xref_count, 0, (size_t)(ncap - doc->xref_count) * sizeof(uint64_t));
    doc->xref = nx;
    doc->xref_count = ncap;
    return true;
}

static uint64_t read_be_uint(const uint8_t *p, int width) {
    uint64_t v = 0;
    for (int i = 0; i < width; i++) v = (v << 8) | (uint64_t)p[i];
    return v;
}

bool niro_xref_extract_stream(NiroSpan obj_body, const uint8_t *file_base, size_t file_size,
                                         NiroSpan *out_dict, NiroSpan *out_raw) {
    NiroSpan p = niro_pdf_skip_ws(obj_body);
    if (p.len < 4 || p.ptr[0] != '<' || p.ptr[1] != '<') return false;
    NiroSpan dict_end = niro_pdf_skip_value(p);
    NiroSpan dict = { p.ptr, (size_t)(dict_end.ptr - p.ptr) };
    if (out_dict) *out_dict = dict;

    NiroSpan after = niro_pdf_skip_ws(dict_end);
    if (after.len < 6 || memcmp(after.ptr, "stream", 6) != 0) return false;
    after.ptr += 6; after.len -= 6;
    if (after.len > 0 && after.ptr[0] == '\r') { after.ptr++; after.len--; }
    if (after.len > 0 && after.ptr[0] == '\n') { after.ptr++; after.len--; }

    /* Find stream length: direct integer preferred; otherwise scan for endstream */
    NiroSpan len_val = {0};
    int64_t slen = -1;
    if (niro_pdf_dict_get(dict, "Length", &len_val)) {
        uint32_t tmp_o = 0, tmp_g = 0;
        if (!niro_pdf_parse_ref(len_val, &tmp_o, &tmp_g, NULL)) {
            niro_pdf_parse_int(len_val, &slen, NULL);
        }
    }
    if (slen >= 0 && (size_t)slen <= after.len) {
        if (out_raw) { out_raw->ptr = after.ptr; out_raw->len = (size_t)slen; }
        return true;
    }

    /* Fallback: locate "endstream" inside remaining bytes */
    (void)file_base; (void)file_size;
    for (size_t i = 0; i + 9 <= after.len; i++) {
        if (after.ptr[i] == 'e' && memcmp(after.ptr + i, "endstream", 9) == 0) {
            size_t rlen = i;
            if (rlen > 0 && after.ptr[rlen - 1] == '\n') rlen--;
            if (rlen > 0 && after.ptr[rlen - 1] == '\r') rlen--;
            if (out_raw) { out_raw->ptr = after.ptr; out_raw->len = rlen; }
            return true;
        }
    }
    return false;
}

static bool get_raw_obj_body_at_offset(const NiroCoreDoc *doc, uint64_t off, NiroSpan *out_body) {
    if (!doc || !doc->base || off >= doc->file_size) return false;
    NiroSpan s = { doc->base + off, doc->file_size - (size_t)off };
    NiroSpan r = s;
    int64_t num = 0, gen = 0;
    if (!niro_pdf_parse_int(s, &num, &r)) return false;
    if (!niro_pdf_parse_int(r, &gen, &r)) return false;
    r = niro_pdf_skip_ws(r);
    if (r.len < 3 || memcmp(r.ptr, "obj", 3) != 0) return false;
    r.ptr += 3; r.len -= 3;
    r = niro_pdf_skip_ws(r);

    /* Find matching endobj, skipping any stream payload length if direct */
    NiroSpan body_start = r;
    if (r.len >= 2 && r.ptr[0] == '<' && r.ptr[1] == '<') {
        NiroSpan d_end = niro_pdf_skip_value(r);
        NiroSpan after = niro_pdf_skip_ws(d_end);
        if (after.len >= 6 && memcmp(after.ptr, "stream", 6) == 0) {
            /* Stream object: locate endobj after stream */
            NiroSpan st_raw = {0};
            if (niro_xref_extract_stream((NiroSpan){ r.ptr, r.len }, doc->base, doc->file_size, NULL, &st_raw)) {
                size_t dist = (size_t)((st_raw.ptr + st_raw.len) - body_start.ptr);
                if (dist <= body_start.len) {
                    const uint8_t *sr = body_start.ptr + dist;
                    size_t sl = body_start.len - dist;
                    for (size_t i = 0; i + 6 <= sl; i++) {
                        if (sr[i] == 'e' && memcmp(sr + i, "endobj", 6) == 0) {
                            if (out_body) { out_body->ptr = body_start.ptr; out_body->len = dist + i; }
                            return true;
                        }
                    }
                    if (out_body) { out_body->ptr = body_start.ptr; out_body->len = dist; }
                    return true;
                }
            }
        }
    }

    NiroSpan v_end = niro_pdf_skip_value(body_start);
    if (out_body) {
        out_body->ptr = body_start.ptr;
        out_body->len = (size_t)(v_end.ptr - body_start.ptr);
    }
    return true;
}

static void parse_decode_parms(NiroSpan dict, int *pred, int *cols, int *colors, int *bpc) {
    *pred = 1; *cols = 1; *colors = 1; *bpc = 8;
    NiroSpan dp = {0};
    if (!niro_pdf_dict_get(dict, "DecodeParms", &dp)) return;
    dp = niro_pdf_skip_ws(dp);
    if (dp.len > 0 && dp.ptr[0] == '[') {
        NiroSpan elem = {0};
        if (niro_pdf_array_next(&dp, &elem)) dp = elem;
    }
    int64_t v = 0;
    NiroSpan nv = {0};
    if (niro_pdf_dict_get(dp, "Predictor", &nv) && niro_pdf_parse_int(nv, &v, NULL)) *pred = (int)v;
    if (niro_pdf_dict_get(dp, "Columns", &nv) && niro_pdf_parse_int(nv, &v, NULL))   *cols = (int)v;
    if (niro_pdf_dict_get(dp, "Colors", &nv) && niro_pdf_parse_int(nv, &v, NULL))    *colors = (int)v;
    if (niro_pdf_dict_get(dp, "BitsPerComponent", &nv) && niro_pdf_parse_int(nv, &v, NULL)) *bpc = (int)v;
}

bool niro_xref_parse_stream(NiroCoreDoc *doc, uint64_t offset, int depth) {
    if (depth > 32 || offset >= doc->file_size) return false;
    NiroSpan body = {0};
    if (!get_raw_obj_body_at_offset(doc, offset, &body)) return false;

    NiroSpan dict = {0}, raw = {0};
    if (!niro_xref_extract_stream(body, doc->base, doc->file_size, &dict, &raw)) return false;

    NiroSpan tv = {0};
    char tname[32] = {0};
    if (!niro_pdf_dict_get(dict, "Type", &tv) || !niro_pdf_parse_name(tv, tname, sizeof(tname), NULL) ||
        strcmp(tname, "XRef") != 0)
        return false;

    if (depth == 0) {
        if (niro_pdf_dict_get(dict, "Encrypt", &tv)) doc->is_encrypted = true;
        uint32_t robj = 0, rgen = 0;
        if (niro_pdf_dict_get(dict, "Root", &tv) && niro_pdf_parse_ref(tv, &robj, &rgen, NULL))
            doc->root_obj = robj;
    }

    int64_t size_val = 0;
    if (!niro_pdf_dict_get(dict, "Size", &tv) || !niro_pdf_parse_int(tv, &size_val, NULL) || size_val <= 0)
        return false;
    if (!grow_xref(doc, (uint32_t)size_val)) return false;

    NiroSpan w_arr = {0};
    if (!niro_pdf_dict_get(dict, "W", &w_arr)) return false;
    int w[3] = {0, 0, 0};
    NiroSpan wc = w_arr;
    for (int i = 0; i < 3; i++) {
        NiroSpan elem = {0}; int64_t wi = 0;
        if (!niro_pdf_array_next(&wc, &elem) || !niro_pdf_parse_int(elem, &wi, NULL) || wi < 0 || wi > 8)
            return false;
        w[i] = (int)wi;
    }
    int entry_sz = w[0] + w[1] + w[2];
    if (entry_sz <= 0) return false;

    /* Decompress XRef stream */
    NiroBuf dec = {0};
    NiroSpan flt = {0};
    bool compressed = false;
    if (niro_pdf_dict_get(dict, "Filter", &flt)) {
        char fname[64] = {0};
        if (niro_pdf_parse_name(flt, fname, sizeof(fname), NULL) &&
            (strcmp(fname, "FlateDecode") == 0 || strcmp(fname, "Fl") == 0)) {
            if (!niro_stream_inflate_z(raw.ptr, raw.len, &dec, NULL)) { niro_buf_free(&dec); return false; }
            int pred = 1, cols = 1, colors = 1, bpc = 8;
            parse_decode_parms(dict, &pred, &cols, &colors, &bpc);
            if (!niro_stream_apply_predictor(&dec, pred, cols, colors, bpc)) { niro_buf_free(&dec); return false; }
            compressed = true;
        }
    }
    const uint8_t *xdata = compressed ? dec.data : raw.ptr;
    size_t xlen = compressed ? dec.len : raw.len;

    /* Parse /Index [first count ...] or default [0 Size] */
    uint32_t ranges[128][2];
    int rcount = 0;
    NiroSpan idx_arr = {0};
    if (niro_pdf_dict_get(dict, "Index", &idx_arr)) {
        NiroSpan ic = idx_arr;
        while (rcount < 128) {
            NiroSpan e0 = {0}, e1 = {0};
            int64_t first = 0, cnt = 0;
            if (!niro_pdf_array_next(&ic, &e0) || !niro_pdf_array_next(&ic, &e1)) break;
            if (!niro_pdf_parse_int(e0, &first, NULL) || !niro_pdf_parse_int(e1, &cnt, NULL)) break;
            if (first < 0 || cnt < 0) continue;
            ranges[rcount][0] = (uint32_t)first;
            ranges[rcount][1] = (uint32_t)cnt;
            rcount++;
        }
    }
    if (rcount == 0) {
        ranges[0][0] = 0;
        ranges[0][1] = (uint32_t)size_val;
        rcount = 1;
    }

    size_t pos = 0;
    for (int ri = 0; ri < rcount; ri++) {
        uint32_t first = ranges[ri][0];
        uint32_t cnt = ranges[ri][1];
        if (!grow_xref(doc, first + cnt)) break;
        for (uint32_t i = 0; i < cnt; i++) {
            if (pos + (size_t)entry_sz > xlen) break;
            const uint8_t *ep = xdata + pos;
            pos += (size_t)entry_sz;

            uint64_t t = (w[0] > 0) ? read_be_uint(ep, w[0]) : 1ULL;
            uint64_t f2 = (w[1] > 0) ? read_be_uint(ep + w[0], w[1]) : 0ULL;
            uint64_t f3 = (w[2] > 0) ? read_be_uint(ep + w[0] + w[1], w[2]) : 0ULL;

            uint32_t obj_num = first + i;
            if (obj_num >= doc->xref_count) continue;
            /* Newer XRef entries take precedence over /Prev entries */
            if ((doc->xref[obj_num] & XREF_TYPE_MASK) != XREF_FREE) continue;

            if (t == 1 && f2 < doc->file_size) {
                doc->xref[obj_num] = (f2 << 2) | XREF_OFFSET;
            } else if (t == 2 && f2 > 0 && f3 < 0x3FFFFFULL) {
                doc->xref[obj_num] = (f2 << 24) | ((f3 & 0x3FFFFFULL) << 2) | XREF_OBJSTM;
            }
        }
    }

    int64_t prev_off = -1;
    if (niro_pdf_dict_get(dict, "Prev", &tv)) niro_pdf_parse_int(tv, &prev_off, NULL);
    niro_buf_free(&dec);

    if (prev_off > 0 && (uint64_t)prev_off < doc->file_size) {
        niro_xref_parse_stream(doc, (uint64_t)prev_off, depth + 1);
    }
    return true;
}

bool niro_xref_parse_classic(NiroCoreDoc *doc, uint64_t offset, int depth) {
    if (depth > 32 || offset >= doc->file_size) return false;
    NiroSpan s = { doc->base + offset, doc->file_size - (size_t)offset };
    s = niro_pdf_skip_ws(s);
    if (s.len >= 4 && memcmp(s.ptr, "xref", 4) != 0) {
        return niro_xref_parse_stream(doc, offset, depth);
    }
    s.ptr += 4; s.len -= 4;

    /* Temporarily store entries so newer sections win */
    for (;;) {
        s = niro_pdf_skip_ws(s);
        if (s.len >= 7 && memcmp(s.ptr, "trailer", 7) == 0) {
            s.ptr += 7; s.len -= 7;
            break;
        }
        int64_t first = 0, cnt = 0;
        NiroSpan r1 = s, r2 = s;
        if (!niro_pdf_parse_int(s, &first, &r1) || !niro_pdf_parse_int(r1, &cnt, &r2)) return false;
        if (first < 0 || cnt < 0 || cnt > 2000000) return false;
        if (!grow_xref(doc, (uint32_t)(first + cnt))) return false;
        s = niro_pdf_skip_ws(r2);
        for (int64_t i = 0; i < cnt; i++) {
            s = niro_pdf_skip_ws(s);
            if (s.len < 18) return false;
            int64_t off = 0, gen = 0;
            NiroSpan e1 = s, e2 = s;
            if (!niro_pdf_parse_int(s, &off, &e1) || !niro_pdf_parse_int(e1, &gen, &e2)) return false;
            e2 = niro_pdf_skip_ws(e2);
            if (e2.len == 0) return false;
            uint8_t flag = e2.ptr[0];
            e2.ptr++; e2.len--;
            uint32_t obj_num = (uint32_t)(first + i);
            if (obj_num < doc->xref_count && (doc->xref[obj_num] & XREF_TYPE_MASK) == XREF_FREE) {
                if (flag == 'n' && off >= 0 && (uint64_t)off < doc->file_size) {
                    doc->xref[obj_num] = ((uint64_t)off << 2) | XREF_OFFSET;
                }
            }
            s = e2;
        }
    }

    s = niro_pdf_skip_ws(s);
    if (s.len < 4 || s.ptr[0] != '<' || s.ptr[1] != '<') return false;
    NiroSpan t_end = niro_pdf_skip_value(s);
    NiroSpan trailer = { s.ptr, (size_t)(t_end.ptr - s.ptr) };
    NiroSpan tv = {0};

    if (depth == 0) {
        if (niro_pdf_dict_get(trailer, "Encrypt", &tv)) doc->is_encrypted = true;
        uint32_t robj = 0, rgen = 0;
        if (niro_pdf_dict_get(trailer, "Root", &tv) && niro_pdf_parse_ref(tv, &robj, &rgen, NULL))
            doc->root_obj = robj;
    }

    int64_t xrstm = -1;
    if (niro_pdf_dict_get(trailer, "XRefStm", &tv) && niro_pdf_parse_int(tv, &xrstm, NULL) && xrstm > 0) {
        niro_xref_parse_stream(doc, (uint64_t)xrstm, depth + 1);
    }
    int64_t prev = -1;
    if (niro_pdf_dict_get(trailer, "Prev", &tv) && niro_pdf_parse_int(tv, &prev, NULL) && prev > 0) {
        niro_xref_parse_classic(doc, (uint64_t)prev, depth + 1);
    }
    return true;
}

bool niro_xref_find_startxref(const uint8_t *base, size_t size, uint64_t *out_off) {
    if (!base || size < 16) return false;
    size_t scan = size < 2048 ? size : 2048;
    const uint8_t *tail = base + size - scan;
    for (size_t i = scan; i >= 9; i--) {
        if (tail[i - 9] == 's' && memcmp(tail + i - 9, "startxref", 9) == 0) {
            NiroSpan s = { tail + i, scan - i };
            int64_t off = 0;
            if (niro_pdf_parse_int(s, &off, NULL) && off >= 0 && (uint64_t)off < size) {
                *out_off = (uint64_t)off;
                return true;
            }
        }
    }
    return false;
}

/* --- Object & ObjStm resolution --- */

static ObjStmSlot *load_objstm_locked(NiroCoreDoc *doc, uint32_t objstm_num) {
    for (int i = 0; i < OBJSTM_CACHE_SLOTS; i++) {
        if (doc->objstm_cache[i].obj_num == objstm_num && doc->objstm_cache[i].data.data) {
            doc->objstm_cache[i].last_use = ++doc->objstm_tick;
            return &doc->objstm_cache[i];
        }
    }
    if (objstm_num >= doc->xref_count) return NULL;
    uint64_t entry = doc->xref[objstm_num];
    if ((entry & XREF_TYPE_MASK) != XREF_OFFSET) return NULL;
    uint64_t off = entry >> 2;

    NiroSpan body = {0}, dict = {0}, raw = {0};
    if (!get_raw_obj_body_at_offset(doc, off, &body)) return NULL;
    if (!niro_xref_extract_stream(body, doc->base, doc->file_size, &dict, &raw)) return NULL;

    NiroSpan nv = {0}, fv = {0};
    int64_t n = 0, first = 0;
    if (!niro_pdf_dict_get(dict, "N", &nv) || !niro_pdf_parse_int(nv, &n, NULL) || n <= 0 || n > 200000) return NULL;
    if (!niro_pdf_dict_get(dict, "First", &fv) || !niro_pdf_parse_int(fv, &first, NULL) || first < 0) return NULL;

    int victim = 0;
    uint32_t oldest = UINT32_MAX;
    for (int i = 0; i < OBJSTM_CACHE_SLOTS; i++) {
        if (doc->objstm_cache[i].obj_num == 0) { victim = i; break; }
        if (doc->objstm_cache[i].last_use < oldest) { oldest = doc->objstm_cache[i].last_use; victim = i; }
    }
    ObjStmSlot *slot = &doc->objstm_cache[victim];
    free(slot->obj_ids); slot->obj_ids = NULL;
    free(slot->obj_offs); slot->obj_offs = NULL;
    slot->obj_num = 0;

    if (!niro_core_decompress_stream(doc, dict, raw, &slot->data)) {
        niro_buf_reset(&slot->data);
        return NULL;
    }
    if ((size_t)first > slot->data.len) {
        niro_buf_reset(&slot->data);
        return NULL;
    }

    slot->obj_ids = (uint32_t *)malloc((size_t)n * sizeof(uint32_t));
    slot->obj_offs = (uint32_t *)malloc((size_t)n * sizeof(uint32_t));
    if (!slot->obj_ids || !slot->obj_offs) {
        free(slot->obj_ids); slot->obj_ids = NULL;
        free(slot->obj_offs); slot->obj_offs = NULL;
        niro_buf_reset(&slot->data);
        return NULL;
    }

    NiroSpan hdr = { slot->data.data, (size_t)first };
    uint32_t parsed = 0;
    for (int64_t i = 0; i < n; i++) {
        int64_t oid = 0, ooff = 0;
        NiroSpan r1 = hdr, r2 = hdr;
        if (!niro_pdf_parse_int(hdr, &oid, &r1) || !niro_pdf_parse_int(r1, &ooff, &r2)) break;
        if (oid < 0 || ooff < 0) break;
        slot->obj_ids[parsed] = (uint32_t)oid;
        slot->obj_offs[parsed] = (uint32_t)ooff;
        parsed++;
        hdr = r2;
    }
    slot->count = parsed;
    slot->first = (uint32_t)first;
    slot->obj_num = objstm_num;
    slot->last_use = ++doc->objstm_tick;
    return slot;
}

bool niro_core_get_obj(const NiroCoreDoc *doc_c, uint32_t obj_num, NiroBuf *scratch, NiroSpan *out_body) {
    NiroCoreDoc *doc = (NiroCoreDoc *)doc_c;
    if (!doc || obj_num == 0 || obj_num >= doc->xref_count || !out_body) return false;
    uint64_t entry = doc->xref[obj_num];
    uint64_t type = entry & XREF_TYPE_MASK;
    if (type == XREF_OFFSET) {
        return get_raw_obj_body_at_offset(doc, entry >> 2, out_body);
    }
    if (type == XREF_OBJSTM) {
        uint32_t stm_num = (uint32_t)(entry >> 24);
        uint32_t idx = (uint32_t)((entry >> 2) & 0x3FFFFFULL);
        bool ok = false;
        EnterCriticalSection(&doc->objstm_cs);
        ObjStmSlot *slot = load_objstm_locked(doc, stm_num);
        if (slot && idx < slot->count && slot->obj_ids[idx] == obj_num) {
            size_t start = (size_t)slot->first + (size_t)slot->obj_offs[idx];
            size_t end = (idx + 1 < slot->count) ? ((size_t)slot->first + (size_t)slot->obj_offs[idx + 1]) : slot->data.len;
            if (start <= end && end <= slot->data.len) {
                size_t len = end - start;
                if (scratch) {
                    niro_buf_reset(scratch);
                    if (niro_buf_append(scratch, slot->data.data + start, len)) {
                        out_body->ptr = scratch->data;
                        out_body->len = len;
                        ok = true;
                    }
                }
            }
        }
        LeaveCriticalSection(&doc->objstm_cs);
        return ok;
    }
    return false;
}

bool niro_core_resolve_val(const NiroCoreDoc *doc, NiroSpan val, NiroBuf *scratch, NiroSpan *out_val) {
    val = niro_pdf_skip_ws(val);
    if (val.len == 0) return false;
    uint32_t obj = 0, gen = 0;
    if (niro_pdf_parse_ref(val, &obj, &gen, NULL)) {
        return niro_core_get_obj(doc, obj, scratch, out_val);
    }
    if (out_val) *out_val = val;
    return true;
}

bool niro_core_read_stream(
    const NiroCoreDoc *doc,
    NiroSpan obj_body,
    NiroSpan *out_dict,
    NiroSpan *out_raw_stream,
    NiroSpan *out_filter)
{
    if (!doc) return false;
    NiroSpan p = niro_pdf_skip_ws(obj_body);
    if (p.len < 4 || p.ptr[0] != '<' || p.ptr[1] != '<') return false;
    NiroSpan d_end = niro_pdf_skip_value(p);
    NiroSpan dict = { p.ptr, (size_t)(d_end.ptr - p.ptr) };
    if (out_dict) *out_dict = dict;

    NiroSpan after = niro_pdf_skip_ws(d_end);
    if (after.len < 6 || memcmp(after.ptr, "stream", 6) != 0) return false;
    after.ptr += 6; after.len -= 6;
    if (after.len > 0 && after.ptr[0] == '\r') { after.ptr++; after.len--; }
    if (after.len > 0 && after.ptr[0] == '\n') { after.ptr++; after.len--; }

    if (out_filter) {
        out_filter->ptr = NULL;
        out_filter->len = 0;
        niro_pdf_dict_get(dict, "Filter", out_filter);
    }

    NiroSpan len_val = {0};
    int64_t slen = -1;
    if (niro_pdf_dict_get(dict, "Length", &len_val)) {
        NiroBuf ltmp = {0};
        NiroSpan rlen = {0};
        if (niro_core_resolve_val(doc, len_val, &ltmp, &rlen)) {
            niro_pdf_parse_int(rlen, &slen, NULL);
        }
        niro_buf_free(&ltmp);
    }
    if (slen >= 0 && (size_t)slen <= after.len) {
        if (out_raw_stream) { out_raw_stream->ptr = after.ptr; out_raw_stream->len = (size_t)slen; }
        return true;
    }
    for (size_t i = 0; i + 9 <= after.len; i++) {
        if (after.ptr[i] == 'e' && memcmp(after.ptr + i, "endstream", 9) == 0) {
            size_t rlen = i;
            if (rlen > 0 && after.ptr[rlen - 1] == '\n') rlen--;
            if (rlen > 0 && after.ptr[rlen - 1] == '\r') rlen--;
            if (out_raw_stream) { out_raw_stream->ptr = after.ptr; out_raw_stream->len = rlen; }
            return true;
        }
    }
    return false;
}

bool niro_core_decompress_stream_z(
    const NiroCoreDoc *doc,
    NiroSpan dict,
    NiroSpan raw_stream,
    NiroBuf *out_buf,
    NiroInflateCtx *ic)
{
    if (!out_buf) return false;
    NiroSpan flt = {0};
    if (!niro_pdf_dict_get(dict, "Filter", &flt)) {
        niro_buf_reset(out_buf);
        return niro_buf_append(out_buf, raw_stream.ptr, raw_stream.len);
    }

    /* Resolve indirect filter if any */
    NiroBuf ftmp = {0};
    niro_buf_init_heap(&ftmp, out_buf->heap);
    NiroSpan rflt = flt;
    if (doc) niro_core_resolve_val(doc, flt, &ftmp, &rflt);
    rflt = niro_pdf_skip_ws(rflt);

    char filters[4][32];
    int fcount = 0;
    if (rflt.len > 0 && rflt.ptr[0] == '[') {
        NiroSpan ac = rflt;
        while (fcount < 4) {
            NiroSpan elem = {0};
            if (!niro_pdf_array_next(&ac, &elem)) break;
            if (niro_pdf_parse_name(elem, filters[fcount], 32, NULL)) fcount++;
        }
    } else if (niro_pdf_parse_name(rflt, filters[0], 32, NULL)) {
        fcount = 1;
    }
    niro_buf_free(&ftmp);

    if (fcount == 0) {
        niro_buf_reset(out_buf);
        return niro_buf_append(out_buf, raw_stream.ptr, raw_stream.len);
    }

    NiroBuf cur = {0};
    niro_buf_init_heap(&cur, out_buf->heap);
    const uint8_t *src = raw_stream.ptr;
    size_t slen = raw_stream.len;
    bool ok = true;

    for (int i = 0; i < fcount; i++) {
        NiroBuf step = {0};
        niro_buf_init_heap(&step, out_buf->heap);
        if (strcmp(filters[i], "FlateDecode") == 0 || strcmp(filters[i], "Fl") == 0) {
            ok = niro_stream_inflate_z(src, slen, &step, ic);
            if (ok) {
                int pred = 1, cols = 1, colors = 1, bpc = 8;
                parse_decode_parms(dict, &pred, &cols, &colors, &bpc);
                ok = niro_stream_apply_predictor(&step, pred, cols, colors, bpc);
            }
        } else if (strcmp(filters[i], "LZWDecode") == 0 || strcmp(filters[i], "LZW") == 0) {
            int ec = 1;
            NiroSpan dpv = {0}, ecv = {0}; int64_t tmp_i = 1;
            if (niro_pdf_dict_get(dict, "DecodeParms", &dpv) && niro_pdf_dict_get(dpv, "EarlyChange", &ecv) &&
                niro_pdf_parse_int(ecv, &tmp_i, NULL)) ec = (int)tmp_i;
            ok = niro_stream_decode_lzw(src, slen, &step, ec);
            if (ok) {
                int pred = 1, cols = 1, colors = 1, bpc = 8;
                parse_decode_parms(dict, &pred, &cols, &colors, &bpc);
                ok = niro_stream_apply_predictor(&step, pred, cols, colors, bpc);
            }
        } else if (strcmp(filters[i], "CCITTFaxDecode") == 0 || strcmp(filters[i], "CCF") == 0) {
            int64_t k_val = 0, cols = 1728, rows = 0, bi1 = 0;
            NiroSpan dpv = {0}, dv = {0};
            if (niro_pdf_dict_get(dict, "DecodeParms", &dpv)) {
                if (niro_pdf_dict_get(dpv, "K", &dv)) niro_pdf_parse_int(dv, &k_val, NULL);
                if (niro_pdf_dict_get(dpv, "Columns", &dv)) niro_pdf_parse_int(dv, &cols, NULL);
                if (niro_pdf_dict_get(dpv, "Rows", &dv)) niro_pdf_parse_int(dv, &rows, NULL);
                if (niro_pdf_dict_get(dpv, "BlackIs1", &dv)) {
                    dv = niro_pdf_skip_ws(dv);
                    if (dv.len >= 4 && memcmp(dv.ptr, "true", 4) == 0) bi1 = 1;
                }
            }
            if (cols <= 0 && niro_pdf_dict_get(dict, "Width", &dv)) niro_pdf_parse_int(dv, &cols, NULL);
            if (rows <= 0 && niro_pdf_dict_get(dict, "Height", &dv)) niro_pdf_parse_int(dv, &rows, NULL);
            if (k_val == -1 && cols > 0 && rows > 0) {
                /* Wait: pass black_is_1=true so decoder returns 1=black; image blit respects BlackIs1/Decode! */
                ok = niro_stream_decode_ccitt_g4(src, slen, (int)cols, (int)rows, bi1 != 0, &step);
            } else {
                ok = false;
            }
        } else if (strcmp(filters[i], "ASCIIHexDecode") == 0 || strcmp(filters[i], "AHx") == 0) {
            ok = niro_stream_decode_ascii_hex(src, slen, &step);
        } else if (strcmp(filters[i], "ASCII85Decode") == 0 || strcmp(filters[i], "A85") == 0) {
            ok = niro_stream_decode_ascii85(src, slen, &step);
        } else {
            ok = false;
        }
        niro_buf_free(&cur);
        if (!ok) { niro_buf_free(&step); return false; }
        cur = step;
        src = cur.data;
        slen = cur.len;
    }

    niro_buf_reset(out_buf);
    ok = niro_buf_append(out_buf, cur.data, cur.len);
    niro_buf_free(&cur);
    return ok;
}

bool niro_core_decompress_stream(
    const NiroCoreDoc *doc,
    NiroSpan dict,
    NiroSpan raw_stream,
    NiroBuf *out_buf)
{
    return niro_core_decompress_stream_z(doc, dict, raw_stream, out_buf, NULL);
}

