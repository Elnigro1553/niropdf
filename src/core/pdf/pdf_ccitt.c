#include "niro_core_internal.h"

/* Compact ITU-T T.6 (CCITT Group 4, K = -1) 1-bit bi-level decoder for scanned PDFs.
 * Strictly bounded against hostile runs/dimensions; returns false on malformed streams so
 * niro_fallback.exe can handle exotic fax modes (e.g. K >= 0 / damaged lines). */

typedef struct CcittBits {
    const uint8_t *data;
    size_t len;
    size_t bit_pos;
} CcittBits;

static inline int cc_peek_bit(const CcittBits *b, size_t off) {
    size_t idx = b->bit_pos + off;
    size_t byte_i = idx >> 3;
    if (byte_i >= b->len) return -1;
    return (b->data[byte_i] >> (7 - (idx & 7))) & 1;
}

typedef struct CcCode { uint16_t bits; uint8_t len; uint16_t run; } CcCode;

static const CcCode k_white_term[] = {
    {0x35,8,0},{0x07,6,1},{0x07,4,2},{0x08,4,3},{0x0B,4,4},{0x0C,4,5},{0x0E,4,6},{0x0F,4,7},
    {0x13,5,8},{0x14,5,9},{0x07,5,10},{0x08,5,11},{0x08,6,12},{0x03,6,13},{0x34,6,14},{0x35,6,15},
    {0x2A,6,16},{0x2B,6,17},{0x27,7,18},{0x0C,7,19},{0x08,7,20},{0x17,7,21},{0x03,7,22},{0x04,7,23},
    {0x28,7,24},{0x2B,7,25},{0x13,7,26},{0x24,7,27},{0x18,7,28},{0x02,8,29},{0x03,8,30},{0x1A,8,31},
    {0x1B,8,32},{0x12,8,33},{0x13,8,34},{0x14,8,35},{0x15,8,36},{0x16,8,37},{0x17,8,38},{0x28,8,39},
    {0x29,8,40},{0x2A,8,41},{0x2B,8,42},{0x2C,8,43},{0x2D,8,44},{0x04,8,45},{0x05,8,46},{0x0A,8,47},
    {0x0B,8,48},{0x52,8,49},{0x53,8,50},{0x54,8,51},{0x55,8,52},{0x24,8,53},{0x25,8,54},{0x58,8,55},
    {0x59,8,56},{0x5A,8,57},{0x5B,8,58},{0x4A,8,59},{0x4B,8,60},{0x32,8,61},{0x33,8,62},{0x34,8,63}
};
static const CcCode k_white_make[] = {
    {0x1B,5,64},{0x12,5,128},{0x17,6,192},{0x37,7,256},{0x36,8,320},{0x37,8,384},{0x64,8,448},{0x65,8,512},
    {0x68,8,576},{0x67,8,640},{0xCC,9,704},{0xCD,9,768},{0xD2,9,832},{0xD3,9,896},{0xD4,9,960},{0xD5,9,1024},
    {0xD6,9,1088},{0xD7,9,1152},{0xD8,9,1216},{0xD9,9,1280},{0xDA,9,1344},{0xDB,9,1408},{0x98,9,1472},{0x99,9,1536},
    {0x9A,9,1600},{0x18,6,1664},{0x9B,9,1728},
    {0x08,11,1792},{0x0C,11,1856},{0x0D,11,1920},{0x12,12,1984},{0x13,12,2048},{0x14,12,2112},{0x15,12,2176},
    {0x16,12,2240},{0x17,12,2304},{0x1C,12,2368},{0x1D,12,2432},{0x1E,12,2496},{0x1F,12,2560}
};
static const CcCode k_black_term[] = {
    {0x37,10,0},{0x02,3,1},{0x03,2,2},{0x02,2,3},{0x03,3,4},{0x03,4,5},{0x02,4,6},{0x03,5,7},
    {0x05,6,8},{0x04,6,9},{0x04,7,10},{0x05,7,11},{0x07,7,12},{0x04,8,13},{0x07,8,14},{0x18,9,15},
    {0x17,10,16},{0x18,10,17},{0x08,10,18},{0x67,11,19},{0x68,11,20},{0x6C,11,21},{0x37,11,22},{0x28,11,23},
    {0x17,11,24},{0x18,11,25},{0xCA,12,26},{0xCB,12,27},{0xCC,12,28},{0xCD,12,29},{0x68,12,30},{0x69,12,31},
    {0x6A,12,32},{0x6B,12,33},{0xD2,12,34},{0xD3,12,35},{0xD4,12,36},{0xD5,12,37},{0xD6,12,38},{0xD7,12,39},
    {0x6C,12,40},{0x6D,12,41},{0xDA,12,42},{0xDB,12,43},{0x54,12,44},{0x55,12,45},{0x56,12,46},{0x57,12,47},
    {0x64,12,48},{0x65,12,49},{0x52,12,50},{0x53,12,51},{0x24,12,52},{0x37,12,53},{0x38,12,54},{0x27,12,55},
    {0x28,12,56},{0x58,12,57},{0x59,12,58},{0x2B,12,59},{0x2C,12,60},{0x5A,12,61},{0x66,12,62},{0x67,12,63}
};
static const CcCode k_black_make[] = {
    {0x0F,10,64},{0xC8,12,128},{0xC9,12,192},{0x5B,12,256},{0x33,12,320},{0x34,12,384},{0x35,12,448},{0x6C,13,512},
    {0x6D,13,576},{0x4A,13,640},{0x4B,13,704},{0x4C,13,768},{0x4D,13,832},{0x72,13,896},{0x73,13,960},{0x74,13,1024},
    {0x75,13,1088},{0x76,13,1152},{0x77,13,1216},{0x52,13,1280},{0x53,13,1344},{0x54,13,1408},{0x55,13,1472},{0x5A,13,1536},
    {0x5B,13,1600},{0x64,13,1664},{0x65,13,1728},
    {0x08,11,1792},{0x0C,11,1856},{0x0D,11,1920},{0x12,12,1984},{0x13,12,2048},{0x14,12,2112},{0x15,12,2176},
    {0x16,12,2240},{0x17,12,2304},{0x1C,12,2368},{0x1D,12,2432},{0x1E,12,2496},{0x1F,12,2560}
};

static bool cc_match_tbl(CcittBits *bs, const CcCode *tbl, size_t n, uint16_t *out_run) {
    uint32_t acc = 0;
    uint8_t last_len = 0;
    for (size_t i = 0; i < n; i++) {
        uint8_t cl = tbl[i].len;
        if (cl != last_len) {
            acc = 0;
            for (uint8_t k = 0; k < cl; k++) {
                int bit = cc_peek_bit(bs, k);
                if (bit < 0) return false;
                acc = (acc << 1) | (uint32_t)bit;
            }
            last_len = cl;
        }
        /* Recompute cleanly if table isn't length-sorted */
        uint32_t v = 0;
        for (uint8_t k = 0; k < cl; k++) {
            int bit = cc_peek_bit(bs, k);
            if (bit < 0) return false;
            v = (v << 1) | (uint32_t)bit;
        }
        (void)acc;
        if (v == tbl[i].bits) { bs->bit_pos += cl; *out_run = tbl[i].run; return true; }
    }
    return false;
}

static bool cc_read_run(CcittBits *bs, int is_black, int *out_run) {
    int total = 0;
    for (int guard = 0; guard < 16; guard++) {
        uint16_t r = 0;
        bool is_m = is_black
            ? cc_match_tbl(bs, k_black_make, sizeof(k_black_make) / sizeof(k_black_make[0]), &r)
            : cc_match_tbl(bs, k_white_make, sizeof(k_white_make) / sizeof(k_white_make[0]), &r);
        if (is_m) { total += r; continue; }
        bool is_t = is_black
            ? cc_match_tbl(bs, k_black_term, sizeof(k_black_term) / sizeof(k_black_term[0]), &r)
            : cc_match_tbl(bs, k_white_term, sizeof(k_white_term) / sizeof(k_white_term[0]), &r);
        if (!is_t) return false;
        total += r;
        *out_run = total;
        return true;
    }
    return false;
}

static int find_changing_elem(const uint8_t *ref, int cols, int start, int target_color) {
    if (start < 0) start = 0;
    for (int x = start; x < cols; x++) {
        if (ref[x] == target_color) return x;
    }
    return cols;
}

bool niro_stream_decode_ccitt_g4(const uint8_t *src, size_t len, int cols, int rows, bool black_is_1, NiroBuf *out) {
    if (!src || len == 0 || !out || cols <= 0 || cols > 8192 || rows <= 0 || rows > 8192) return false;
    size_t row_bytes = (size_t)((cols + 7) / 8);
    size_t total_out = row_bytes * (size_t)rows;
    if (total_out > (32u * 1024u * 1024u)) return false;

    niro_buf_reset(out);
    if (!niro_buf_reserve(out, total_out + 1)) return false;
    memset(out->data, 0, total_out);

    uint8_t *ref = (uint8_t *)calloc((size_t)cols + 4, 1);
    uint8_t *cur = (uint8_t *)calloc((size_t)cols + 4, 1);
    if (!ref || !cur) { free(ref); free(cur); return false; }

    CcittBits bs = { src, len, 0 };
    bool ok = true;

    for (int y = 0; y < rows && ok; y++) {
        int a0 = -1, color = 0; /* 0=white, 1=black */
        int guard = 0;
        while (a0 < cols && guard++ < cols * 4 + 32) {
            int b1, b2;
            int search_from = (a0 < 0) ? 0 : a0;
            if (a0 < 0) {
                b1 = find_changing_elem(ref, cols, 0, 1);
            } else {
                int s = find_changing_elem(ref, cols, search_from, ref[search_from] ^ 1);
                if (ref[search_from] == color) b1 = s;
                else b1 = find_changing_elem(ref, cols, s, color ^ 1);
            }
            b2 = (b1 < cols) ? find_changing_elem(ref, cols, b1, (color ^ 1) ^ 1) : cols;

            /* Decode 2D mode prefix */
            int bit0 = cc_peek_bit(&bs, 0);
            if (bit0 < 0) { ok = (y == rows - 1 && a0 >= cols); break; }
            if (bit0 == 1) { /* V(0) */
                bs.bit_pos += 1;
                int a1 = b1; if (a1 > cols) a1 = cols;
                int fill_s = a0 < 0 ? 0 : a0;
                if (color) for (int x = fill_s; x < a1; x++) cur[x] = 1;
                else       for (int x = fill_s; x < a1; x++) cur[x] = 0;
                a0 = a1; color ^= 1;
            } else {
                int bits = 0, blen = 0;
                for (int k = 1; k <= 6; k++) {
                    int bk = cc_peek_bit(&bs, (size_t)k);
                    if (bk < 0) { ok = false; break; }
                    bits = (bits << 1) | bk;
                    blen = k;
                    if (k == 2 && bits == 0x03) { /* VR(1) = 011 */
                        bs.bit_pos += 3; int a1 = b1 + 1; if (a1 > cols) a1 = cols;
                        int fs = a0 < 0 ? 0 : a0;
                        for (int x = fs; x < a1; x++) cur[x] = (uint8_t)color;
                        a0 = a1; color ^= 1; break;
                    } else if (k == 2 && bits == 0x02) { /* VL(1) = 010 */
                        bs.bit_pos += 3; int a1 = b1 - 1; if (a1 < 0) a1 = 0; if (a1 > cols) a1 = cols;
                        int fs = a0 < 0 ? 0 : a0;
                        for (int x = fs; x < a1; x++) cur[x] = (uint8_t)color;
                        a0 = a1; color ^= 1; break;
                    } else if (k == 2 && bits == 0x01) { /* H = 001 */
                        bs.bit_pos += 3;
                        int r1 = 0, r2 = 0;
                        if (!cc_read_run(&bs, color, &r1) || !cc_read_run(&bs, color ^ 1, &r2)) { ok = false; break; }
                        int fs = a0 < 0 ? 0 : a0;
                        int a1 = fs + r1; if (a1 > cols) a1 = cols;
                        int a2 = a1 + r2; if (a2 > cols) a2 = cols;
                        for (int x = fs; x < a1; x++) cur[x] = (uint8_t)color;
                        for (int x = a1; x < a2; x++) cur[x] = (uint8_t)(color ^ 1);
                        a0 = a2; break;
                    } else if (k == 3 && bits == 0x01) { /* P = 0001 */
                        bs.bit_pos += 4;
                        int fs = a0 < 0 ? 0 : a0;
                        int endp = b2 > cols ? cols : b2;
                        for (int x = fs; x < endp; x++) cur[x] = (uint8_t)color;
                        a0 = endp; break;
                    } else if (k == 5 && bits == 0x03) { /* VR(2) = 000011 */
                        bs.bit_pos += 6; int a1 = b1 + 2; if (a1 > cols) a1 = cols;
                        int fs = a0 < 0 ? 0 : a0;
                        for (int x = fs; x < a1; x++) cur[x] = (uint8_t)color;
                        a0 = a1; color ^= 1; break;
                    } else if (k == 5 && bits == 0x02) { /* VL(2) = 000010 */
                        bs.bit_pos += 6; int a1 = b1 - 2; if (a1 < 0) a1 = 0;
                        int fs = a0 < 0 ? 0 : a0;
                        for (int x = fs; x < a1; x++) cur[x] = (uint8_t)color;
                        a0 = a1; color ^= 1; break;
                    } else if (k == 6 && bits == 0x03) { /* VR(3) = 0000011 */
                        bs.bit_pos += 7; int a1 = b1 + 3; if (a1 > cols) a1 = cols;
                        int fs = a0 < 0 ? 0 : a0;
                        for (int x = fs; x < a1; x++) cur[x] = (uint8_t)color;
                        a0 = a1; color ^= 1; break;
                    } else if (k == 6 && bits == 0x02) { /* VL(3) = 0000010 */
                        bs.bit_pos += 7; int a1 = b1 - 3; if (a1 < 0) a1 = 0;
                        int fs = a0 < 0 ? 0 : a0;
                        for (int x = fs; x < a1; x++) cur[x] = (uint8_t)color;
                        a0 = a1; color ^= 1; break;
                    } else if (k == 6) {
                        ok = false; break;
                    }
                }
                (void)blen;
            }
        }
        if (!ok) break;
        /* Pack row MSB-first; PDF BlackIs1=false means bit 0=black, bit 1=white */
        uint8_t *dst_row = out->data + (size_t)y * row_bytes;
        for (int x = 0; x < cols; x++) {
            uint8_t bit = black_is_1 ? cur[x] : (uint8_t)(cur[x] ^ 1);
            if (bit) dst_row[x >> 3] |= (uint8_t)(0x80u >> (x & 7));
        }
        uint8_t *tmp = ref; ref = cur; cur = tmp;
        memset(cur, 0, (size_t)cols);
    }

    free(ref);
    free(cur);
    if (ok) { out->len = total_out; return true; }
    niro_buf_reset(out);
    return false;
}
