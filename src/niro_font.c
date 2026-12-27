#include "niro_font.h"

/* WinAnsi (Windows-1252) 0x80..0x9F */
static const uint16_t k_winansi_80_9f[32] = {
    0x20AC, 0x0081, 0x201A, 0x0192, 0x201E, 0x2026, 0x2020, 0x2021,
    0x02C6, 0x2030, 0x0160, 0x2039, 0x0152, 0x008D, 0x017D, 0x008F,
    0x0090, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014,
    0x02DC, 0x2122, 0x0161, 0x203A, 0x0153, 0x009D, 0x017E, 0x0178
};

/* MacRoman 0x80..0xFF */
static const uint16_t k_macroman_80_ff[128] = {
    0x00C4,0x00C5,0x00C7,0x00C9,0x00D1,0x00D6,0x00DC,0x00E1,0x00E0,0x00E2,0x00E4,0x00E3,0x00E5,0x00E7,0x00E9,0x00E8,
    0x00EA,0x00EB,0x00ED,0x00EC,0x00EE,0x00EF,0x00F1,0x00F3,0x00F2,0x00F4,0x00F6,0x00F5,0x00FA,0x00F9,0x00FB,0x00FC,
    0x2020,0x00B0,0x00A2,0x00A3,0x00A7,0x2022,0x00B6,0x00DF,0x00AE,0x00A9,0x2122,0x00B4,0x00A8,0x2260,0x00C6,0x00D8,
    0x221E,0x00B1,0x2264,0x2265,0x00A5,0x00B5,0x2202,0x2211,0x220F,0x03C0,0x222B,0x00AA,0x00BA,0x03A9,0x00E6,0x00F8,
    0x00BF,0x00A1,0x00AC,0x221A,0x0192,0x2248,0x2206,0x00AB,0x00BB,0x2026,0x00A0,0x00C0,0x00C3,0x00D5,0x0152,0x0153,
    0x2013,0x2014,0x201C,0x201D,0x2018,0x2019,0x00F7,0x25CA,0x00FF,0x0178,0x2044,0x20AC,0x2039,0x203A,0xFB01,0xFB02,
    0x2021,0x00B7,0x201A,0x201E,0x2030,0x00C2,0x00CA,0x00C1,0x00CB,0x00C8,0x00CD,0x00CE,0x00CF,0x00CC,0x00D3,0x00D4,
    0xF8FF,0x00D2,0x00DA,0x00DB,0x00D9,0x0131,0x02C6,0x02DC,0x00AF,0x02D8,0x02D9,0x02DA,0x00B8,0x02DD,0x02DB,0x02C7
};

uint32_t niro_winansi_to_unicode(uint8_t b) {
    if (b >= 0x80 && b <= 0x9F) return (uint32_t)k_winansi_80_9f[b - 0x80];
    return (uint32_t)b;
}

typedef struct AglMap { const char *name; uint16_t uni; } AglMap;
static const AglMap k_agl[] = {
    {"space",0x0020},{"exclam",0x0021},{"quotedbl",0x0022},{"numbersign",0x0023},{"dollar",0x0024},
    {"percent",0x0025},{"ampersand",0x0026},{"quotesingle",0x0027},{"parenleft",0x0028},{"parenright",0x0029},
    {"asterisk",0x002A},{"plus",0x002B},{"comma",0x002C},{"hyphen",0x002D},{"minus",0x2212},{"period",0x002E},
    {"slash",0x002F},{"zero",0x0030},{"one",0x0031},{"two",0x0032},{"three",0x0033},{"four",0x0034},
    {"five",0x0035},{"six",0x0036},{"seven",0x0037},{"eight",0x0038},{"nine",0x0039},{"colon",0x003A},
    {"semicolon",0x003B},{"less",0x003C},{"equal",0x003D},{"greater",0x003E},{"question",0x003F},{"at",0x0040},
    {"bracketleft",0x005B},{"backslash",0x005C},{"bracketright",0x005D},{"asciicircum",0x005E},
    {"underscore",0x005F},{"grave",0x0060},{"braceleft",0x007B},{"bar",0x007C},{"braceright",0x007D},
    {"asciitilde",0x007E},{"exclamdown",0x00A1},{"cent",0x00A2},{"sterling",0x00A3},{"currency",0x00A4},
    {"yen",0x00A5},{"section",0x00A7},{"dieresis",0x00A8},{"copyright",0x00A9},{"ordfeminine",0x00AA},
    {"guillemotleft",0x00AB},{"registered",0x00AE},{"degree",0x00B0},{"plusminus",0x00B1},{"acute",0x00B4},
    {"mu",0x00B5},{"paragraph",0x00B6},{"periodcentered",0x00B7},{"ordmasculine",0x00BA},{"guillemotright",0x00BB},
    {"questiondown",0x00BF},{"Agrave",0x00C0},{"Aacute",0x00C1},{"Acircumflex",0x00C2},{"Atilde",0x00C3},
    {"Adieresis",0x00C4},{"Aring",0x00C5},{"AE",0x00C6},{"Ccedilla",0x00C7},{"Egrave",0x00C8},{"Eacute",0x00C9},
    {"Ecircumflex",0x00CA},{"Edieresis",0x00CB},{"Igrave",0x00CC},{"Iacute",0x00CD},{"Icircumflex",0x00CE},
    {"Idieresis",0x00CF},{"Ntilde",0x00D1},{"Ograve",0x00D2},{"Oacute",0x00D3},{"Ocircumflex",0x00D4},
    {"Otilde",0x00D5},{"Odieresis",0x00D6},{"multiply",0x00D7},{"Oslash",0x00D8},{"Ugrave",0x00D9},
    {"Uacute",0x00DA},{"Ucircumflex",0x00DB},{"Udieresis",0x00DC},{"Yacute",0x00DD},{"germandbls",0x00DF},
    {"agrave",0x00E0},{"aacute",0x00E1},{"acircumflex",0x00E2},{"atilde",0x00E3},{"adieresis",0x00E4},
    {"aring",0x00E5},{"ae",0x00E6},{"ccedilla",0x00E7},{"egrave",0x00E8},{"eacute",0x00E9},
    {"ecircumflex",0x00EA},{"edieresis",0x00EB},{"igrave",0x00EC},{"iacute",0x00ED},{"icircumflex",0x00EE},
    {"idieresis",0x00EF},{"ntilde",0x00F1},{"ograve",0x00F2},{"oacute",0x00F3},{"ocircumflex",0x00F4},
    {"otilde",0x00F5},{"odieresis",0x00F6},{"divide",0x00F7},{"oslash",0x00F8},{"ugrave",0x00F9},
    {"uacute",0x00FA},{"ucircumflex",0x00FB},{"udieresis",0x00FC},{"yacute",0x00FD},{"ydieresis",0x00FF},
    {"endash",0x2013},{"emdash",0x2014},{"quoteleft",0x2018},{"quoteright",0x2019},{"quotesinglbase",0x201A},
    {"quotedblleft",0x201C},{"quotedblright",0x201D},{"quotedblbase",0x201E},{"dagger",0x2020},
    {"daggerdbl",0x2021},{"bullet",0x2022},{"ellipsis",0x2026},{"perthousand",0x2030},
    {"guilsinglleft",0x2039},{"guilsinglright",0x203A},{"Euro",0x20AC},{"trademark",0x2122},
    {"fi",0xFB01},{"fl",0xFB02},{"ff",0xFB00},{"ffi",0xFB03},{"ffl",0xFB04},
    {"OE",0x0152},{"oe",0x0153},{"Scaron",0x0160},{"scaron",0x0161},{"Ydieresis",0x0178},
    {"Zcaron",0x017D},{"zcaron",0x017E},{"florin",0x0192},{"dotlessi",0x0131}
};

uint32_t niro_agl_to_unicode(const char *name) {
    if (!name || !name[0]) return 0;
    if (name[1] == '\0') return (uint32_t)(unsigned char)name[0];
    if (name[0] == 'u' && name[1] == 'n' && name[2] == 'i' && strlen(name) == 7) {
        unsigned int u = 0;
        if (sscanf(name + 3, "%4x", &u) == 1) return (uint32_t)u;
    }
    for (size_t i = 0; i < sizeof(k_agl) / sizeof(k_agl[0]); i++) {
        if (strcmp(name, k_agl[i].name) == 0) return (uint32_t)k_agl[i].uni;
    }
    return 0;
}

static int parse_hex_bytes_u32(NiroSpan tok, uint8_t *out, int max_bytes) {
    tok = niro_pdf_skip_ws(tok);
    if (tok.len < 2 || tok.ptr[0] != '<') return 0;
    NiroBuf hb = {0};
    if (!niro_pdf_parse_hex_string(tok, &hb, NULL)) { niro_buf_free(&hb); return 0; }
    int n = (int)(hb.len < (size_t)max_bytes ? hb.len : (size_t)max_bytes);
    if (n > 0) memcpy(out, hb.data, (size_t)n);
    niro_buf_free(&hb);
    return n;
}

static uint32_t bytes_to_u32_be(const uint8_t *b, int n) {
    uint32_t v = 0;
    for (int i = 0; i < n; i++) v = (v << 8) | (uint32_t)b[i];
    return v;
}

static void *nf_realloc(HANDLE heap, void *ptr, size_t bytes) {
    if (heap) return ptr ? HeapReAlloc(heap, 0, ptr, bytes) : HeapAlloc(heap, 0, bytes);
    return realloc(ptr, bytes);
}
static void nf_free(HANDLE heap, void *ptr) {
    if (!ptr) return;
    if (heap) HeapFree(heap, 0, ptr);
    else free(ptr);
}

static void add_cid_uni(NiroFontInfo *fi, HANDLE heap, uint32_t code, uint32_t uni, uint32_t *cap) {
    if (code < 256 && !fi->is_type0) {
        fi->uni_map[code] = uni;
        return;
    }
    if (code > 0xFFFF || uni > 0xFFFF) return;
    if (code < 256) fi->uni_map[code] = uni;
    if (fi->cid_to_uni_count >= *cap) {
        uint32_t ncap = *cap ? (*cap * 2) : 64;
        NiroUniPair *np = (NiroUniPair *)nf_realloc(heap, fi->cid_to_uni, (size_t)ncap * sizeof(NiroUniPair));
        if (!np) return;
        fi->cid_to_uni = np;
        *cap = ncap;
    }
    fi->cid_to_uni[fi->cid_to_uni_count].code = (uint16_t)code;
    fi->cid_to_uni[fi->cid_to_uni_count].uni = (uint16_t)uni;
    fi->cid_to_uni_count++;
}

static void add_diff_entry(NiroFontInfo *fi, HANDLE heap, uint8_t code, const char *gname, uint16_t *cap) {
    if (!gname || !gname[0]) return;
    for (uint16_t i = 0; i < fi->diff_count; i++) {
        if (fi->diff_names[i].code == code) {
            strncpy_s(fi->diff_names[i].glyph_name, 31, gname, _TRUNCATE);
            return;
        }
    }
    if (fi->diff_count >= *cap) {
        uint16_t ncap = *cap ? (uint16_t)(*cap * 2) : 8;
        if (ncap > 256) ncap = 256;
        NiroDiffEntry *nd = (NiroDiffEntry *)nf_realloc(heap, fi->diff_names, (size_t)ncap * sizeof(NiroDiffEntry));
        if (!nd) return;
        fi->diff_names = nd;
        *cap = ncap;
    }
    fi->diff_names[fi->diff_count].code = code;
    strncpy_s(fi->diff_names[fi->diff_count].glyph_name, 31, gname, _TRUNCATE);
    fi->diff_count++;
}

static int cmp_uni_pair(const void *a, const void *b) {
    return (int)((const NiroUniPair *)a)->code - (int)((const NiroUniPair *)b)->code;
}

static void parse_tounicode_cmap(NiroFontInfo *fi, HANDLE heap, const uint8_t *cmap, size_t len) {
    uint32_t cap = 0;
    size_t pos = 0;
    while (pos < len) {
        /* Scan for beginbfchar or beginbfrange */
        const uint8_t *p = cmap + pos;
        size_t rem = len - pos;
        if (rem >= 11 && memcmp(p, "beginbfchar", 11) == 0) {
            pos += 11;
            NiroSpan s = { cmap + pos, len - pos };
            for (;;) {
                s = niro_pdf_skip_ws(s);
                if (s.len == 0) break;
                if (s.len >= 9 && memcmp(s.ptr, "endbfchar", 9) == 0) { pos = (size_t)((s.ptr + 9) - cmap); break; }
                NiroSpan src_end = niro_pdf_skip_value(s);
                if (src_end.ptr == s.ptr) { pos = len; break; }
                NiroSpan src_tok = { s.ptr, (size_t)(src_end.ptr - s.ptr) };
                NiroSpan dst_s = niro_pdf_skip_ws(src_end);
                NiroSpan dst_end = niro_pdf_skip_value(dst_s);
                if (dst_end.ptr == dst_s.ptr) { pos = len; break; }
                NiroSpan dst_tok = { dst_s.ptr, (size_t)(dst_end.ptr - dst_s.ptr) };

                uint8_t sb[4] = {0}, db[8] = {0};
                int sn = parse_hex_bytes_u32(src_tok, sb, 4);
                int dn = parse_hex_bytes_u32(dst_tok, db, 8);
                if (sn > 0 && dn >= 2) {
                    uint32_t code = bytes_to_u32_be(sb, sn);
                    uint32_t uni = ((uint32_t)db[0] << 8) | db[1];
                    if (uni != 0) add_cid_uni(fi, heap, code, uni, &cap);
                }
                s = dst_end;
            }
            fi->has_tounicode = true;
            continue;
        }
        if (rem >= 12 && memcmp(p, "beginbfrange", 12) == 0) {
            pos += 12;
            NiroSpan s = { cmap + pos, len - pos };
            for (;;) {
                s = niro_pdf_skip_ws(s);
                if (s.len == 0) break;
                if (s.len >= 10 && memcmp(s.ptr, "endbfrange", 10) == 0) { pos = (size_t)((s.ptr + 10) - cmap); break; }
                NiroSpan s1 = niro_pdf_skip_value(s);
                NiroSpan lo_tok = { s.ptr, (size_t)(s1.ptr - s.ptr) };
                NiroSpan s2s = niro_pdf_skip_ws(s1);
                NiroSpan s2 = niro_pdf_skip_value(s2s);
                NiroSpan hi_tok = { s2s.ptr, (size_t)(s2.ptr - s2s.ptr) };
                NiroSpan ds = niro_pdf_skip_ws(s2);
                NiroSpan de = niro_pdf_skip_value(ds);
                if (de.ptr == ds.ptr) { pos = len; break; }

                uint8_t lob[4] = {0}, hib[4] = {0};
                int ln = parse_hex_bytes_u32(lo_tok, lob, 4);
                int hn = parse_hex_bytes_u32(hi_tok, hib, 4);
                uint32_t lo = bytes_to_u32_be(lob, ln);
                uint32_t hi = bytes_to_u32_be(hib, hn);
                if (ln > 0 && hn > 0 && hi >= lo && (hi - lo) < 4096) {
                    if (ds.ptr[0] == '[') {
                        NiroSpan ac = ds, elem = {0};
                        for (uint32_t c = lo; c <= hi && niro_pdf_array_next(&ac, &elem); c++) {
                            uint8_t db[8] = {0};
                            int dn = parse_hex_bytes_u32(elem, db, 8);
                            if (dn >= 2) {
                                uint32_t uni = ((uint32_t)db[0] << 8) | db[1];
                                if (uni != 0) add_cid_uni(fi, heap, c, uni, &cap);
                            }
                        }
                    } else {
                        uint8_t db[8] = {0};
                        int dn = parse_hex_bytes_u32((NiroSpan){ ds.ptr, (size_t)(de.ptr - ds.ptr) }, db, 8);
                        if (dn >= 2) {
                            uint32_t uni = ((uint32_t)db[0] << 8) | db[1];
                            for (uint32_t c = lo; c <= hi; c++, uni++) {
                                if (uni != 0) add_cid_uni(fi, heap, c, uni, &cap);
                            }
                        }
                    }
                }
                s = de;
            }
            fi->has_tounicode = true;
            continue;
        }
        pos++;
    }
    if (fi->cid_to_uni && fi->cid_to_uni_count > 1) {
        qsort(fi->cid_to_uni, fi->cid_to_uni_count, sizeof(NiroUniPair), cmp_uni_pair);
    }
}

static void init_default_widths(NiroFontInfo *fi) {
    float def = fi->is_mono ? 600.0f : 500.0f;
    fi->missing_width = def;
    for (int i = 0; i < 256; i++) fi->widths[i] = def;
    fi->widths[' '] = fi->is_mono ? 600.0f : 278.0f;
    if (!fi->is_mono) {
        fi->widths['i'] = fi->widths['l'] = fi->widths['I'] = 250.0f;
        fi->widths['.'] = fi->widths[','] = fi->widths[':'] = fi->widths[';'] = 278.0f;
        fi->widths['m'] = fi->widths['w'] = 778.0f;
        fi->widths['M'] = fi->widths['W'] = 833.0f;
    }
}

static void populate_font_info(NiroFontInfo *fi, const NiroCoreDoc *doc, uint32_t font_obj_num,
                               HANDLE heap, bool for_render, NiroInflateCtx *ic) {
    memset(fi, 0, sizeof(*fi));
    fi->obj_num = font_obj_num;
    for (int i = 0; i < 256; i++) fi->uni_map[i] = niro_winansi_to_unicode((uint8_t)i);
    init_default_widths(fi);

    NiroBuf fbuf = {0}, tmp = {0}, tmp2 = {0};
    niro_buf_init_heap(&fbuf, heap);
    niro_buf_init_heap(&tmp, heap);
    niro_buf_init_heap(&tmp2, heap);
    NiroSpan fdict = {0};
    if (!niro_core_get_obj(doc, font_obj_num, &fbuf, &fdict)) {
        niro_buf_free(&fbuf);
        return;
    }

    NiroSpan v = {0}, rv = {0};
    char sub[32] = {0};
    if (niro_pdf_dict_get(fdict, "Subtype", &v)) {
        niro_pdf_parse_name(v, sub, sizeof(sub), NULL);
        if (strcmp(sub, "Type0") == 0) fi->is_type0 = true;
        else if (strcmp(sub, "Type3") == 0) fi->is_type3 = true;
    }

    if (niro_pdf_dict_get(fdict, "BaseFont", &v) && niro_core_resolve_val(doc, v, &tmp, &rv)) {
        niro_pdf_parse_name(rv, fi->base_font, sizeof(fi->base_font), NULL);
        if (strstr(fi->base_font, "Bold") || strstr(fi->base_font, "Black") || strstr(fi->base_font, "Semibold"))
            fi->is_bold = true;
        if (strstr(fi->base_font, "Italic") || strstr(fi->base_font, "Oblique"))
            fi->is_italic = true;
        if (strstr(fi->base_font, "Courier") || strstr(fi->base_font, "Mono") || strstr(fi->base_font, "Consolas"))
            fi->is_mono = true;
        if (strstr(fi->base_font, "Times") || strstr(fi->base_font, "Serif") || strstr(fi->base_font, "Palatino") ||
            strstr(fi->base_font, "Garamond") || strstr(fi->base_font, "Georgia") || strstr(fi->base_font, "Cambria"))
            fi->is_serif = true;
        init_default_widths(fi);
    }

    /* Encoding & /Differences */
    if (niro_pdf_dict_get(fdict, "Encoding", &v) && niro_core_resolve_val(doc, v, &tmp, &rv)) {
        rv = niro_pdf_skip_ws(rv);
        if (rv.len > 0 && rv.ptr[0] == '/') {
            niro_pdf_parse_name(rv, fi->encoding_base, sizeof(fi->encoding_base), NULL);
            if (strcmp(fi->encoding_base, "MacRomanEncoding") == 0) {
                for (int i = 0x80; i < 256; i++) fi->uni_map[i] = k_macroman_80_ff[i - 0x80];
            }
        } else if (rv.len >= 4 && rv.ptr[0] == '<' && rv.ptr[1] == '<') {
            NiroSpan ev = {0};
            if (niro_pdf_dict_get(rv, "BaseEncoding", &ev)) {
                niro_pdf_parse_name(ev, fi->encoding_base, sizeof(fi->encoding_base), NULL);
                if (strcmp(fi->encoding_base, "MacRomanEncoding") == 0) {
                    for (int i = 0x80; i < 256; i++) fi->uni_map[i] = k_macroman_80_ff[i - 0x80];
                }
            }
            if (niro_pdf_dict_get(rv, "Differences", &ev) && niro_core_resolve_val(doc, ev, &tmp2, &ev)) {
                uint16_t diff_cap = 0;
                NiroSpan dc = ev, elem = {0};
                int code = 0;
                while (niro_pdf_array_next(&dc, &elem)) {
                    elem = niro_pdf_skip_ws(elem);
                    if (elem.len > 0 && elem.ptr[0] == '/') {
                        char gname[32] = {0};
                        if (niro_pdf_parse_name(elem, gname, sizeof(gname), NULL) && code >= 0 && code < 256) {
                            if (for_render) add_diff_entry(fi, heap, (uint8_t)code, gname, &diff_cap);
                            uint32_t u = niro_agl_to_unicode(gname);
                            if (u > 0) fi->uni_map[code] = u;
                            code++;
                        }
                    } else {
                        int64_t nc = 0;
                        if (niro_pdf_parse_int(elem, &nc, NULL)) code = (int)nc;
                    }
                }
            }
        }
    }

    /* /Widths */
    NiroSpan wv = {0};
    int64_t first_char = 0;
    if (niro_pdf_dict_get(fdict, "FirstChar", &v)) niro_pdf_parse_int(v, &first_char, NULL);
    if (niro_pdf_dict_get(fdict, "Widths", &wv) && niro_core_resolve_val(doc, wv, &tmp, &rv)) {
        NiroSpan wc = rv, elem = {0};
        int idx = (int)first_char;
        while (idx < 256 && niro_pdf_array_next(&wc, &elem)) {
            double wd = 0.0;
            if (idx >= 0 && niro_pdf_parse_number(elem, &wd, NULL)) {
                fi->widths[idx] = (float)wd;
                fi->has_custom_widths = true;
            }
            idx++;
        }
    }

    /* FontDescriptor (embedded FontFile / FontFile2 / FontFile3 + MissingWidth) */
    uint32_t fd_obj = 0, g = 0;
    NiroSpan fd_dict = {0};
    if (for_render && niro_pdf_dict_get(fdict, "FontDescriptor", &v) && niro_core_resolve_val(doc, v, &tmp, &fd_dict)) {
        NiroSpan ff = {0};
        double mw = 0.0;
        if (niro_pdf_dict_get(fd_dict, "MissingWidth", &ff) && niro_pdf_parse_number(ff, &mw, NULL) && mw > 0.0) {
            fi->missing_width = (float)mw;
        }
        if (niro_pdf_dict_get(fd_dict, "FontFile2", &ff) && niro_pdf_parse_ref(ff, &fd_obj, &g, NULL)) {
            fi->font_file_obj = fd_obj; fi->font_file_type = 2;
        } else if (niro_pdf_dict_get(fd_dict, "FontFile3", &ff) && niro_pdf_parse_ref(ff, &fd_obj, &g, NULL)) {
            fi->font_file_obj = fd_obj; fi->font_file_type = 3;
        } else if (niro_pdf_dict_get(fd_dict, "FontFile", &ff) && niro_pdf_parse_ref(ff, &fd_obj, &g, NULL)) {
            fi->font_file_obj = fd_obj; fi->font_file_type = 1;
        }
    }

    /* Type0 descendant font */
    if (fi->is_type0 && niro_pdf_dict_get(fdict, "DescendantFonts", &v) && niro_core_resolve_val(doc, v, &tmp, &rv)) {
        NiroSpan dc = rv, elem = {0};
        if (niro_pdf_array_next(&dc, &elem) && niro_core_resolve_val(doc, elem, &tmp2, &rv)) {
            NiroSpan dv = {0};
            double dw = 0.0;
            if (niro_pdf_dict_get(rv, "DW", &dv) && niro_pdf_parse_number(dv, &dw, NULL) && dw > 0.0) {
                fi->missing_width = (float)dw;
            }
            if (for_render && fi->font_file_obj == 0 && niro_pdf_dict_get(rv, "FontDescriptor", &dv)) {
                NiroBuf dtmp = {0};
                niro_buf_init_heap(&dtmp, heap);
                NiroSpan dfd = {0};
                if (niro_core_resolve_val(doc, dv, &dtmp, &dfd)) {
                    NiroSpan ff = {0};
                    if (niro_pdf_dict_get(dfd, "FontFile2", &ff) && niro_pdf_parse_ref(ff, &fd_obj, &g, NULL)) {
                        fi->font_file_obj = fd_obj; fi->font_file_type = 2;
                    } else if (niro_pdf_dict_get(dfd, "FontFile3", &ff) && niro_pdf_parse_ref(ff, &fd_obj, &g, NULL)) {
                        fi->font_file_obj = fd_obj; fi->font_file_type = 3;
                    }
                }
                niro_buf_free(&dtmp);
            }
        }
    }

    /* Save strict /Encoding map BEFORE /ToUnicode overrides uni_map (PDF spec §9.10.2) */
    memcpy(fi->enc_uni_map, fi->uni_map, sizeof(fi->enc_uni_map));

    /* /ToUnicode CMap */
    uint32_t tu_obj = 0;
    if (niro_pdf_dict_get(fdict, "ToUnicode", &v) && niro_pdf_parse_ref(v, &tu_obj, &g, NULL)) {
        NiroSpan tu_body = {0}, tu_dict = {0}, tu_raw = {0};
        NiroBuf tu_dec = {0};
        niro_buf_init_heap(&tu_dec, heap);
        if (niro_core_get_obj(doc, tu_obj, &tmp, &tu_body) &&
            niro_core_read_stream(doc, tu_body, &tu_dict, &tu_raw, NULL) &&
            niro_core_decompress_stream_z(doc, tu_dict, tu_raw, &tu_dec, ic)) {
            parse_tounicode_cmap(fi, heap, tu_dec.data, tu_dec.len);
        }
        niro_buf_free(&tu_dec);
    }

    niro_buf_free(&tmp2);
    niro_buf_free(&tmp);
    niro_buf_free(&fbuf);
}

void niro_font_cache_init(NiroFontCache *fc) {
    if (fc) memset(fc, 0, sizeof(*fc));
}

void niro_font_cache_init_heap(NiroFontCache *fc, HANDLE heap) {
    if (!fc) return;
    memset(fc, 0, sizeof(*fc));
    fc->heap = heap;
}

void niro_font_cache_free(NiroFontCache *fc) {
    if (!fc) return;
    HANDLE h = fc->heap;
    for (int i = 0; i < NIRO_FONT_CACHE_SLOTS; i++) {
        nf_free(h, fc->slots[i].diff_names);
        nf_free(h, fc->slots[i].cid_to_uni);
    }
    memset(fc, 0, sizeof(*fc));
    fc->heap = h;
}

const NiroFontInfo *niro_font_cache_get_ex(NiroFontCache *fc, const NiroCoreDoc *doc, uint32_t font_obj_num,
                                           bool for_render, NiroInflateCtx *ic) {
    if (!fc || !doc || font_obj_num == 0) return NULL;
    for (int i = 0; i < NIRO_FONT_CACHE_SLOTS; i++) {
        if (fc->slots[i].obj_num == font_obj_num) {
            if (for_render && !fc->slots[i].font_file_obj && !fc->slots[i].diff_names) {
                /* Re-populate only if cached for search and now needed for rendering */
                break;
            }
            fc->slots[i].last_use = ++fc->tick;
            return &fc->slots[i];
        }
    }
    int victim = 0;
    uint32_t oldest = UINT32_MAX;
    for (int i = 0; i < NIRO_FONT_CACHE_SLOTS; i++) {
        if (fc->slots[i].obj_num == font_obj_num) { victim = i; break; }
        if (fc->slots[i].obj_num == 0) { victim = i; break; }
        if (fc->slots[i].last_use < oldest) { oldest = fc->slots[i].last_use; victim = i; }
    }
    nf_free(fc->heap, fc->slots[victim].diff_names);
    nf_free(fc->heap, fc->slots[victim].cid_to_uni);
    populate_font_info(&fc->slots[victim], doc, font_obj_num, fc->heap, for_render, ic);
    fc->slots[victim].last_use = ++fc->tick;
    return &fc->slots[victim];
}

const NiroFontInfo *niro_font_cache_get(NiroFontCache *fc, const NiroCoreDoc *doc, uint32_t font_obj_num) {
    return niro_font_cache_get_ex(fc, doc, font_obj_num, true, NULL);
}

const char *niro_font_get_diff_name(const NiroFontInfo *fi, uint32_t code) {
    if (!fi || !fi->diff_names || fi->diff_count == 0 || code >= 256) return NULL;
    for (uint16_t i = 0; i < fi->diff_count; i++) {
        if (fi->diff_names[i].code == (uint8_t)code) return fi->diff_names[i].glyph_name;
    }
    return NULL;
}

uint32_t niro_font_decode_code(const NiroFontInfo *fi, uint32_t code, float *out_width_1000) {
    if (!fi) {
        if (out_width_1000) *out_width_1000 = 500.0f;
        return code;
    }
    if (out_width_1000) {
        *out_width_1000 = (code < 256) ? (fi->widths[code] > 0.0f ? fi->widths[code] : fi->missing_width) : fi->missing_width;
    }
    if (fi->cid_to_uni && fi->cid_to_uni_count > 0 && (fi->is_type0 || code >= 256)) {
        uint32_t lo = 0, hi = fi->cid_to_uni_count;
        while (lo < hi) {
            uint32_t mid = lo + (hi - lo) / 2;
            uint32_t k = fi->cid_to_uni[mid].code;
            if (k == code) return (uint32_t)fi->cid_to_uni[mid].uni;
            if (k < code) lo = mid + 1;
            else hi = mid;
        }
    }
    if (code < 256) return fi->uni_map[code];
    return 0;
}

uint32_t niro_font_decode_encoding(const NiroFontInfo *fi, uint32_t code) {
    if (!fi) return code;
    if (code < 256) return fi->enc_uni_map[code];
    return 0;
}
