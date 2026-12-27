#ifndef NIRO_COMMON_H
#define NIRO_COMMON_H

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif

#include <windows.h>
#include <psapi.h>
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <math.h>

#define NIRO_APP_NAME L"NiroPDF"
/* el mejor shiv de san fernando a la accion *falla tres cuchillos y muere*, no revises legacy, ahi deje un virus asi bien insano */
#define NIRO_PAGE_GAP_PTS 12.0f
#define NIRO_BAND_HEIGHT 64
#define NIRO_MUPDF_STORE_BYTES  (512u * 1024u) /* 512 KB hard store limit */
#define NIRO_SEARCH_PURGE_PAGES 12

typedef struct NiroMuHeap {
    HANDLE heap;
    size_t live_bytes;
    size_t peak_bytes;
} NiroMuHeap;

static inline void *niro_mu_malloc(void *user, size_t size) {
    NiroMuHeap *h = (NiroMuHeap *)user;
    if (!h || !h->heap) return NULL;
    if (size == 0) return NULL;
    void *p = HeapAlloc(h->heap, 0, size);
    if (p) {
        SIZE_T actual = HeapSize(h->heap, 0, p);
        if (actual == (SIZE_T)-1) actual = size;
        h->live_bytes += (size_t)actual;
        if (h->live_bytes > h->peak_bytes) h->peak_bytes = h->live_bytes;
    }
    return p;
}

static inline void *niro_mu_realloc(void *user, void *ptr, size_t size) {
    NiroMuHeap *h = (NiroMuHeap *)user;
    if (!h || !h->heap) return NULL;
    if (!ptr) return niro_mu_malloc(user, size);
    SIZE_T old_sz = HeapSize(h->heap, 0, ptr);
    if (old_sz == (SIZE_T)-1) old_sz = 0;
    if (size == 0) {
        if (h->live_bytes >= (size_t)old_sz) h->live_bytes -= (size_t)old_sz;
        else h->live_bytes = 0;
        HeapFree(h->heap, 0, ptr);
        return NULL;
    }
    void *np = HeapReAlloc(h->heap, 0, ptr, size);
    if (np) {
        SIZE_T new_sz = HeapSize(h->heap, 0, np);
        if (new_sz == (SIZE_T)-1) new_sz = size;
        if (h->live_bytes >= (size_t)old_sz) h->live_bytes -= (size_t)old_sz;
        else h->live_bytes = 0;
        h->live_bytes += (size_t)new_sz;
        if (h->live_bytes > h->peak_bytes) h->peak_bytes = h->live_bytes;
    }
    return np;
}

static inline void niro_mu_free(void *user, void *ptr) {
    NiroMuHeap *h = (NiroMuHeap *)user;
    if (!h || !h->heap || !ptr) return;
    SIZE_T sz = HeapSize(h->heap, 0, ptr);
    if (sz != (SIZE_T)-1) {
        if (h->live_bytes >= (size_t)sz) h->live_bytes -= (size_t)sz;
        else h->live_bytes = 0;
    }
    HeapFree(h->heap, 0, ptr);
}

#define WM_APP_SEARCH_PROGRESS (WM_APP + 1)
#define WM_APP_SEARCH_DONE     (WM_APP + 2)

typedef enum ReadingTheme {
    THEME_LIGHT = 0,
    THEME_SEPIA = 1,
    THEME_DARK  = 2
} ReadingTheme;

typedef enum ViewMode {
    VIEW_SINGLE_PAGE = 0, /* Default: matches NiroPDF v1.0.3 */
    VIEW_CONTINUOUS  = 1, /* Optional vertical continuous scroll */
    VIEW_TWO_PAGE    = 2  /* Optional two-page book spread */
} ViewMode;

typedef enum ZoomMode {
    ZOOM_FIT_WIDTH = 0,
    ZOOM_FIT_PAGE  = 1,
    ZOOM_MANUAL    = 2
} ZoomMode;

typedef enum AppLanguage {
    LANG_AUTO = 0,
    LANG_ES   = 1,
    LANG_EN   = 2
} AppLanguage;

typedef struct ThemePalette {
    COLORREF viewport_bg;
    COLORREF surface_bg;
    COLORREF sidebar_bg;
    COLORREF card_bg;
    COLORREF input_bg;
    COLORREF border_line;
    COLORREF text_primary;
    COLORREF text_secondary;
    COLORREF btn_hover;
    COLORREF btn_active_bg;
    COLORREF btn_active_border;
    COLORREF btn_active_fg;
    COLORREF page_border;
} ThemePalette;

static inline ThemePalette niro_get_palette(ReadingTheme theme) {
    ThemePalette p;
    if (theme == THEME_SEPIA) {
        p.viewport_bg       = RGB(0xE5, 0xD9, 0xBE);
        p.surface_bg        = RGB(0xF2, 0xE8, 0xD0);
        p.sidebar_bg        = RGB(0xEF, 0xE4, 0xCA);
        p.card_bg           = RGB(0xF9, 0xF3, 0xE3);
        p.input_bg          = RGB(0xFC, 0xF8, 0xEE);
        p.border_line       = RGB(0xCF, 0xC0, 0x9E);
        p.text_primary      = RGB(0x33, 0x29, 0x1E);
        p.text_secondary    = RGB(0x6B, 0x5B, 0x45);
        p.btn_hover         = RGB(0xE4, 0xD7, 0xB8);
        p.btn_active_bg     = RGB(0xDF, 0xCF, 0xA9);
        p.btn_active_border = RGB(0xB3, 0x9B, 0x6D);
        p.btn_active_fg     = RGB(0x2B, 0x21, 0x14);
        p.page_border       = RGB(0xC7, 0xB7, 0x93);
    } else if (theme == THEME_DARK) {
        p.viewport_bg       = RGB(0x18, 0x1A, 0x1F);
        p.surface_bg        = RGB(0x22, 0x25, 0x2C);
        p.sidebar_bg        = RGB(0x1F, 0x22, 0x28);
        p.card_bg           = RGB(0x27, 0x2B, 0x33);
        p.input_bg          = RGB(0x2D, 0x31, 0x3B);
        p.border_line       = RGB(0x38, 0x3D, 0x4A);
        p.text_primary      = RGB(0xE4, 0xE7, 0xEE);
        p.text_secondary    = RGB(0x9B, 0xA3, 0xB4);
        p.btn_hover         = RGB(0x31, 0x36, 0x42);
        p.btn_active_bg     = RGB(0x2E, 0x43, 0x68);
        p.btn_active_border = RGB(0x4C, 0x70, 0xAC);
        p.btn_active_fg     = RGB(0xE6, 0xF0, 0xFF);
        p.page_border       = RGB(0x34, 0x39, 0x46);
    } else {
        p.viewport_bg       = RGB(0xE6, 0xE8, 0xEC);
        p.surface_bg        = RGB(0xF7, 0xF8, 0xFA);
        p.sidebar_bg        = RGB(0xF4, 0xF5, 0xF8);
        p.card_bg           = RGB(0xFF, 0xFF, 0xFF);
        p.input_bg          = RGB(0xFF, 0xFF, 0xFF);
        p.border_line       = RGB(0xD9, 0xDC, 0xE2);
        p.text_primary      = RGB(0x22, 0x27, 0x30);
        p.text_secondary    = RGB(0x55, 0x5B, 0x66);
        p.btn_hover         = RGB(0xE6, 0xE8, 0xEC);
        p.btn_active_bg     = RGB(0xDD, 0xE5, 0xF4);
        p.btn_active_border = RGB(0x9B, 0xB4, 0xE2);
        p.btn_active_fg     = RGB(0x18, 0x3A, 0x73);
        p.page_border       = RGB(0xC8, 0xCD, 0xD6);
    }
    return p;
}

typedef struct PdfRectF {
    float x0, y0, x1, y1;
} PdfRectF;

typedef struct PdfLinkTarget {
    bool is_internal;
    int32_t target_page;
    char uri[512];
} PdfLinkTarget;

typedef struct PdfOutlineNode {
    wchar_t *title;
    int32_t page_index; /* -1 if no destination */
    struct PdfOutlineNode *first_child;
    struct PdfOutlineNode *next_sibling;
} PdfOutlineNode;

typedef struct SearchMatch {
    int32_t page_index;
    float x0;
    float y0;
    float x1;
    float y1;
} SearchMatch;

_Static_assert(sizeof(SearchMatch) == 20, "SearchMatch must be exactly 20 bytes");

static inline uint32_t niro_fold_vowel_accent(uint32_t c) {
    switch (c) {
        case 0x00E1: case 0x00E0: case 0x00E4: case 0x00E2: case 0x00E3: return 'a';
        case 0x00C1: case 0x00C0: case 0x00C4: case 0x00C2: case 0x00C3: return 'A';
        case 0x00E9: case 0x00E8: case 0x00EB: case 0x00EA: return 'e';
        case 0x00C9: case 0x00C8: case 0x00CB: case 0x00CA: return 'E';
        case 0x00ED: case 0x00EC: case 0x00EF: case 0x00EE: return 'i';
        case 0x00CD: case 0x00CC: case 0x00CF: case 0x00CE: return 'I';
        case 0x00F3: case 0x00F2: case 0x00F6: case 0x00F4: case 0x00F5: return 'o';
        case 0x00D3: case 0x00D2: case 0x00D6: case 0x00D4: case 0x00D5: return 'O';
        case 0x00FA: case 0x00F9: case 0x00FC: case 0x00FB: return 'u';
        case 0x00DA: case 0x00D9: case 0x00DC: case 0x00DB: return 'U';
        default: return c;
    }
}

static inline uint32_t niro_to_lower_simple(uint32_t c) {
    if (c >= 'A' && c <= 'Z')
        return c + 32;
    if (c >= 0x00C0 && c <= 0x00D6)
        return c + 32;
    if (c >= 0x00D8 && c <= 0x00DE)
        return c + 32;
    return c;
}

static inline bool niro_is_space(uint32_t c) {
    return c == ' ' || c == '\t' || c == '\r' || c == '\n' ||
           c == '\f' || c == '\v' || c == 0x00A0;
}

static inline bool niro_is_word_char(uint32_t c) {
    if (c == '_') return true;
    if ((c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z'))
        return true;
    if (c >= 0x00C0 && c <= 0x024F && c != 0x00D7 && c != 0x00F7)
        return true;
    return false;
}

static inline uint32_t niro_normalize_char(uint32_t c, bool match_case) {
    c = niro_fold_vowel_accent(c);
    return match_case ? c : niro_to_lower_simple(c);
}

static inline char *niro_wide_to_utf8(const wchar_t *ws) {
    if (!ws) return NULL;
    int len = WideCharToMultiByte(CP_UTF8, 0, ws, -1, NULL, 0, NULL, NULL);
    if (len <= 0) return NULL;
    char *out = (char *)malloc((size_t)len);
    if (!out) return NULL;
    WideCharToMultiByte(CP_UTF8, 0, ws, -1, out, len, NULL, NULL);
    return out;
}

static inline wchar_t *niro_utf8_to_wide(const char *s) {
    if (!s) return NULL;
    int len = MultiByteToWideChar(CP_UTF8, 0, s, -1, NULL, 0);
    if (len <= 0) return NULL;
    wchar_t *out = (wchar_t *)malloc((size_t)len * sizeof(wchar_t));
    if (!out) return NULL;
    MultiByteToWideChar(CP_UTF8, 0, s, -1, out, len);
    return out;
}

static inline bool niro_get_process_memory_kb(size_t *ws_kb, size_t *private_kb) {
    PROCESS_MEMORY_COUNTERS_EX pmc;
    memset(&pmc, 0, sizeof(pmc));
    pmc.cb = sizeof(pmc);
    if (!GetProcessMemoryInfo(GetCurrentProcess(), (PROCESS_MEMORY_COUNTERS *)&pmc, sizeof(pmc)))
        return false;
    if (ws_kb) *ws_kb = (size_t)(pmc.WorkingSetSize / 1024);
    if (private_kb) *private_kb = (size_t)(pmc.PrivateUsage / 1024);
    return true;
}

static inline double niro_now_ms(void) {
    static LARGE_INTEGER freq = {0};
    if (freq.QuadPart == 0) QueryPerformanceFrequency(&freq);
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    return (double)now.QuadPart * 1000.0 / (double)freq.QuadPart;
}

static inline wchar_t *niro_hex_encode_utf8(const char *utf8) {
    static const wchar_t hex[] = L"0123456789abcdef";
    size_t len = strlen(utf8);
    wchar_t *out = (wchar_t *)malloc((len * 2 + 1) * sizeof(wchar_t));
    if (!out) return NULL;
    for (size_t i = 0; i < len; i++) {
        unsigned char b = (unsigned char)utf8[i];
        out[i * 2]     = hex[b >> 4];
        out[i * 2 + 1] = hex[b & 0x0F];
    }
    out[len * 2] = L'\0';
    return out;
}

static inline int niro_hex_nibble(wchar_t c) {
    if (c >= L'0' && c <= L'9') return c - L'0';
    if (c >= L'a' && c <= L'f') return c - L'a' + 10;
    if (c >= L'A' && c <= L'F') return c - L'A' + 10;
    return -1;
}

static inline char *niro_hex_decode_utf8(const wchar_t *hex) {
    size_t hlen = wcslen(hex);
    if ((hlen & 1) != 0) return NULL;
    size_t blen = hlen / 2;
    char *out = (char *)malloc(blen + 1);
    if (!out) return NULL;
    for (size_t i = 0; i < blen; i++) {
        int hi = niro_hex_nibble(hex[i * 2]);
        int lo = niro_hex_nibble(hex[i * 2 + 1]);
        if (hi < 0 || lo < 0) { free(out); return NULL; }
        out[i] = (char)((hi << 4) | lo);
    }
    out[blen] = '\0';
    return out;
}

static inline const wchar_t *niro_theme_name(ReadingTheme t) {
    switch (t) {
        case THEME_SEPIA: return L"Sepia";
        case THEME_DARK:  return L"Oscuro";
        default:          return L"Claro";
    }
}

static inline COLORREF niro_theme_viewport_bg(ReadingTheme t) {
    return niro_get_palette(t).viewport_bg;
}

static inline COLORREF niro_theme_page_border(ReadingTheme t) {
    return niro_get_palette(t).page_border;
}

/* Strict URI scheme allowlist before passing external PDF links to ShellExecuteW */
static inline bool niro_is_safe_external_uri(const wchar_t *uri) {
    if (!uri) return false;
    while (*uri == L' ' || *uri == L'\t') uri++;
    if (!*uri) return false;

    size_t prefix_len = 0;
    if (_wcsnicmp(uri, L"https://", 8) == 0) prefix_len = 8;
    else if (_wcsnicmp(uri, L"http://", 7) == 0) prefix_len = 7;
    else if (_wcsnicmp(uri, L"mailto:", 7) == 0) prefix_len = 7;
    else return false;

    const wchar_t *p = uri + prefix_len;
    if (!*p || *p == L' ' || *p == L'\t') return false;
    for (const wchar_t *q = uri; *q; q++) {
        if (*q < 0x20 || *q == 0x7F) return false;
    }
    return true;
}

static inline bool niro_is_safe_release_url(const wchar_t *uri) {
    if (!uri) return false;
    if (_wcsnicmp(uri, L"https://github.com/Elnigro1553/niropdf/releases", 47) != 0)
        return false;
    wchar_t sep = uri[47];
    if (sep != L'\0' && sep != L'/' && sep != L'?')
        return false;
    for (const wchar_t *q = uri; *q; q++) {
        if (*q < 0x20 || *q == 0x7F) return false;
    }
    return true;
}

#endif /* NIRO_COMMON_H */
