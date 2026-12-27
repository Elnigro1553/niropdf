#include "niro_core_internal.h"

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

bool niro_stream_inflate_z(const uint8_t *src, size_t src_len, NiroBuf *out, NiroInflateCtx *ic) {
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

bool niro_stream_apply_predictor(NiroBuf *buf, int predictor, int cols, int colors, int bpc) {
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

bool niro_stream_decode_ascii_hex(const uint8_t *src, size_t len, NiroBuf *out) {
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

bool niro_stream_decode_ascii85(const uint8_t *src, size_t len, NiroBuf *out) {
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

/* PDF 1.7 §7.4.4 LZWDecode (9..12-bit variable-width MSB-first codes, bounded 64 MB cap) */
bool niro_stream_decode_lzw(const uint8_t *src, size_t len, NiroBuf *out, int early_change) {
    if (!src || len == 0 || !out) return false;
    niro_buf_reset(out);
    if (!niro_buf_reserve(out, len < 1024 ? 4096 : len * 2)) return false;

    uint16_t prefix[4096];
    uint8_t  suffix[4096];
    uint8_t  stack[4096];
    int next_code = 258;
    int code_bits = 9;
    int prev_code = -1;
    uint8_t first_char = 0;

    uint32_t bitbuf = 0;
    int bits_in = 0;
    size_t pos = 0;
    const size_t max_out = 64u * 1024u * 1024u;
    int ec = early_change ? 1 : 0;

    for (;;) {
        while (bits_in < code_bits) {
            if (pos >= len) return (out->len > 0);
            bitbuf = (bitbuf << 8) | src[pos++];
            bits_in += 8;
        }
        bits_in -= code_bits;
        int code = (int)((bitbuf >> bits_in) & ((1u << code_bits) - 1u));

        if (code == 257) return true; /* EOD */
        if (code == 256) {            /* Clear table */
            next_code = 258;
            code_bits = 9;
            prev_code = -1;
            continue;
        }

        int sp = 0;
        int cur = code;
        if (prev_code < 0) {
            if (code >= 256) return false;
            stack[sp++] = (uint8_t)code;
            first_char = (uint8_t)code;
            prev_code = code;
        } else {
            if (cur == next_code) {
                stack[sp++] = first_char;
                cur = prev_code;
            } else if (cur > next_code) {
                return false;
            }
            while (cur >= 256 && sp < 4095) {
                stack[sp++] = suffix[cur];
                cur = prefix[cur];
            }
            if (cur >= 256 || sp >= 4095) return false;
            first_char = (uint8_t)cur;
            stack[sp++] = first_char;

            if (next_code < 4096) {
                prefix[next_code] = (uint16_t)prev_code;
                suffix[next_code] = first_char;
                next_code++;
                if (next_code == 512 - ec && code_bits < 10) code_bits = 10;
                else if (next_code == 1024 - ec && code_bits < 11) code_bits = 11;
                else if (next_code == 2048 - ec && code_bits < 12) code_bits = 12;
            }
            prev_code = code;
        }

        if (out->len + (size_t)sp > max_out) return false;
        if (out->cap < out->len + (size_t)sp + 1) {
            size_t nc = out->cap ? out->cap * 2 : 4096;
            while (nc < out->len + (size_t)sp + 1) nc *= 2;
            if (!niro_buf_reserve(out, nc)) return false;
        }
        while (sp > 0) out->data[out->len++] = stack[--sp];
    }
}

