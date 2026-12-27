#include "niro_core_internal.h"

/* --- Flattened Page Tree & O(1) hash map --- */

static void build_page_hash(NiroCoreDoc *doc) {
    uint32_t cap = 16;
    while (cap < (uint32_t)doc->page_count * 2u) cap *= 2;
    doc->page_hash = (PageObjHashSlot *)calloc(cap, sizeof(PageObjHashSlot));
    if (!doc->page_hash) return;
    doc->page_hash_mask = cap - 1;
    for (int32_t i = 0; i < doc->page_count; i++) {
        uint32_t o = doc->pages[i].obj_num;
        uint32_t idx = (o * 2654435761u) & doc->page_hash_mask;
        while (doc->page_hash[idx].obj_num != 0) idx = (idx + 1) & doc->page_hash_mask;
        doc->page_hash[idx].obj_num = o;
        doc->page_hash[idx].page_index = i;
    }
}

static bool append_page(NiroCoreDoc *doc, const NiroPageInfo *pi) {
    if (doc->page_count >= doc->page_cap) {
        int32_t ncap = doc->page_cap ? doc->page_cap * 2 : 256;
        NiroPageInfo *np = (NiroPageInfo *)realloc(doc->pages, (size_t)ncap * sizeof(NiroPageInfo));
        if (!np) return false;
        doc->pages = np;
        doc->page_cap = ncap;
    }
    doc->pages[doc->page_count++] = *pi;
    return true;
}

static void flatten_pages(
    NiroCoreDoc *doc,
    uint32_t node_obj,
    NiroRectF inh_media,
    NiroRectF inh_crop,
    bool has_inh_crop,
    int32_t inh_rot,
    int depth)
{
    if (depth > 32 || doc->page_count >= 100000) return;
    NiroBuf scratch = {0};
    NiroSpan body = {0};
    if (!niro_core_get_obj(doc, node_obj, &scratch, &body)) { niro_buf_free(&scratch); return; }

    NiroSpan tv = {0};
    char tname[32] = {0};
    bool has_type = niro_pdf_dict_get(body, "Type", &tv) && niro_pdf_parse_name(tv, tname, sizeof(tname), NULL);

    NiroBuf tmp = {0};
    NiroSpan rval = {0};
    NiroRectF mb = inh_media;
    if (niro_pdf_dict_get(body, "MediaBox", &tv) && niro_core_resolve_val(doc, tv, &tmp, &rval)) {
        niro_pdf_parse_rect(rval, &mb);
    }
    NiroRectF cb = has_inh_crop ? inh_crop : mb;
    bool has_cb = has_inh_crop;
    if (niro_pdf_dict_get(body, "CropBox", &tv) && niro_core_resolve_val(doc, tv, &tmp, &rval)) {
        if (niro_pdf_parse_rect(rval, &cb)) has_cb = true;
    }
    int32_t rot = inh_rot;
    int64_t rv = 0;
    if (niro_pdf_dict_get(body, "Rotate", &tv) && niro_core_resolve_val(doc, tv, &tmp, &rval) &&
        niro_pdf_parse_int(rval, &rv, NULL)) {
        rot = (int32_t)(((rv % 360) + 360) % 360);
    }

    NiroSpan kids = {0};
    if ((!has_type || strcmp(tname, "Pages") == 0) &&
        niro_pdf_dict_get(body, "Kids", &kids) &&
        niro_core_resolve_val(doc, kids, &tmp, &rval)) {
        /* Copy kids list into local buffer so nested recursion can reuse scratch safely */
        NiroBuf kbuf = {0};
        niro_buf_append(&kbuf, rval.ptr, rval.len);
        niro_buf_free(&tmp);
        niro_buf_free(&scratch);

        NiroSpan kc = { kbuf.data, kbuf.len };
        NiroSpan elem = {0};
        while (niro_pdf_array_next(&kc, &elem)) {
            uint32_t kobj = 0, kgen = 0;
            if (niro_pdf_parse_ref(elem, &kobj, &kgen, NULL)) {
                flatten_pages(doc, kobj, mb, cb, has_cb, rot, depth + 1);
            }
        }
        niro_buf_free(&kbuf);
        return;
    }

    niro_buf_free(&tmp);
    niro_buf_free(&scratch);

    if (!has_type || strcmp(tname, "Page") == 0) {
        if (cb.x1 <= cb.x0 || cb.y1 <= cb.y0) cb = mb;
        /* Intersect CropBox with MediaBox safely */
        if (cb.x0 < mb.x0) cb.x0 = mb.x0;
        if (cb.y0 < mb.y0) cb.y0 = mb.y0;
        if (cb.x1 > mb.x1) cb.x1 = mb.x1;
        if (cb.y1 > mb.y1) cb.y1 = mb.y1;
        if (cb.x1 <= cb.x0 || cb.y1 <= cb.y0) cb = mb;
        NiroPageInfo pi = { node_obj, mb, cb, rot };
        append_page(doc, &pi);
    }
}

/* --- Public lifecycle --- */

NiroCoreDoc *niro_core_open(const wchar_t *path_w, bool *out_encrypted) {
    if (out_encrypted) *out_encrypted = false;
    if (!path_w || !*path_w) return NULL;

    HANDLE h_file = CreateFileW(path_w, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h_file == INVALID_HANDLE_VALUE) return NULL;

    LARGE_INTEGER fsz = {0};
    if (!GetFileSizeEx(h_file, &fsz) || fsz.QuadPart < 32) {
        CloseHandle(h_file);
        return NULL;
    }

    HANDLE h_map = CreateFileMappingW(h_file, NULL, PAGE_READONLY, 0, 0, NULL);
    if (!h_map) { CloseHandle(h_file); return NULL; }

    const uint8_t *base = (const uint8_t *)MapViewOfFile(h_map, FILE_MAP_READ, 0, 0, 0);
    if (!base) { CloseHandle(h_map); CloseHandle(h_file); return NULL; }

    /* Verify %PDF- header within first 1024 bytes */
    size_t size = (size_t)fsz.QuadPart;
    bool has_hdr = false;
    size_t hlim = size < 1024 ? size : 1024;
    for (size_t i = 0; i + 5 <= hlim; i++) {
        if (base[i] == '%' && memcmp(base + i, "%PDF-", 5) == 0) { has_hdr = true; break; }
    }
    if (!has_hdr) {
        UnmapViewOfFile(base); CloseHandle(h_map); CloseHandle(h_file);
        return NULL;
    }

    NiroCoreDoc *doc = (NiroCoreDoc *)calloc(1, sizeof(NiroCoreDoc));
    if (!doc) {
        UnmapViewOfFile(base); CloseHandle(h_map); CloseHandle(h_file);
        return NULL;
    }
    InitializeCriticalSection(&doc->objstm_cs);
    wcsncpy_s(doc->path_w, MAX_PATH * 2, path_w, _TRUNCATE);
    doc->h_file = h_file;
    doc->h_map = h_map;
    doc->base = base;
    doc->file_size = size;

    uint64_t startxref = 0;
    if (!niro_xref_find_startxref(base, size, &startxref) || !niro_xref_parse_classic(doc, startxref, 0)) {
        niro_core_close(doc);
        return NULL;
    }
    if (doc->is_encrypted) {
        if (out_encrypted) *out_encrypted = true;
        niro_core_close(doc);
        return NULL;
    }
    if (doc->root_obj == 0) {
        niro_core_close(doc);
        return NULL;
    }

    NiroBuf scratch = {0}, tmp = {0};
    NiroSpan root = {0}, pv = {0};
    uint32_t pages_obj = 0, pages_gen = 0;
    if (niro_core_get_obj(doc, doc->root_obj, &scratch, &root) &&
        niro_pdf_dict_get(root, "Pages", &pv) &&
        niro_pdf_parse_ref(pv, &pages_obj, &pages_gen, NULL)) {
        NiroRectF def_box = { 0.0f, 0.0f, 612.0f, 792.0f };
        flatten_pages(doc, pages_obj, def_box, def_box, false, 0, 0);
    }
    niro_buf_free(&tmp);
    niro_buf_free(&scratch);

    if (doc->page_count <= 0) {
        niro_core_close(doc);
        return NULL;
    }
    /* Shrink xref from power-of-2 down to exact max used object + 1 */
    uint32_t max_used = 0;
    for (uint32_t i = doc->xref_count; i > 0; i--) {
        if ((doc->xref[i - 1] & XREF_TYPE_MASK) != XREF_FREE) {
            max_used = i;
            break;
        }
    }
    if (max_used > 0 && max_used < doc->xref_count) {
        uint64_t *sx = (uint64_t *)realloc(doc->xref, (size_t)max_used * sizeof(uint64_t));
        if (sx) {
            doc->xref = sx;
            doc->xref_count = max_used;
        }
    }
    if (doc->page_count < doc->page_cap) {
        NiroPageInfo *sp = (NiroPageInfo *)realloc(doc->pages, (size_t)doc->page_count * sizeof(NiroPageInfo));
        if (sp) {
            doc->pages = sp;
            doc->page_cap = doc->page_count;
        }
    }
    build_page_hash(doc);
    niro_core_trim_caches(doc);
    return doc;
}

void niro_core_trim_caches(NiroCoreDoc *doc) {
    if (!doc) return;
    EnterCriticalSection(&doc->objstm_cs);
    for (int i = 0; i < OBJSTM_CACHE_SLOTS; i++) {
        niro_buf_free(&doc->objstm_cache[i].data);
        free(doc->objstm_cache[i].obj_ids);
        doc->objstm_cache[i].obj_ids = NULL;
        free(doc->objstm_cache[i].obj_offs);
        doc->objstm_cache[i].obj_offs = NULL;
        doc->objstm_cache[i].obj_num = 0;
        doc->objstm_cache[i].count = 0;
        doc->objstm_cache[i].first = 0;
    }
    LeaveCriticalSection(&doc->objstm_cs);
}

void niro_core_close(NiroCoreDoc *doc) {
    if (!doc) return;
    for (int i = 0; i < OBJSTM_CACHE_SLOTS; i++) {
        niro_buf_free(&doc->objstm_cache[i].data);
        free(doc->objstm_cache[i].obj_ids);
        free(doc->objstm_cache[i].obj_offs);
    }
    DeleteCriticalSection(&doc->objstm_cs);
    free(doc->page_hash);
    free(doc->pages);
    free(doc->xref);
    if (doc->base) UnmapViewOfFile(doc->base);
    if (doc->h_map) CloseHandle(doc->h_map);
    if (doc->h_file && doc->h_file != INVALID_HANDLE_VALUE) CloseHandle(doc->h_file);
    free(doc);
}

bool niro_core_is_encrypted(const NiroCoreDoc *doc) { return doc && doc->is_encrypted; }
const wchar_t *niro_core_path(const NiroCoreDoc *doc) { return doc ? doc->path_w : L""; }
uint64_t niro_core_file_size(const NiroCoreDoc *doc) { return doc ? (uint64_t)doc->file_size : 0; }
uint32_t niro_core_xref_count(const NiroCoreDoc *doc) { return doc ? doc->xref_count : 0; }
size_t niro_core_xref_bytes(const NiroCoreDoc *doc) { return doc ? ((size_t)doc->xref_count * sizeof(uint64_t)) : 0; }
int32_t niro_core_page_count(const NiroCoreDoc *doc) { return doc ? doc->page_count : 0; }

int32_t niro_core_find_page_index(const NiroCoreDoc *doc, uint32_t page_obj_num) {
    if (!doc || !doc->page_hash || page_obj_num == 0) return -1;
    uint32_t idx = (page_obj_num * 2654435761u) & doc->page_hash_mask;
    while (doc->page_hash[idx].obj_num != 0) {
        if (doc->page_hash[idx].obj_num == page_obj_num) return doc->page_hash[idx].page_index;
        idx = (idx + 1) & doc->page_hash_mask;
    }
    return -1;
}

bool niro_core_get_page_info(const NiroCoreDoc *doc, int32_t page_index, NiroPageInfo *out) {
    if (!doc || page_index < 0 || page_index >= doc->page_count) return false;
    if (out) *out = doc->pages[page_index];
    return true;
}

bool niro_core_get_page_size(const NiroCoreDoc *doc, int32_t page_index, float *out_w, float *out_h) {
    NiroPageInfo pi;
    if (!niro_core_get_page_info(doc, page_index, &pi)) return false;
    float w = pi.crop_box.x1 - pi.crop_box.x0;
    float h = pi.crop_box.y1 - pi.crop_box.y0;
    if (pi.rotate == 90 || pi.rotate == 270) { float t = w; w = h; h = t; }
    if (out_w) *out_w = w > 1.0f ? w : 612.0f;
    if (out_h) *out_h = h > 1.0f ? h : 792.0f;
    return true;
}

bool niro_core_get_page_contents_z(
    const NiroCoreDoc *doc,
    int32_t page_index,
    NiroBuf *out_buf,
    NiroBuf *tmp_buf,
    bool *out_unsupported_filter,
    NiroInflateCtx *ic)
{
    if (out_unsupported_filter) *out_unsupported_filter = false;
    if (!doc || !out_buf || page_index < 0 || page_index >= doc->page_count) return false;
    niro_buf_reset(out_buf);

    NiroBuf pbuf = {0}, dbuf = {0};
    niro_buf_init_heap(&pbuf, out_buf->heap);
    niro_buf_init_heap(&dbuf, out_buf->heap);
    NiroSpan pbody = {0}, cv = {0};
    if (!niro_core_get_obj(doc, doc->pages[page_index].obj_num, &pbuf, &pbody)) {
        niro_buf_free(&pbuf);
        return false;
    }
    if (!niro_pdf_dict_get(pbody, "Contents", &cv)) {
        niro_buf_free(&pbuf);
        return true; /* blank page */
    }

    NiroSpan rc = {0};
    if (!niro_core_resolve_val(doc, cv, &dbuf, &rc)) {
        niro_buf_free(&pbuf); niro_buf_free(&dbuf);
        return false;
    }

    uint32_t stream_objs[64];
    int scount = 0;
    rc = niro_pdf_skip_ws(rc);
    if (rc.len > 0 && rc.ptr[0] == '[') {
        NiroSpan ac = rc, elem = {0};
        while (scount < 64 && niro_pdf_array_next(&ac, &elem)) {
            uint32_t o = 0, g = 0;
            if (niro_pdf_parse_ref(elem, &o, &g, NULL)) stream_objs[scount++] = o;
        }
    } else {
        uint32_t o = 0, g = 0;
        if (niro_pdf_parse_ref(cv, &o, &g, NULL)) stream_objs[scount++] = o;
    }
    niro_buf_free(&pbuf);
    niro_buf_free(&dbuf);

    NiroBuf local_tmp = {0};
    niro_buf_init_heap(&local_tmp, out_buf->heap);
    NiroBuf *tbuf = tmp_buf ? tmp_buf : &local_tmp;
    bool ok = true;
    for (int i = 0; i < scount; i++) {
        NiroBuf ob = {0};
        niro_buf_init_heap(&ob, out_buf->heap);
        NiroSpan body = {0}, dict = {0}, raw = {0};
        if (!niro_core_get_obj(doc, stream_objs[i], &ob, &body) ||
            !niro_core_read_stream(doc, body, &dict, &raw, NULL)) {
            niro_buf_free(&ob);
            ok = false;
            break;
        }
        if (!niro_core_decompress_stream_z(doc, dict, raw, tbuf, ic)) {
            niro_buf_free(&ob);
            if (out_unsupported_filter) *out_unsupported_filter = true;
            ok = false;
            break;
        }
        niro_buf_free(&ob);
        uint8_t sp = '\n';
        niro_buf_append(out_buf, tbuf->data, tbuf->len);
        niro_buf_append(out_buf, &sp, 1);
    }
    niro_buf_free(&local_tmp);
    return ok;
}

bool niro_core_get_page_contents(
    const NiroCoreDoc *doc,
    int32_t page_index,
    NiroBuf *out_buf,
    NiroBuf *tmp_buf,
    bool *out_unsupported_filter)
{
    return niro_core_get_page_contents_z(doc, page_index, out_buf, tmp_buf, out_unsupported_filter, NULL);
}

bool niro_core_get_page_resources(const NiroCoreDoc *doc, int32_t page_index, NiroBuf *out_buf, NiroSpan *out_dict) {
    if (!doc || !out_dict || page_index < 0 || page_index >= doc->page_count) return false;
    uint32_t cur = doc->pages[page_index].obj_num;
    for (int depth = 0; depth < 16 && cur > 0; depth++) {
        NiroBuf pb = {0};
        NiroSpan body = {0}, rv = {0};
        if (!niro_core_get_obj(doc, cur, &pb, &body)) { niro_buf_free(&pb); return false; }
        if (niro_pdf_dict_get(body, "Resources", &rv)) {
            NiroSpan res = {0};
            bool ok = niro_core_resolve_val(doc, rv, out_buf, &res);
            if (ok) {
                /* If res points inside temporary pb, copy to out_buf */
                if (pb.data && res.ptr >= pb.data && res.ptr < pb.data + pb.len) {
                    niro_buf_reset(out_buf);
                    ok = niro_buf_append(out_buf, res.ptr, res.len);
                    if (ok) { out_dict->ptr = out_buf->data; out_dict->len = out_buf->len; }
                } else if (!out_buf->data || res.ptr != out_buf->data) {
                    niro_buf_reset(out_buf);
                    ok = niro_buf_append(out_buf, res.ptr, res.len);
                    if (ok) { out_dict->ptr = out_buf->data; out_dict->len = out_buf->len; }
                } else {
                    *out_dict = res;
                }
            }
            niro_buf_free(&pb);
            return ok;
        }
        uint32_t parent = 0, pgen = 0;
        if (!niro_pdf_dict_get(body, "Parent", &rv) || !niro_pdf_parse_ref(rv, &parent, &pgen, NULL)) {
            niro_buf_free(&pb);
            break;
        }
        niro_buf_free(&pb);
        cur = parent;
    }
    return false;
}

/* --- Native Outlines & Links --- */

static int32_t resolve_dest_page(const NiroCoreDoc *doc, NiroSpan dest_val) {
    NiroBuf tmp = {0};
    NiroSpan rd = {0};
    if (!niro_core_resolve_val(doc, dest_val, &tmp, &rd)) { niro_buf_free(&tmp); return -1; }
    rd = niro_pdf_skip_ws(rd);
    int32_t pidx = -1;
    if (rd.len > 0 && rd.ptr[0] == '[') {
        NiroSpan elem = {0};
        if (niro_pdf_array_next(&rd, &elem)) {
            uint32_t o = 0, g = 0;
            if (niro_pdf_parse_ref(elem, &o, &g, NULL)) {
                pidx = niro_core_find_page_index(doc, o);
            }
        }
    }
    niro_buf_free(&tmp);
    return pidx;
}

static PdfOutlineNode *load_outline_list(const NiroCoreDoc *doc, uint32_t first_obj, int depth) {
    if (depth > 24 || first_obj == 0) return NULL;
    PdfOutlineNode *head = NULL, *tail = NULL;
    uint32_t cur = first_obj;
    int guard = 0;

    NiroBuf ob = {0}, sbuf = {0}, tmp = {0};
    while (cur > 0 && guard++ < 50000) {
        NiroSpan body = {0};
        if (!niro_core_get_obj(doc, cur, &ob, &body)) break;

        NiroSpan tv = {0}, rval = {0};
        wchar_t title_w[256] = L"(Sin título)";
        if (niro_pdf_dict_get(body, "Title", &tv) && niro_core_resolve_val(doc, tv, &tmp, &rval)) {
            rval = niro_pdf_skip_ws(rval);
            bool got = false;
            if (rval.len > 0 && rval.ptr[0] == '(') got = niro_pdf_parse_string(rval, &sbuf, NULL);
            else if (rval.len >= 2 && rval.ptr[0] == '<') got = niro_pdf_parse_hex_string(rval, &sbuf, NULL);
            if (got) {
                niro_pdf_decode_text_string((NiroSpan){ sbuf.data, sbuf.len }, title_w, 256);
            }
        }

        int32_t page_idx = -1;
        if (niro_pdf_dict_get(body, "Dest", &tv)) {
            page_idx = resolve_dest_page(doc, tv);
        } else if (niro_pdf_dict_get(body, "A", &tv) && niro_core_resolve_val(doc, tv, &tmp, &rval)) {
            NiroSpan s_val = {0}, d_val = {0};
            char sname[32] = {0};
            if (niro_pdf_dict_get(rval, "S", &s_val) && niro_pdf_parse_name(s_val, sname, sizeof(sname), NULL) &&
                strcmp(sname, "GoTo") == 0 && niro_pdf_dict_get(rval, "D", &d_val)) {
                page_idx = resolve_dest_page(doc, d_val);
            }
        }

        uint32_t child_obj = 0, next_obj = 0, g = 0;
        if (niro_pdf_dict_get(body, "First", &tv)) niro_pdf_parse_ref(tv, &child_obj, &g, NULL);
        if (niro_pdf_dict_get(body, "Next", &tv))  niro_pdf_parse_ref(tv, &next_obj, &g, NULL);

        PdfOutlineNode *node = (PdfOutlineNode *)calloc(1, sizeof(PdfOutlineNode));
        if (!node) break;
        size_t tlen = wcslen(title_w) + 1;
        node->title = (wchar_t *)malloc(tlen * sizeof(wchar_t));
        if (node->title) memcpy(node->title, title_w, tlen * sizeof(wchar_t));
        node->page_index = page_idx;
        if (child_obj > 0) node->first_child = load_outline_list(doc, child_obj, depth + 1);

        if (!head) head = node;
        else tail->next_sibling = node;
        tail = node;
        cur = next_obj;
    }
    niro_buf_free(&ob);
    niro_buf_free(&sbuf);
    niro_buf_free(&tmp);
    return head;
}

PdfOutlineNode *niro_core_load_outline(const NiroCoreDoc *doc) {
    if (!doc || doc->root_obj == 0) return NULL;
    NiroBuf rbuf = {0}, obuf = {0};
    NiroSpan root = {0}, ov = {0}, ol = {0};
    uint32_t ol_obj = 0, first_obj = 0, g = 0;
    PdfOutlineNode *res = NULL;

    if (niro_core_get_obj(doc, doc->root_obj, &rbuf, &root) &&
        niro_pdf_dict_get(root, "Outlines", &ov) &&
        niro_pdf_parse_ref(ov, &ol_obj, &g, NULL) &&
        niro_core_get_obj(doc, ol_obj, &obuf, &ol) &&
        niro_pdf_dict_get(ol, "First", &ov) &&
        niro_pdf_parse_ref(ov, &first_obj, &g, NULL)) {
        res = load_outline_list(doc, first_obj, 0);
    }
    niro_buf_free(&rbuf);
    niro_buf_free(&obuf);
    return res;
}

int32_t niro_core_load_page_links(const NiroCoreDoc *doc, int32_t page_index, NiroCoreLink *out, int32_t max_links) {
    if (!doc || !out || max_links <= 0 || page_index < 0 || page_index >= doc->page_count) return 0;
    NiroPageInfo pi = doc->pages[page_index];
    NiroBuf pb = {0}, ab = {0}, eb = {0}, tb = {0}, sbuf = {0};
    NiroSpan pbody = {0}, av = {0}, arr = {0};
    int32_t count = 0;

    if (niro_core_get_obj(doc, pi.obj_num, &pb, &pbody) &&
        niro_pdf_dict_get(pbody, "Annots", &av) &&
        niro_core_resolve_val(doc, av, &ab, &arr) &&
        arr.len > 0 && arr.ptr[0] == '[') {
        NiroSpan ac = arr, elem = {0};
        while (count < max_links && niro_pdf_array_next(&ac, &elem)) {
            NiroSpan adict = {0}, sub = {0}, rv = {0};
            if (!niro_core_resolve_val(doc, elem, &eb, &adict)) continue;
            char sname[32] = {0};
            if (!niro_pdf_dict_get(adict, "Subtype", &sub) || !niro_pdf_parse_name(sub, sname, sizeof(sname), NULL) ||
                strcmp(sname, "Link") != 0)
                continue;
            NiroRectF pr = {0};
            if (!niro_pdf_dict_get(adict, "Rect", &rv) || !niro_pdf_parse_rect(rv, &pr)) continue;

            NiroCoreLink lnk;
            memset(&lnk, 0, sizeof(lnk));
            /* Convert PDF bottom-up coords to top-down crop-relative coords matching MuPDF */
            lnk.rect.x0 = pr.x0 - pi.crop_box.x0;
            lnk.rect.x1 = pr.x1 - pi.crop_box.x0;
            lnk.rect.y0 = pi.crop_box.y1 - pr.y1;
            lnk.rect.y1 = pi.crop_box.y1 - pr.y0;
            lnk.target_page = -1;

            NiroSpan act = {0};
            if (niro_pdf_dict_get(adict, "A", &act)) {
                NiroSpan ad = {0}, sv = {0}, uv = {0};
                if (niro_core_resolve_val(doc, act, &tb, &ad)) {
                    char aname[32] = {0};
                    if (niro_pdf_dict_get(ad, "S", &sv) && niro_pdf_parse_name(sv, aname, sizeof(aname), NULL)) {
                        if (strcmp(aname, "URI") == 0 && niro_pdf_dict_get(ad, "URI", &uv)) {
                            NiroBuf ubuf = {0};
                            NiroSpan ruv = {0};
                            if (niro_core_resolve_val(doc, uv, &ubuf, &ruv)) {
                                bool got = false;
                                if (ruv.len > 0 && ruv.ptr[0] == '(') got = niro_pdf_parse_string(ruv, &sbuf, NULL);
                                else if (ruv.len >= 2 && ruv.ptr[0] == '<') got = niro_pdf_parse_hex_string(ruv, &sbuf, NULL);
                                if (got && sbuf.len > 0) {
                                    size_t cl = sbuf.len < sizeof(lnk.uri) - 1 ? sbuf.len : sizeof(lnk.uri) - 1;
                                    memcpy(lnk.uri, sbuf.data, cl);
                                    lnk.uri[cl] = '\0';
                                    lnk.is_internal = false;
                                    out[count++] = lnk;
                                }
                            }
                            niro_buf_free(&ubuf);
                        } else if (strcmp(aname, "GoTo") == 0 && niro_pdf_dict_get(ad, "D", &uv)) {
                            int32_t dest = resolve_dest_page(doc, uv);
                            if (dest >= 0) {
                                lnk.is_internal = true;
                                lnk.target_page = dest;
                                out[count++] = lnk;
                            }
                        }
                    }
                }
            } else if (niro_pdf_dict_get(adict, "Dest", &act)) {
                int32_t dest = resolve_dest_page(doc, act);
                if (dest >= 0) {
                    lnk.is_internal = true;
                    lnk.target_page = dest;
                    out[count++] = lnk;
                }
            }
        }
    }

    niro_buf_free(&pb);
    niro_buf_free(&ab);
    niro_buf_free(&eb);
    niro_buf_free(&tb);
    niro_buf_free(&sbuf);
    return count;
}
