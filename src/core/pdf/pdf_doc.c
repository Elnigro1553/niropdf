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

static bool has_sig_field_recursive(const NiroCoreDoc *doc, NiroSpan arr, int depth);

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
    /* Zero-RAM metadata check for /AcroForm /XFA and /SigFields */
    if (root.len > 0) {
        NiroSpan afv = {0}, afd = {0}, xfav = {0}, sigfv = {0};
        if (niro_pdf_dict_get(root, "AcroForm", &afv) && niro_core_resolve_val(doc, afv, &tmp, &afd)) {
            if (niro_pdf_dict_get(afd, "XFA", &xfav) && xfav.len > 2) doc->has_xfa = true;
            int64_t sf = 0;
            if (niro_pdf_dict_get(afd, "SigFlags", &sigfv) && niro_pdf_parse_int(sigfv, &sf, NULL) && (sf & 1)) {
                doc->has_sig = true;
            }
            if (!doc->has_sig) {
                NiroSpan fldsv = {0}, fldsa = {0};
                NiroBuf fb = {0};
                if (niro_pdf_dict_get(afd, "Fields", &fldsv) && niro_core_resolve_val(doc, fldsv, &fb, &fldsa) &&
                    fldsa.len > 0 && fldsa.ptr[0] == '[') {
                    doc->has_sig = has_sig_field_recursive(doc, fldsa, 0);
                }
                niro_buf_free(&fb);
            }
        }
    }
    /* Parse optional /PageLabels number tree while `root` is still valid in `scratch` (0 bytes if absent) */
    if (root.len > 0) {
        NiroSpan plv = {0}, pld = {0};
        if (niro_pdf_dict_get(root, "PageLabels", &plv) &&
            niro_core_resolve_val(doc, plv, &tmp, &pld)) {
            int32_t cap_r = 0;
            NiroBuf lsb = {0};
            typedef struct { uint32_t obj; NiroSpan inline_d; bool is_ref; int depth; } PlFrame;
            PlFrame st[16]; int top = 0;
            st[top++] = (PlFrame){ 0, pld, false, 0 };
            while (top > 0 && doc->label_range_count < 256) {
                PlFrame f = st[--top];
                if (f.depth > 8) continue;
                NiroBuf fb = {0};
                NiroSpan node = f.inline_d;
                if (f.is_ref && !niro_core_get_obj(doc, f.obj, &fb, &node)) { niro_buf_free(&fb); continue; }
                NiroSpan nv = {0}, rarr = {0};
                if (niro_pdf_dict_get(node, "Nums", &nv) && niro_core_resolve_val(doc, nv, &lsb, &rarr) &&
                    rarr.len > 0 && rarr.ptr[0] == '[') {
                    NiroSpan ac = rarr, ke = {0}, ve = {0};
                    while (doc->label_range_count < 256 && niro_pdf_array_next(&ac, &ke) && niro_pdf_array_next(&ac, &ve)) {
                        int64_t spg = 0;
                        if (!niro_pdf_parse_int(ke, &spg, NULL) || spg < 0) continue;
                        NiroBuf vb = {0}; NiroSpan vd = {0};
                        if (!niro_core_resolve_val(doc, ve, &vb, &vd)) { niro_buf_free(&vb); continue; }
                        NiroPageLabelRange lr; memset(&lr, 0, sizeof(lr));
                        lr.start_page = (int32_t)spg; lr.start_num = 1;
                        NiroSpan sv = {0}; char snm[16] = {0};
                        if (niro_pdf_dict_get(vd, "S", &sv) && niro_pdf_parse_name(sv, snm, sizeof(snm), NULL)) {
                            if (snm[0] == 'D' || snm[0] == 'R' || snm[0] == 'r' || snm[0] == 'A' || snm[0] == 'a')
                                lr.style = snm[0];
                        }
                        int64_t stn = 1;
                        if (niro_pdf_dict_get(vd, "St", &sv) && niro_pdf_parse_int(sv, &stn, NULL) && stn >= 0 && stn < 1000000)
                            lr.start_num = (int32_t)stn;
                        if (niro_pdf_dict_get(vd, "P", &sv)) {
                            NiroBuf pb = {0}, sb = {0}; NiroSpan pv2 = {0};
                            if (niro_core_resolve_val(doc, sv, &pb, &pv2)) {
                                pv2 = niro_pdf_skip_ws(pv2);
                                bool gotp = false;
                                if (pv2.len > 0 && pv2.ptr[0] == '(') gotp = niro_pdf_parse_string(pv2, &sb, NULL);
                                else if (pv2.len >= 2 && pv2.ptr[0] == '<') gotp = niro_pdf_parse_hex_string(pv2, &sb, NULL);
                                if (gotp && sb.len > 0) {
                                    wchar_t pw[24] = {0};
                                    niro_pdf_decode_text_string((NiroSpan){ sb.data, sb.len }, pw, 24);
                                    WideCharToMultiByte(CP_UTF8, 0, pw, -1, lr.prefix, (int)sizeof(lr.prefix), NULL, NULL);
                                    lr.prefix[sizeof(lr.prefix) - 1] = '\0';
                                }
                            }
                            niro_buf_free(&pb); niro_buf_free(&sb);
                        }
                        niro_buf_free(&vb);
                        if (doc->label_range_count >= cap_r) {
                            int32_t nc = cap_r ? cap_r * 2 : 8;
                            NiroPageLabelRange *nr = (NiroPageLabelRange *)realloc(doc->label_ranges, (size_t)nc * sizeof(*nr));
                            if (!nr) break;
                            doc->label_ranges = nr; cap_r = nc;
                        }
                        doc->label_ranges[doc->label_range_count++] = lr;
                    }
                }
                if (niro_pdf_dict_get(node, "Kids", &nv) && niro_core_resolve_val(doc, nv, &lsb, &rarr) &&
                    rarr.len > 0 && rarr.ptr[0] == '[') {
                    uint32_t kids[16]; int kc = 0;
                    NiroSpan ac = rarr, ke = {0};
                    while (kc < 16 && niro_pdf_array_next(&ac, &ke)) {
                        uint32_t ko = 0, kg = 0;
                        if (niro_pdf_parse_ref(ke, &ko, &kg, NULL) && ko > 0) kids[kc++] = ko;
                    }
                    for (int k = kc - 1; k >= 0 && top < 16; k--) {
                        st[top++] = (PlFrame){ kids[k], {0}, true, f.depth + 1 };
                    }
                }
                niro_buf_free(&fb);
            }
            niro_buf_free(&lsb);
            for (int32_t i = 1; i < doc->label_range_count; i++) {
                NiroPageLabelRange tmp_r = doc->label_ranges[i];
                int32_t j = i - 1;
                while (j >= 0 && doc->label_ranges[j].start_page > tmp_r.start_page) {
                    doc->label_ranges[j + 1] = doc->label_ranges[j];
                    j--;
                }
                doc->label_ranges[j + 1] = tmp_r;
            }
        }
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
    free(doc->label_ranges);
    free(doc->page_hash);
    free(doc->pages);
    free(doc->xref);
    if (doc->base) UnmapViewOfFile(doc->base);
    if (doc->h_map) CloseHandle(doc->h_map);
    if (doc->h_file && doc->h_file != INVALID_HANDLE_VALUE) CloseHandle(doc->h_file);
    free(doc);
}

bool niro_core_is_encrypted(const NiroCoreDoc *doc) { return doc && doc->is_encrypted; }
bool niro_core_has_xfa(const NiroCoreDoc *doc) { return doc && doc->has_xfa; }
bool niro_core_has_sig(const NiroCoreDoc *doc) { return doc && doc->has_sig; }

static size_t asn1_seq_total_len(const uint8_t *d, size_t max_len) {
    if (!d || max_len < 4 || d[0] != 0x30) return 0;
    if ((d[1] & 0x80) == 0) {
        size_t total = 2 + (size_t)d[1];
        return total <= max_len ? total : 0;
    }
    int nb = d[1] & 0x7F;
    if (nb == 0 || nb > 4 || (size_t)(2 + nb) > max_len) return 0;
    size_t body = 0;
    for (int i = 0; i < nb; i++) body = (body << 8) | d[2 + i];
    size_t total = (size_t)(2 + nb) + body;
    return (total >= 16 && total <= max_len) ? total : 0;
}

static bool has_sig_field_recursive(const NiroCoreDoc *doc, NiroSpan arr, int depth) {
    if (depth > 4 || arr.len == 0 || arr.ptr[0] != '[') return false;
    NiroBuf eb = {0}, kb = {0};
    NiroSpan ac = arr, el = {0};
    int guard = 0;
    bool found = false;
    while (guard++ < 128 && niro_pdf_array_next(&ac, &el)) {
        NiroSpan fd = {0}, ft = {0}, kids = {0}, karr = {0};
        char ftn[16] = {0};
        if (!niro_core_resolve_val(doc, el, &eb, &fd)) continue;
        if (niro_pdf_dict_get(fd, "FT", &ft) &&
            niro_pdf_parse_name(ft, ftn, sizeof(ftn), NULL) &&
            strcmp(ftn, "Sig") == 0) {
            found = true; break;
        }
        if (niro_pdf_dict_get(fd, "Kids", &kids) && niro_core_resolve_val(doc, kids, &kb, &karr)) {
            if (has_sig_field_recursive(doc, karr, depth + 1)) { found = true; break; }
        }
    }
    niro_buf_free(&eb); niro_buf_free(&kb);
    return found;
}

static void extract_sig_text_field(const NiroCoreDoc *doc, NiroSpan dict, const char *key, wchar_t *out, size_t cap) {
    if (!out || cap == 0) return;
    out[0] = L'\0';
    NiroSpan tv = {0}, rval = {0};
    NiroBuf tb = {0}, sb = {0};
    if (niro_pdf_dict_get(dict, key, &tv) && niro_core_resolve_val(doc, tv, &tb, &rval)) {
        rval = niro_pdf_skip_ws(rval);
        bool got = false;
        if (rval.len > 0 && rval.ptr[0] == '(') got = niro_pdf_parse_string(rval, &sb, NULL);
        else if (rval.len >= 2 && rval.ptr[0] == '<') got = niro_pdf_parse_hex_string(rval, &sb, NULL);
        if (got && sb.len > 0) niro_pdf_decode_text_string((NiroSpan){ sb.data, sb.len }, out, cap);
    }
    niro_buf_free(&tb); niro_buf_free(&sb);
}

static bool extract_sig_dict_meta(const NiroCoreDoc *doc, NiroSpan sig_dict, NiroSigMeta *out_meta, NiroBuf *out_der) {
    NiroBuf tb = {0};
    NiroSpan brv = {0}, br = {0}, cv = {0}, cval = {0};
    bool ok = false;
    if (out_meta) memset(out_meta, 0, sizeof(*out_meta));
    int64_t br_local[4] = {0};
    if (!niro_pdf_dict_get(sig_dict, "ByteRange", &brv) || !niro_core_resolve_val(doc, brv, &tb, &br) ||
        br.len == 0 || br.ptr[0] != '[') goto done;
    NiroSpan ac = br, el = {0};
    int k = 0;
    while (k < 4 && niro_pdf_array_next(&ac, &el) && niro_pdf_parse_int(el, &br_local[k], NULL)) k++;
    if (k != 4) goto done;
    if (br_local[0] < 0 || br_local[1] <= 0 || br_local[2] < 0 || br_local[3] <= 0 ||
        (uint64_t)br_local[2] + (uint64_t)br_local[3] > (uint64_t)doc->file_size) goto done;
    if (!niro_pdf_dict_get(sig_dict, "Contents", &cv) || !niro_core_resolve_val(doc, cv, &tb, &cval)) goto done;
    cval = niro_pdf_skip_ws(cval);
    if (out_der) {
        niro_buf_reset(out_der);
        if (cval.len >= 2 && cval.ptr[0] == '<') ok = niro_pdf_parse_hex_string(cval, out_der, NULL);
        else if (cval.len >= 2 && cval.ptr[0] == '(') ok = niro_pdf_parse_string(cval, out_der, NULL);
        if (ok) {
            size_t exact = asn1_seq_total_len(out_der->data, out_der->len);
            if (exact >= 16) out_der->len = exact;
            else while (out_der->len > 4 && out_der->data[out_der->len - 1] == 0) out_der->len--;
            if (out_der->len < 16) ok = false;
        }
    } else {
        ok = (cval.len >= 4);
    }
    if (ok && out_meta) {
        memcpy(out_meta->br, br_local, sizeof(br_local));
        extract_sig_text_field(doc, sig_dict, "Reason", out_meta->reason, 128);
        extract_sig_text_field(doc, sig_dict, "Location", out_meta->location, 128);
        extract_sig_text_field(doc, sig_dict, "M", out_meta->date, 48);
    }
done:
    niro_buf_free(&tb);
    return ok;
}

static bool walk_sig_fields(const NiroCoreDoc *doc, NiroSpan arr, int depth, int32_t target_idx,
                            int32_t *io_count, NiroSigMeta *out_meta, NiroBuf *out_der) {
    if (depth > 4 || arr.len == 0 || arr.ptr[0] != '[') return false;
    NiroBuf eb = {0}, vb = {0}, kb = {0};
    NiroSpan ac = arr, el = {0};
    int guard = 0;
    bool found = false;
    while (guard++ < 128 && *io_count < 16 && niro_pdf_array_next(&ac, &el)) {
        NiroSpan fd = {0}, ft = {0}, vv = {0}, vd = {0}, kids = {0}, karr = {0};
        char ftn[16] = {0};
        if (!niro_core_resolve_val(doc, el, &eb, &fd)) continue;
        if (niro_pdf_dict_get(fd, "FT", &ft) && niro_pdf_parse_name(ft, ftn, sizeof(ftn), NULL) &&
            strcmp(ftn, "Sig") == 0 && niro_pdf_dict_get(fd, "V", &vv) &&
            niro_core_resolve_val(doc, vv, &vb, &vd)) {
            if (target_idx < 0) {
                NiroSigMeta dummy;
                if (extract_sig_dict_meta(doc, vd, &dummy, NULL)) (*io_count)++;
            } else if (*io_count == target_idx) {
                found = extract_sig_dict_meta(doc, vd, out_meta, out_der);
                (*io_count)++;
                break;
            } else {
                (*io_count)++;
            }
        }
        if (niro_pdf_dict_get(fd, "Kids", &kids) && niro_core_resolve_val(doc, kids, &kb, &karr)) {
            if (walk_sig_fields(doc, karr, depth + 1, target_idx, io_count, out_meta, out_der)) {
                found = true; break;
            }
        }
    }
    niro_buf_free(&eb); niro_buf_free(&vb); niro_buf_free(&kb);
    return found;
}

int32_t niro_core_count_sigs(const NiroCoreDoc *doc) {
    if (!doc || !doc->has_sig) return 0;
    NiroBuf rb = {0}, ab = {0}, fb = {0};
    NiroSpan root = {0}, afv = {0}, afd = {0}, fldsv = {0}, fldsa = {0};
    int32_t cnt = 0;
    if (niro_core_get_obj(doc, doc->root_obj, &rb, &root) &&
        niro_pdf_dict_get(root, "AcroForm", &afv) &&
        niro_core_resolve_val(doc, afv, &ab, &afd) &&
        niro_pdf_dict_get(afd, "Fields", &fldsv) &&
        niro_core_resolve_val(doc, fldsv, &fb, &fldsa)) {
        walk_sig_fields(doc, fldsa, 0, -1, &cnt, NULL, NULL);
    }
    niro_buf_free(&rb); niro_buf_free(&ab); niro_buf_free(&fb);
    return cnt;
}

bool niro_core_get_sig_at(const NiroCoreDoc *doc, int32_t idx, NiroSigMeta *out_meta, NiroBuf *out_der) {
    if (!doc || idx < 0 || !doc->has_sig) return false;
    NiroBuf rb = {0}, ab = {0}, fb = {0};
    NiroSpan root = {0}, afv = {0}, afd = {0}, fldsv = {0}, fldsa = {0};
    int32_t cnt = 0;
    bool ok = false;
    if (niro_core_get_obj(doc, doc->root_obj, &rb, &root) &&
        niro_pdf_dict_get(root, "AcroForm", &afv) &&
        niro_core_resolve_val(doc, afv, &ab, &afd) &&
        niro_pdf_dict_get(afd, "Fields", &fldsv) &&
        niro_core_resolve_val(doc, fldsv, &fb, &fldsa)) {
        ok = walk_sig_fields(doc, fldsa, 0, idx, &cnt, out_meta, out_der);
    }
    niro_buf_free(&rb); niro_buf_free(&ab); niro_buf_free(&fb);
    return ok;
}

bool niro_core_get_first_sig(const NiroCoreDoc *doc, int64_t out_br[4], NiroBuf *out_der) {
    NiroSigMeta m;
    if (!niro_core_get_sig_at(doc, 0, &m, out_der)) return false;
    if (out_br) memcpy(out_br, m.br, sizeof(m.br));
    return true;
}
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

static void format_roman(int32_t n, bool lower, wchar_t *out, size_t cap) {
    if (n <= 0 || n >= 4000 || cap < 2) { swprintf_s(out, cap, L"%d", n); return; }
    static const int vals[] = { 1000,900,500,400,100,90,50,40,10,9,5,4,1 };
    static const wchar_t *const syms_u[] = { L"M",L"CM",L"D",L"CD",L"C",L"XC",L"L",L"XL",L"X",L"IX",L"V",L"IV",L"I" };
    static const wchar_t *const syms_l[] = { L"m",L"cm",L"d",L"cd",L"c",L"xc",L"l",L"xl",L"x",L"ix",L"v",L"iv",L"i" };
    const wchar_t *const *syms = lower ? syms_l : syms_u;
    size_t pos = 0;
    for (int i = 0; i < 13 && n > 0; i++) {
        while (n >= vals[i]) {
            const wchar_t *s = syms[i];
            while (*s && pos + 1 < cap) out[pos++] = *s++;
            n -= vals[i];
        }
    }
    out[pos] = L'\0';
}

bool niro_core_format_page_label(const NiroCoreDoc *doc, int32_t page_index, wchar_t *out, size_t cap) {
    if (!doc || !out || cap < 2 || !doc->label_ranges || doc->label_range_count <= 0) return false;
    if (page_index < 0 || page_index >= doc->page_count) return false;
    const NiroPageLabelRange *r = NULL;
    for (int32_t i = 0; i < doc->label_range_count; i++) {
        if (doc->label_ranges[i].start_page <= page_index) r = &doc->label_ranges[i];
        else break;
    }
    if (!r) return false;
    /* Ignore trivial single decimal range starting at 1 with no prefix */
    if (doc->label_range_count == 1 && r->start_page == 0 && r->style == 'D' && r->start_num == 1 && !r->prefix[0])
        return false;
    int32_t num = r->start_num + (page_index - r->start_page);
    wchar_t pfx[24] = {0}, body[32] = {0};
    if (r->prefix[0]) MultiByteToWideChar(CP_UTF8, 0, r->prefix, -1, pfx, 24);
    if (r->style == 'D') swprintf_s(body, 32, L"%d", num);
    else if (r->style == 'R') format_roman(num, false, body, 32);
    else if (r->style == 'r') format_roman(num, true, body, 32);
    else if (r->style == 'A' || r->style == 'a') {
        if (num > 0) {
            wchar_t base = (r->style == 'A') ? L'A' : L'a';
            wchar_t ch = (wchar_t)(base + ((num - 1) % 26));
            int rep = ((num - 1) / 26) + 1;
            if (rep > 8) rep = 8;
            for (int k = 0; k < rep && k + 1 < 32; k++) body[k] = ch;
        }
    }
    swprintf_s(out, cap, L"%s%s", pfx, body);
    return out[0] != L'\0';
}

int32_t niro_core_find_page_by_label(const NiroCoreDoc *doc, const wchar_t *label_w) {
    if (!doc || !label_w || !label_w[0] || !doc->label_ranges || doc->label_range_count <= 0) return -1;
    wchar_t buf[64];
    for (int32_t i = 0; i < doc->page_count; i++) {
        if (niro_core_format_page_label(doc, i, buf, 64) && _wcsicmp(buf, label_w) == 0) {
            return i;
        }
    }
    return -1;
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
