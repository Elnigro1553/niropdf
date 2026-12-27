#include "niro_core_internal.h"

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

static inline bool is_pdf_delim(uint8_t c) {
    return c == '(' || c == ')' || c == '<' || c == '>' ||
           c == '[' || c == ']' || c == '{' || c == '}' ||
           c == '/' || c == '%';
}

static inline bool is_pdf_digit(uint8_t c) {
    return c >= '0' && c <= '9';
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

