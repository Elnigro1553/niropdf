#include "niro_core.h"
#include "zlib.h"

/* Compact 8-byte XRef entry layout (uint64_t):
 *   type = entry & 3
 *     0: free
 *     1: uncompressed object at file byte offset = (entry >> 2)
 *     2: compressed object inside ObjStm = (entry >> 24), index = ((entry >> 2) & 0x3FFFFFULL)
 */
#define XREF_TYPE_MASK  3ULL
#define XREF_FREE       0ULL
#define XREF_OFFSET     1ULL
#define XREF_OBJSTM     2ULL

#define OBJSTM_CACHE_SLOTS 2
#define MAX_RECURSION_DEPTH 16

typedef struct ObjStmSlot {
    uint32_t obj_num;
    uint32_t first;
    uint32_t count;
    uint32_t last_use;
    NiroBuf data;
    uint32_t *obj_ids;
    uint32_t *obj_offs;
} ObjStmSlot;

typedef struct PageObjHashSlot {
    uint32_t obj_num; /* 0 = empty */
    int32_t page_index;
} PageObjHashSlot;

struct NiroCoreDoc {
    wchar_t path_w[MAX_PATH * 2];
    HANDLE h_file;
    HANDLE h_map;
    const uint8_t *base;
    size_t file_size;

    /* 8-byte/object compact XRef table */
    uint64_t *xref;
    uint32_t xref_count;
    uint32_t root_obj;
    bool is_encrypted;

    /* Flattened page tree */
    NiroPageInfo *pages;
    int32_t page_count;
    int32_t page_cap;

    /* O(1) obj_num -> page_index map */
    PageObjHashSlot *page_hash;
    uint32_t page_hash_mask;

    /* Thread-safe 2-slot LRU ObjStm cache */
    CRITICAL_SECTION objstm_cs;
    ObjStmSlot objstm_cache[OBJSTM_CACHE_SLOTS];
    uint32_t objstm_tick;
};

/* --- NiroBuf helpers --- */

bool niro_buf_reserve(NiroBuf *b, size_t need) {
    if (!b) return false;
    if (need <= b->cap) return true;
    size_t ncap = b->cap ? b->cap : 4096;
    while (ncap < need) {
        if (ncap > (SIZE_MAX >> 1)) { ncap = need; break; }
        ncap *= 2;
    }
    uint8_t *np;
    if (b->heap) {
        np = (uint8_t *)(b->data ? HeapReAlloc(b->heap, 0, b->data, ncap)
                                 : HeapAlloc(b->heap, 0, ncap));
    } else {
        np = (uint8_t *)realloc(b->data, ncap);
    }
    if (!np) return false;
    b->data = np;
    b->cap = ncap;
    return true;
}

bool niro_buf_append(NiroBuf *b, const void *src, size_t n) {
    if (!b) return false;
    if (n == 0) return true;
    if (!niro_buf_reserve(b, b->len + n + 1)) return false;
    memcpy(b->data + b->len, src, n);
    b->len += n;
    b->data[b->len] = '\0';
    return true;
}

/* --- Low-level zero-copy PDF tokenizer --- */

static inline bool is_pdf_ws(uint8_t c) {
    return c == 0 || c == '\t' || c == '\n' || c == '\f' || c == '\r' || c == ' ';
}

static inline bool is_pdf_delim(uint8_t c) {
    return c == '(' || c == ')' || c == '<' || c == '>' ||
           c == '[' || c == ']' || c == '{' || c == '}' ||
           c == '/' || c == '%';
}

static inline bool is_pdf_digit(uint8_t c) {
    return c >= '0' && c <= '9';
}

static inline int hex_val(uint8_t c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

NiroSpan niro_pdf_skip_ws(NiroSpan s) {
    while (s.len > 0) {
        uint8_t c = s.ptr[0];
        if (is_pdf_ws(c)) { s.ptr++; s.len--; continue; }
        if (c == '%') {
            while (s.len > 0 && s.ptr[0] != '\n' && s.ptr[0] != '\r') { s.ptr++; s.len--; }
            continue;
        }
        break;
    }
    return s;
}

bool niro_pdf_parse_name(NiroSpan s, char *out, size_t cap, NiroSpan *rest) {
    s = niro_pdf_skip_ws(s);
    if (s.len == 0 || s.ptr[0] != '/') return false;
    s.ptr++; s.len--;
    size_t n = 0;
    while (s.len > 0) {
        uint8_t c = s.ptr[0];
        if (is_pdf_ws(c) || is_pdf_delim(c)) break;
        if (c == '#' && s.len >= 3) {
            int h0 = hex_val(s.ptr[1]);
            int h1 = hex_val(s.ptr[2]);
            if (h0 >= 0 && h1 >= 0) {
                if (out && n + 1 < cap) out[n++] = (char)((h0 << 4) | h1);
                s.ptr += 3; s.len -= 3;
                continue;
            }
        }
        if (out && n + 1 < cap) out[n++] = (char)c;
        s.ptr++; s.len--;
    }
    if (out && cap > 0) out[n] = '\0';
    if (rest) *rest = s;
    return true;
}

bool niro_pdf_parse_number(NiroSpan s, double *out, NiroSpan *rest) {
    s = niro_pdf_skip_ws(s);
    if (s.len == 0) return false;
    size_t i = 0;
    bool neg = false;
    if (s.ptr[i] == '+' || s.ptr[i] == '-') {
        neg = (s.ptr[i] == '-');
        i++;
    }
    bool has_digit = false;
    double val = 0.0;
    while (i < s.len && is_pdf_digit(s.ptr[i])) {
        has_digit = true;
        val = val * 10.0 + (double)(s.ptr[i] - '0');
        i++;
    }
    if (i < s.len && s.ptr[i] == '.') {
        i++;
        double frac = 0.1;
        while (i < s.len && is_pdf_digit(s.ptr[i])) {
            has_digit = true;
            val += (double)(s.ptr[i] - '0') * frac;
            frac *= 0.1;
            i++;
        }
    }
    if (!has_digit) return false;
    if (neg) val = -val;
    if (out) *out = val;
    if (rest) { rest->ptr = s.ptr + i; rest->len = s.len - i; }
    return true;
}

bool niro_pdf_parse_int(NiroSpan s, int64_t *out, NiroSpan *rest) {
    s = niro_pdf_skip_ws(s);
    if (s.len == 0) return false;
    size_t i = 0;
    bool neg = false;
    if (s.ptr[i] == '+' || s.ptr[i] == '-') {
        neg = (s.ptr[i] == '-');
        i++;
    }
    if (i >= s.len || !is_pdf_digit(s.ptr[i])) return false;
    uint64_t val = 0;
    while (i < s.len && is_pdf_digit(s.ptr[i])) {
        val = val * 10ULL + (uint64_t)(s.ptr[i] - '0');
        i++;
    }
    if (i < s.len && s.ptr[i] == '.') return false;
    if (out) *out = neg ? -(int64_t)val : (int64_t)val;
    if (rest) { rest->ptr = s.ptr + i; rest->len = s.len - i; }
    return true;
}

bool niro_pdf_parse_ref(NiroSpan s, uint32_t *out_obj, uint32_t *out_gen, NiroSpan *rest) {
    int64_t obj = 0, gen = 0;
    NiroSpan r1 = s, r2 = s;
    if (!niro_pdf_parse_int(s, &obj, &r1) || obj <= 0 || obj > 0xFFFFFFFFLL) return false;
    if (!niro_pdf_parse_int(r1, &gen, &r2) || gen < 0 || gen > 0xFFFFLL) return false;
    r2 = niro_pdf_skip_ws(r2);
    if (r2.len == 0 || r2.ptr[0] != 'R') return false;
    if (r2.len >= 2 && !is_pdf_ws(r2.ptr[1]) && !is_pdf_delim(r2.ptr[1])) return false;
    r2.ptr++; r2.len--;
    if (out_obj) *out_obj = (uint32_t)obj;
    if (out_gen) *out_gen = (uint32_t)gen;
    if (rest) *rest = r2;
    return true;
}

bool niro_pdf_parse_string(NiroSpan s, NiroBuf *out, NiroSpan *rest) {
    s = niro_pdf_skip_ws(s);
    if (s.len == 0 || s.ptr[0] != '(') return false;
    s.ptr++; s.len--;
    if (out) niro_buf_reset(out);
    int depth = 1;
    while (s.len > 0 && depth > 0) {
        uint8_t c = s.ptr[0];
        s.ptr++; s.len--;
        if (c == '\\') {
            if (s.len == 0) break;
            uint8_t e = s.ptr[0];
            s.ptr++; s.len--;
            uint8_t ch = e;
            if (e == 'n') ch = '\n';
            else if (e == 'r') ch = '\r';
            else if (e == 't') ch = '\t';
            else if (e == 'b') ch = '\b';
            else if (e == 'f') ch = '\f';
            else if (e == '(' || e == ')' || e == '\\') ch = e;
            else if (e == '\r') {
                if (s.len > 0 && s.ptr[0] == '\n') { s.ptr++; s.len--; }
                continue;
            } else if (e == '\n') {
                continue;
            } else if (e >= '0' && e <= '7') {
                unsigned int ov = (unsigned int)(e - '0');
                for (int k = 0; k < 2 && s.len > 0 && s.ptr[0] >= '0' && s.ptr[0] <= '7'; k++) {
                    ov = (ov << 3) | (unsigned int)(s.ptr[0] - '0');
                    s.ptr++; s.len--;
                }
                ch = (uint8_t)(ov & 0xFFu);
            }
            if (out) niro_buf_append(out, &ch, 1);
        } else if (c == '(') {
            depth++;
            if (out) niro_buf_append(out, &c, 1);
        } else if (c == ')') {
            depth--;
            if (depth > 0 && out) niro_buf_append(out, &c, 1);
        } else if (c == '\r') {
            if (s.len > 0 && s.ptr[0] == '\n') { s.ptr++; s.len--; }
            uint8_t lf = '\n';
            if (out) niro_buf_append(out, &lf, 1);
        } else {
            if (out) niro_buf_append(out, &c, 1);
        }
    }
    if (rest) *rest = s;
    return true;
}

bool niro_pdf_parse_hex_string(NiroSpan s, NiroBuf *out, NiroSpan *rest) {
    s = niro_pdf_skip_ws(s);
    if (s.len < 2 || s.ptr[0] != '<' || s.ptr[1] == '<') return false;
    s.ptr++; s.len--;
    if (out) niro_buf_reset(out);
    int hi = -1;
    while (s.len > 0) {
        uint8_t c = s.ptr[0];
        s.ptr++; s.len--;
        if (c == '>') break;
        if (is_pdf_ws(c)) continue;
        int hv = hex_val(c);
        if (hv < 0) continue;
        if (hi < 0) hi = hv;
        else {
            uint8_t b = (uint8_t)((hi << 4) | hv);
            if (out) niro_buf_append(out, &b, 1);
            hi = -1;
        }
    }
    if (hi >= 0) {
        uint8_t b = (uint8_t)(hi << 4);
        if (out) niro_buf_append(out, &b, 1);
    }
    if (rest) *rest = s;
    return true;
}

static NiroSpan skip_nested_delim(NiroSpan s, bool is_dict) {
    int depth = 1;
    if (is_dict) { s.ptr += 2; s.len -= 2; }
    else { s.ptr++; s.len--; }
    while (s.len > 0 && depth > 0) {
        uint8_t c = s.ptr[0];
        if (c == '%') {
            while (s.len > 0 && s.ptr[0] != '\n' && s.ptr[0] != '\r') { s.ptr++; s.len--; }
            continue;
        }
        if (c == '(') {
            NiroSpan r = s;
            niro_pdf_parse_string(s, NULL, &r);
            s = r;
            continue;
        }
        if (is_dict) {
            if (s.len >= 2 && s.ptr[0] == '<' && s.ptr[1] == '<') { depth++; s.ptr += 2; s.len -= 2; continue; }
            if (s.len >= 2 && s.ptr[0] == '>' && s.ptr[1] == '>') { depth--; s.ptr += 2; s.len -= 2; continue; }
        } else {
            if (c == '[') { depth++; s.ptr++; s.len--; continue; }
            if (c == ']') { depth--; s.ptr++; s.len--; continue; }
        }
        s.ptr++; s.len--;
    }
    return s;
}

NiroSpan niro_pdf_skip_value(NiroSpan s) {
    s = niro_pdf_skip_ws(s);
    if (s.len == 0) return s;
    uint8_t c = s.ptr[0];
    if (c == '(') {
        NiroSpan r = s;
        niro_pdf_parse_string(s, NULL, &r);
        return r;
    }
    if (c == '<') {
        if (s.len >= 2 && s.ptr[1] == '<') return skip_nested_delim(s, true);
        NiroSpan r = s;
        niro_pdf_parse_hex_string(s, NULL, &r);
        return r;
    }
    if (c == '[') return skip_nested_delim(s, false);
    if (c == '/') {
        NiroSpan r = s;
        niro_pdf_parse_name(s, NULL, 0, &r);
        return r;
    }
    /* Check indirect reference N G R */
    NiroSpan rref = s;
    if (niro_pdf_parse_ref(s, NULL, NULL, &rref)) return rref;
    /* Regular token */
    while (s.len > 0 && !is_pdf_ws(s.ptr[0]) && !is_pdf_delim(s.ptr[0])) {
        s.ptr++; s.len--;
    }
    return s;
}

bool niro_pdf_dict_get(NiroSpan dict, const char *key, NiroSpan *out_val) {
    dict = niro_pdf_skip_ws(dict);
    if (dict.len < 4 || dict.ptr[0] != '<' || dict.ptr[1] != '<' || !key) return false;
    NiroSpan p = { dict.ptr + 2, dict.len - 2 };
    while (p.len > 0) {
        p = niro_pdf_skip_ws(p);
        if (p.len >= 2 && p.ptr[0] == '>' && p.ptr[1] == '>') return false;
        char kbuf[128];
        NiroSpan after_k = p;
        if (!niro_pdf_parse_name(p, kbuf, sizeof(kbuf), &after_k)) return false;
        after_k = niro_pdf_skip_ws(after_k);
        NiroSpan val_end = niro_pdf_skip_value(after_k);
        if (val_end.ptr == after_k.ptr) return false;
        if (strcmp(kbuf, key) == 0) {
            if (out_val) {
                out_val->ptr = after_k.ptr;
                out_val->len = (size_t)(val_end.ptr - after_k.ptr);
            }
            return true;
        }
        p = val_end;
    }
    return false;
}

bool niro_pdf_array_next(NiroSpan *arr_cursor, NiroSpan *out_elem) {
    if (!arr_cursor) return false;
    NiroSpan p = niro_pdf_skip_ws(*arr_cursor);
    if (p.len == 0 || p.ptr[0] == ']') return false;
    if (p.ptr[0] == '[') {
        p.ptr++; p.len--;
        p = niro_pdf_skip_ws(p);
        if (p.len == 0 || p.ptr[0] == ']') { *arr_cursor = p; return false; }
    }
    NiroSpan end = niro_pdf_skip_value(p);
    if (end.ptr == p.ptr) return false;
    if (out_elem) {
        out_elem->ptr = p.ptr;
        out_elem->len = (size_t)(end.ptr - p.ptr);
    }
    *arr_cursor = end;
    return true;
}

bool niro_pdf_parse_rect(NiroSpan arr, NiroRectF *out_r) {
    if (!out_r) return false;
    NiroSpan c = niro_pdf_skip_ws(arr);
    if (c.len < 2 || c.ptr[0] != '[') return false;
    c.ptr++; c.len--;
    double v[4] = {0};
    for (int i = 0; i < 4; i++) {
        NiroSpan elem = {0};
        if (!niro_pdf_array_next(&c, &elem)) return false;
        if (!niro_pdf_parse_number(elem, &v[i], NULL)) return false;
    }
    out_r->x0 = (float)(v[0] < v[2] ? v[0] : v[2]);
    out_r->y0 = (float)(v[1] < v[3] ? v[1] : v[3]);
    out_r->x1 = (float)(v[0] > v[2] ? v[0] : v[2]);
    out_r->y1 = (float)(v[1] > v[3] ? v[1] : v[3]);
    return (out_r->x1 > out_r->x0 && out_r->y1 > out_r->y0);
}

/* PDFDocEncoding minimal mapping for bytes 0x80..0x9F */
static const uint16_t k_pdfdoc_80_9f[32] = {
    0x2022, 0x2020, 0x2021, 0x2026, 0x2014, 0x2013, 0x0192, 0x2044,
    0x2039, 0x203A, 0x2212, 0x2030, 0x201E, 0x201C, 0x201D, 0x2018,
    0x2019, 0x201A, 0x2122, 0xFB01, 0xFB02, 0x0141, 0x0152, 0x0160,
    0x0178, 0x017D, 0x0131, 0x0142, 0x0153, 0x0161, 0x017E, 0x0020
};

bool niro_pdf_decode_text_string(NiroSpan raw_bytes, wchar_t *out_w, size_t cap) {
    if (!out_w || cap == 0) return false;
    out_w[0] = L'\0';
    if (!raw_bytes.ptr || raw_bytes.len == 0) return true;
    size_t n = 0;
    if (raw_bytes.len >= 2 && raw_bytes.ptr[0] == 0xFE && raw_bytes.ptr[1] == 0xFF) {
        /* UTF-16BE */
        for (size_t i = 2; i + 1 < raw_bytes.len && n + 1 < cap; i += 2) {
            uint16_t ch = (uint16_t)(((uint16_t)raw_bytes.ptr[i] << 8) | raw_bytes.ptr[i + 1]);
            if (ch == 0) continue;
            out_w[n++] = (wchar_t)ch;
        }
    } else if (raw_bytes.len >= 3 && raw_bytes.ptr[0] == 0xEF && raw_bytes.ptr[1] == 0xBB && raw_bytes.ptr[2] == 0xBF) {
        /* UTF-8 */
        char *tmp = (char *)malloc(raw_bytes.len - 2);
        if (!tmp) return false;
        memcpy(tmp, raw_bytes.ptr + 3, raw_bytes.len - 3);
        tmp[raw_bytes.len - 3] = '\0';
        wchar_t *w = niro_utf8_to_wide(tmp);
        free(tmp);
        if (w) { wcsncpy_s(out_w, cap, w, _TRUNCATE); free(w); }
        return true;
    } else {
        for (size_t i = 0; i < raw_bytes.len && n + 1 < cap; i++) {
            uint8_t b = raw_bytes.ptr[i];
            if (b >= 0x80 && b <= 0x9F) out_w[n++] = (wchar_t)k_pdfdoc_80_9f[b - 0x80];
            else out_w[n++] = (wchar_t)b;
        }
    }
    out_w[n] = L'\0';
    return true;
}

/* --- Flate / ASCIIHex / ASCII85 / Predictor decompression --- */

/* --- Reusable zlib inflate context --- */

struct NiroInflateCtx {
    HANDLE heap;
    z_stream zs;
    bool initialized;
};

static voidpf nr_z_alloc(voidpf opaque, uInt items, uInt size) {
    SIZE_T bytes = (SIZE_T)items * (SIZE_T)size;
    HANDLE h = (HANDLE)opaque;
    return h ? HeapAlloc(h, 0, bytes) : malloc((size_t)bytes);
}

static void nr_z_free(voidpf opaque, voidpf address) {
    if (!address) return;
    HANDLE h = (HANDLE)opaque;
    if (h) HeapFree(h, 0, address);
    else free(address);
}

NiroInflateCtx *niro_inflate_ctx_create(HANDLE heap) {
    NiroInflateCtx *ic = (NiroInflateCtx *)(heap ? HeapAlloc(heap, HEAP_ZERO_MEMORY, sizeof(NiroInflateCtx))
                                                 : calloc(1, sizeof(NiroInflateCtx)));
    if (!ic) return NULL;
    ic->heap = heap;
    return ic;
}

void niro_inflate_ctx_destroy(NiroInflateCtx *ic) {
    if (!ic) return;
    if (ic->initialized) inflateEnd(&ic->zs);
    HANDLE h = ic->heap;
    if (h) HeapFree(h, 0, ic);
    else free(ic);
}

static bool inflate_zlib_ctx(const uint8_t *src, size_t src_len, NiroBuf *out, NiroInflateCtx *ic) {
    if (!src || src_len == 0 || !out) return false;
    niro_buf_reset(out);
    if (!niro_buf_reserve(out, src_len < 1024 ? 4096 : src_len * 3)) return false;

    z_stream local_zs;
    z_stream *zs = ic ? &ic->zs : &local_zs;
    bool using_ctx = (ic != NULL);

    if (using_ctx && ic->initialized) {
        if (inflateReset(zs) != Z_OK) {
            inflateEnd(zs);
            ic->initialized = false;
        }
    }
    if (!using_ctx || !ic->initialized) {
        memset(zs, 0, sizeof(*zs));
        zs->zalloc = nr_z_alloc;
        zs->zfree  = nr_z_free;
        zs->opaque = (voidpf)(using_ctx ? ic->heap : out->heap);
        if (inflateInit(zs) != Z_OK) return false;
        if (using_ctx) ic->initialized = true;
    }

    zs->next_in = (Bytef *)src;
    zs->avail_in = (uInt)(src_len > 0xFFFFFFFFULL ? 0xFFFFFFFFU : src_len);

    bool ok = false;
    const size_t max_out = 64u * 1024u * 1024u; /* 64 MB safety cap */
    for (;;) {
        if (out->len >= max_out) break;
        if (out->cap - out->len < 4096) {
            if (!niro_buf_reserve(out, out->cap * 2)) break;
        }
        size_t avail = out->cap - out->len - 1;
        if (avail > 0x10000000ULL) avail = 0x10000000ULL;
        zs->next_out = (Bytef *)(out->data + out->len);
        zs->avail_out = (uInt)avail;
        int rc = inflate(zs, Z_NO_FLUSH);
        out->len = (size_t)zs->total_out;
        if (rc == Z_STREAM_END) { ok = true; break; }
        if (rc == Z_OK) continue;
        if (rc == Z_BUF_ERROR && out->len > 0) { ok = true; break; }
        break;
    }
    if (!using_ctx) inflateEnd(zs);

    if (!ok && out->len == 0 && src_len >= 2) {
        z_stream rzs;
        memset(&rzs, 0, sizeof(rzs));
        rzs.zalloc = nr_z_alloc;
        rzs.zfree  = nr_z_free;
        rzs.opaque = (voidpf)(using_ctx ? ic->heap : out->heap);
        rzs.next_in = (Bytef *)src;
        rzs.avail_in = (uInt)(src_len > 0xFFFFFFFFULL ? 0xFFFFFFFFU : src_len);
        if (inflateInit2(&rzs, -MAX_WBITS) == Z_OK) {
            niro_buf_reset(out);
            for (;;) {
                if (out->len >= max_out) break;
                if (out->cap - out->len < 4096) {
                    if (!niro_buf_reserve(out, out->cap * 2)) break;
                }
                rzs.next_out = (Bytef *)(out->data + out->len);
                rzs.avail_out = (uInt)(out->cap - out->len - 1);
                int rc = inflate(&rzs, Z_NO_FLUSH);
                out->len = (size_t)rzs.total_out;
                if (rc == Z_STREAM_END) { ok = true; break; }
                if (rc != Z_OK) break;
            }
            inflateEnd(&rzs);
        }
    }
    if (out->data && out->len < out->cap) out->data[out->len] = '\0';
    return ok;
}

static uint8_t paeth(uint8_t a, uint8_t b, uint8_t c) {
    int p = (int)a + (int)b - (int)c;
    int pa = abs(p - (int)a);
    int pb = abs(p - (int)b);
    int pc = abs(p - (int)c);
    if (pa <= pb && pa <= pc) return a;
    if (pb <= pc) return b;
    return c;
}

static bool apply_predictor(NiroBuf *buf, int predictor, int cols, int colors, int bpc) {
    if (predictor <= 1 || cols <= 0 || colors <= 0 || bpc <= 0) return true;
    size_t bpp = (size_t)((colors * bpc + 7) / 8);
    if (bpp == 0) bpp = 1;
    size_t row_bytes = (size_t)(((int64_t)cols * colors * bpc + 7) / 8);
    if (row_bytes == 0) return true;

    if (predictor >= 10 && predictor <= 15) {
        size_t stride = row_bytes + 1;
        size_t rows = buf->len / stride;
        if (rows == 0) return true;
        uint8_t *out = (uint8_t *)(buf->heap ? HeapAlloc(buf->heap, 0, rows * row_bytes + 1)
                                             : malloc(rows * row_bytes + 1));
        if (!out) return false;
        for (size_t r = 0; r < rows; r++) {
            uint8_t ftype = buf->data[r * stride];
            const uint8_t *src = buf->data + r * stride + 1;
            uint8_t *dst = out + r * row_bytes;
            const uint8_t *prev = (r > 0) ? (out + (r - 1) * row_bytes) : NULL;
            for (size_t i = 0; i < row_bytes; i++) {
                uint8_t left = (i >= bpp) ? dst[i - bpp] : 0;
                uint8_t up   = prev ? prev[i] : 0;
                uint8_t upl  = (prev && i >= bpp) ? prev[i - bpp] : 0;
                uint8_t v = src[i];
                switch (ftype) {
                    case 0: dst[i] = v; break;
                    case 1: dst[i] = (uint8_t)(v + left); break;
                    case 2: dst[i] = (uint8_t)(v + up); break;
                    case 3: dst[i] = (uint8_t)(v + ((left + up) >> 1)); break;
                    case 4: dst[i] = (uint8_t)(v + paeth(left, up, upl)); break;
                    default: dst[i] = v; break;
                }
            }
        }
        if (buf->heap) HeapFree(buf->heap, 0, buf->data);
        else free(buf->data);
        buf->data = out;
        buf->len = rows * row_bytes;
        buf->cap = buf->len + 1;
        buf->data[buf->len] = '\0';
        return true;
    }

    if (predictor == 2 && bpc == 8) {
        size_t rows = buf->len / row_bytes;
        for (size_t r = 0; r < rows; r++) {
            uint8_t *dst = buf->data + r * row_bytes;
            for (size_t i = bpp; i < row_bytes; i++) {
                dst[i] = (uint8_t)(dst[i] + dst[i - bpp]);
            }
        }
        return true;
    }
    return true;
}

static bool decode_ascii_hex(const uint8_t *src, size_t len, NiroBuf *out) {
    niro_buf_reset(out);
    int hi = -1;
    for (size_t i = 0; i < len; i++) {
        uint8_t c = src[i];
        if (c == '>') break;
        if (is_pdf_ws(c)) continue;
        int hv = hex_val(c);
        if (hv < 0) return false;
        if (hi < 0) hi = hv;
        else {
            uint8_t b = (uint8_t)((hi << 4) | hv);
            if (!niro_buf_append(out, &b, 1)) return false;
            hi = -1;
        }
    }
    if (hi >= 0) {
        uint8_t b = (uint8_t)(hi << 4);
        if (!niro_buf_append(out, &b, 1)) return false;
    }
    return true;
}

static bool decode_ascii85(const uint8_t *src, size_t len, NiroBuf *out) {
    niro_buf_reset(out);
    uint32_t tuple = 0;
    int count = 0;
    for (size_t i = 0; i < len; i++) {
        uint8_t c = src[i];
        if (is_pdf_ws(c)) continue;
        if (c == '~') break;
        if (c == 'z' && count == 0) {
            uint8_t z[4] = {0, 0, 0, 0};
            if (!niro_buf_append(out, z, 4)) return false;
            continue;
        }
        if (c < '!' || c > 'u') return false;
        tuple = tuple * 85u + (uint32_t)(c - '!');
        count++;
        if (count == 5) {
            uint8_t b[4] = { (uint8_t)(tuple >> 24), (uint8_t)(tuple >> 16), (uint8_t)(tuple >> 8), (uint8_t)tuple };
            if (!niro_buf_append(out, b, 4)) return false;
            tuple = 0; count = 0;
        }
    }
    if (count > 1) {
        for (int k = count; k < 5; k++) tuple = tuple * 85u + 84u;
        uint8_t b[4] = { (uint8_t)(tuple >> 24), (uint8_t)(tuple >> 16), (uint8_t)(tuple >> 8), (uint8_t)tuple };
        if (!niro_buf_append(out, b, (size_t)(count - 1))) return false;
    }
    return true;
}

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

static bool extract_stream_dict_and_data(NiroSpan obj_body, const uint8_t *file_base, size_t file_size,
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
            if (extract_stream_dict_and_data((NiroSpan){ r.ptr, r.len }, doc->base, doc->file_size, NULL, &st_raw)) {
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

static bool parse_xref_stream(NiroCoreDoc *doc, uint64_t offset, int depth) {
    if (depth > 32 || offset >= doc->file_size) return false;
    NiroSpan body = {0};
    if (!get_raw_obj_body_at_offset(doc, offset, &body)) return false;

    NiroSpan dict = {0}, raw = {0};
    if (!extract_stream_dict_and_data(body, doc->base, doc->file_size, &dict, &raw)) return false;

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
            if (!inflate_zlib_ctx(raw.ptr, raw.len, &dec, NULL)) { niro_buf_free(&dec); return false; }
            int pred = 1, cols = 1, colors = 1, bpc = 8;
            parse_decode_parms(dict, &pred, &cols, &colors, &bpc);
            if (!apply_predictor(&dec, pred, cols, colors, bpc)) { niro_buf_free(&dec); return false; }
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
        parse_xref_stream(doc, (uint64_t)prev_off, depth + 1);
    }
    return true;
}

static bool parse_classic_xref(NiroCoreDoc *doc, uint64_t offset, int depth) {
    if (depth > 32 || offset >= doc->file_size) return false;
    NiroSpan s = { doc->base + offset, doc->file_size - (size_t)offset };
    s = niro_pdf_skip_ws(s);
    if (s.len >= 4 && memcmp(s.ptr, "xref", 4) != 0) {
        return parse_xref_stream(doc, offset, depth);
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
        parse_xref_stream(doc, (uint64_t)xrstm, depth + 1);
    }
    int64_t prev = -1;
    if (niro_pdf_dict_get(trailer, "Prev", &tv) && niro_pdf_parse_int(tv, &prev, NULL) && prev > 0) {
        parse_classic_xref(doc, (uint64_t)prev, depth + 1);
    }
    return true;
}

static bool find_startxref(const uint8_t *base, size_t size, uint64_t *out_off) {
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
    if (!extract_stream_dict_and_data(body, doc->base, doc->file_size, &dict, &raw)) return NULL;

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
            ok = inflate_zlib_ctx(src, slen, &step, ic);
            if (ok) {
                int pred = 1, cols = 1, colors = 1, bpc = 8;
                parse_decode_parms(dict, &pred, &cols, &colors, &bpc);
                ok = apply_predictor(&step, pred, cols, colors, bpc);
            }
        } else if (strcmp(filters[i], "ASCIIHexDecode") == 0 || strcmp(filters[i], "AHx") == 0) {
            ok = decode_ascii_hex(src, slen, &step);
        } else if (strcmp(filters[i], "ASCII85Decode") == 0 || strcmp(filters[i], "A85") == 0) {
            ok = decode_ascii85(src, slen, &step);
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
    if (!find_startxref(base, size, &startxref) || !parse_classic_xref(doc, startxref, 0)) {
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
