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

#define NIRO_APP_NAME L"NiroPDF (C Native)"
#define NIRO_PAGE_GAP_PTS 12.0f
#define NIRO_BAND_HEIGHT 128
#define NIRO_MUPDF_STORE_BYTES (2u * 1024u * 1024u) /* 2 MB hard store limit */
#define NIRO_SEARCH_RECYCLE_PAGES 512
#define NIRO_SEARCH_EMPTY_STORE_PAGES 64

#define WM_APP_SEARCH_PROGRESS (WM_APP + 1)
#define WM_APP_SEARCH_DONE     (WM_APP + 2)

typedef enum ReadingTheme {
    THEME_LIGHT = 0,
    THEME_SEPIA = 1,
    THEME_DARK  = 2
} ReadingTheme;

typedef struct SearchMatch {
    int32_t page_index;
    float x0;
    float y0;
    float x1;
    float y1;
} SearchMatch;

_Static_assert(sizeof(SearchMatch) == 20, "SearchMatch must be exactly 20 bytes");

#define NIRO_IPC_MAGIC 0x5253524Eu /* "NRSR" */

typedef enum SearchPktType {
    SEARCH_PKT_HEADER   = 1,
    SEARCH_PKT_MATCHES  = 2,
    SEARCH_PKT_PROGRESS = 3,
    SEARCH_PKT_DONE     = 4,
    SEARCH_PKT_ERROR    = 5
} SearchPktType;

typedef struct SearchIpcPacketHeader {
    uint32_t magic;
    uint32_t type;
    uint32_t count;      /* number of SearchMatch items following for MATCHES */
    uint32_t page_done;  /* pages scanned so far */
} SearchIpcPacketHeader;

static inline uint32_t niro_fold_vowel_accent(uint32_t c) {
    switch (c) {
        case 0x00E1: case 0x00E0: case 0x00E4: case 0x00E2: case 0x00E3: return 'a'; /* á à ä â ã */
        case 0x00C1: case 0x00C0: case 0x00C4: case 0x00C2: case 0x00C3: return 'A'; /* Á À Ä Â Ã */
        case 0x00E9: case 0x00E8: case 0x00EB: case 0x00EA: return 'e';              /* é è ë ê */
        case 0x00C9: case 0x00C8: case 0x00CB: case 0x00CA: return 'E';              /* É È Ë Ê */
        case 0x00ED: case 0x00EC: case 0x00EF: case 0x00EE: return 'i';              /* í ì ï î */
        case 0x00CD: case 0x00CC: case 0x00CF: case 0x00CE: return 'I';              /* Í Ì Ï Î */
        case 0x00F3: case 0x00F2: case 0x00F6: case 0x00F4: case 0x00F5: return 'o'; /* ó ò ö ô õ */
        case 0x00D3: case 0x00D2: case 0x00D6: case 0x00D4: case 0x00D5: return 'O'; /* Ó Ò Ö Ô Õ */
        case 0x00FA: case 0x00F9: case 0x00FC: case 0x00FB: return 'u';              /* ú ù ü û */
        case 0x00DA: case 0x00D9: case 0x00DC: case 0x00DB: return 'U';              /* Ú Ù Ü Û */
        default: return c;
    }
}

static inline uint32_t niro_to_lower_simple(uint32_t c) {
    if (c >= 'A' && c <= 'Z')
        return c + 32;
    if (c >= 0x00C0 && c <= 0x00D6)
        return c + 32; /* À..Ö -> à..ö, keeps Ñ -> ñ */
    if (c >= 0x00D8 && c <= 0x00DE)
        return c + 32;
    return c;
}

static inline bool niro_is_space(uint32_t c) {
    return c == ' ' || c == '\t' || c == '\r' || c == '\n' ||
           c == '\f' || c == '\v' || c == 0x00A0;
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

static inline bool niro_get_process_memory_by_handle_kb(HANDLE proc, size_t *ws_kb, size_t *private_kb) {
    PROCESS_MEMORY_COUNTERS_EX pmc;
    memset(&pmc, 0, sizeof(pmc));
    pmc.cb = sizeof(pmc);
    if (!GetProcessMemoryInfo(proc, (PROCESS_MEMORY_COUNTERS *)&pmc, sizeof(pmc)))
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
    switch (t) {
        case THEME_SEPIA: return RGB(0xE6, 0xDF, 0xCE);
        case THEME_DARK:  return RGB(0x16, 0x18, 0x1D);
        default:          return RGB(0xE5, 0xE7, 0xEB);
    }
}

static inline COLORREF niro_theme_page_border(ReadingTheme t) {
    switch (t) {
        case THEME_SEPIA: return RGB(0xC2, 0xB8, 0xA0);
        case THEME_DARK:  return RGB(0x32, 0x36, 0x40);
        default:          return RGB(0xC4, 0xC8, 0xCF);
    }
}

/* Search worker entry point (implemented in search_worker.c) */
int run_search_worker(int argc, wchar_t **argv);

#endif /* NIRO_COMMON_H */
