#ifndef NIRO_FONT_H
#define NIRO_FONT_H

#include "niro_core.h"

/* Compact per-font Unicode decode + width metrics table (shared by niro_search & niro_render) */
typedef struct NiroUniPair {
    uint16_t code;
    uint16_t uni; /* BMP codepoint; 0 = unmapped */
} NiroUniPair;

typedef struct NiroDiffEntry {
    uint8_t code;
    char glyph_name[31];
} NiroDiffEntry;

typedef struct NiroFontInfo {
    uint32_t obj_num;
    uint32_t last_use;
    bool is_type0;         /* 2-byte CID font (Identity-H / Type0) */
    bool is_base14;
    bool is_bold;
    bool is_italic;
    bool is_serif;
    bool is_mono;
    bool has_tounicode;
    bool is_type3;
    char base_font[96];
    char encoding_base[32]; /* WinAnsiEncoding, MacRomanEncoding, StandardEncoding, Identity-H */

    /* Embedded font stream object number (0 if not embedded) */
    uint32_t font_file_obj;
    int font_file_type; /* 1=Type1, 2=TrueType, 3=Type1C/CFF/OTF */

    /* 1-byte decode table (0..255 -> Unicode codepoint; includes /ToUnicode for search/copy) */
    uint32_t uni_map[256];
    /* 1-byte /Encoding table (0..255 -> Unicode codepoint; strictly for glyph rendering per PDF spec) */
    uint32_t enc_uni_map[256];
    /* 1-byte glyph widths in 1/1000 em units */
    float widths[256];
    float missing_width;
    bool has_custom_widths;

    /* Compact sparse /Differences glyph names (only allocated for render when /Differences present) */
    NiroDiffEntry *diff_names;
    uint16_t diff_count;

    /* Optional 2-byte ToUnicode table for Type0/CID fonts */
    NiroUniPair *cid_to_uni;
    uint32_t cid_to_uni_count;
} NiroFontInfo;

#define NIRO_FONT_CACHE_SLOTS 16

typedef struct NiroFontCache {
    NiroFontInfo slots[NIRO_FONT_CACHE_SLOTS];
    uint32_t tick;
    HANDLE heap;
} NiroFontCache;

void niro_font_cache_init(NiroFontCache *fc);
void niro_font_cache_init_heap(NiroFontCache *fc, HANDLE heap);
void niro_font_cache_free(NiroFontCache *fc);

/* Resolves & caches font dictionary metadata (thread-local cache, lock-free reads from NiroCoreDoc) */
const NiroFontInfo *niro_font_cache_get(NiroFontCache *fc, const NiroCoreDoc *doc, uint32_t font_obj_num);
const NiroFontInfo *niro_font_cache_get_ex(NiroFontCache *fc, const NiroCoreDoc *doc, uint32_t font_obj_num,
                                           bool for_render, NiroInflateCtx *ic);

/* Looks up a sparse /Differences glyph name for `code` (returns NULL if absent). */
const char *niro_font_get_diff_name(const NiroFontInfo *fi, uint32_t code);

/* Decodes a single code (1-byte or 2-byte for Type0) to Unicode codepoint + advance width (1/1000 em). */
uint32_t niro_font_decode_code(const NiroFontInfo *fi, uint32_t code, float *out_width_1000);

/* Returns the /Encoding-derived Unicode codepoint (ignoring /ToUnicode) for faithful glyph rendering. */
uint32_t niro_font_decode_encoding(const NiroFontInfo *fi, uint32_t code);

/* Maps an Adobe Glyph List name to a Unicode codepoint (returns 0 if unknown). */
uint32_t niro_agl_to_unicode(const char *name);

/* Maps a single byte in WinAnsiEncoding to Unicode codepoint. */
uint32_t niro_winansi_to_unicode(uint8_t b);

#endif /* NIRO_FONT_H */
