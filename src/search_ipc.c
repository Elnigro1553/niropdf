#include "search_ipc.h"

struct SearchClient {
    HWND notify_hwnd;
    CRITICAL_SECTION cs;

    PdfEngineState *eng;
    wchar_t query_w[256];
    int32_t start_page;
    bool match_case;

    SearchMatch *matches;
    SearchSnippet *snippets;
    int32_t match_count;
    int32_t match_cap;

    volatile LONG running;
    volatile LONG cancel_flag;
    volatile LONG pages_done;
    double start_ms;
    double first_match_ms;
    double total_ms;

    HANDLE thread_handle;
};

static size_t build_normalized_query(const wchar_t *query_w, bool match_case, uint32_t **out_q) {
    size_t wlen = wcslen(query_w);
    uint32_t *q = (uint32_t *)malloc((wlen + 1) * sizeof(uint32_t));
    if (!q) return 0;

    size_t qlen = 0;
    bool last_space = true;
    for (size_t i = 0; i < wlen; i++) {
        uint32_t cp = (uint32_t)query_w[i];
        if (cp >= 0xD800 && cp <= 0xDBFF && i + 1 < wlen) {
            uint32_t lo = (uint32_t)query_w[i + 1];
            if (lo >= 0xDC00 && lo <= 0xDFFF) {
                cp = 0x10000 + (((cp - 0xD800) << 10) | (lo - 0xDC00));
                i++;
            }
        }
        if (cp == 0 || cp == 0x00AD) continue;
        if (niro_is_space(cp)) {
            if (!last_space) { q[qlen++] = ' '; last_space = true; }
            continue;
        }
        last_space = false;
        q[qlen++] = niro_normalize_char(cp, match_case);
    }
    while (qlen > 0 && q[qlen - 1] == ' ') qlen--;
    *out_q = q;
    return qlen;
}

static void append_cp_utf16(wchar_t *dst, size_t cap, size_t *io_len, uint32_t cp) {
    if (cp == 0) return;
    if (cp <= 0xFFFF) {
        if (*io_len + 1 < cap) dst[(*io_len)++] = (wchar_t)cp;
    } else if (cp <= 0x10FFFF) {
        if (*io_len + 2 < cap) {
            uint32_t u = cp - 0x10000;
            dst[(*io_len)++] = (wchar_t)(0xD800 + (u >> 10));
            dst[(*io_len)++] = (wchar_t)(0xDC00 + (u & 0x3FF));
        }
    }
}

static void build_snippet(const PdfSearchTextBuf *buf, size_t match_idx, size_t match_len, SearchSnippet *out) {
    memset(out, 0, sizeof(*out));
    if (!buf || !buf->chars || match_idx >= buf->len) return;

    const size_t cap = 64;
    const size_t max_chars = cap - 2; /* leave room for optional trailing ellipsis + NUL */
    size_t lead = 18;
    size_t start = (match_idx > lead) ? (match_idx - lead) : 0;
    size_t match_end = match_idx + match_len;
    if (match_end > buf->len) match_end = buf->len;

    size_t len = 0;
    if (start > 0) {
        out->text[len++] = L'\x2026'; /* ellipsis */
    }
    for (size_t k = start; k < match_idx && len < 22; k++) {
        uint32_t cp = buf->chars[k].orig_cp ? buf->chars[k].orig_cp : buf->chars[k].norm_cp;
        append_cp_utf16(out->text, cap - 1, &len, cp);
    }

    size_t ms = len;
    for (size_t k = match_idx; k < match_end && len < max_chars; k++) {
        uint32_t cp = buf->chars[k].orig_cp ? buf->chars[k].orig_cp : buf->chars[k].norm_cp;
        append_cp_utf16(out->text, cap - 1, &len, cp);
    }
    size_t me = len;

    size_t k = match_end;
    while (k < buf->len && len < max_chars) {
        uint32_t cp = buf->chars[k].orig_cp ? buf->chars[k].orig_cp : buf->chars[k].norm_cp;
        size_t before = len;
        append_cp_utf16(out->text, cap - 1, &len, cp);
        if (len == before) break;
        k++;
    }
    if (k < buf->len && len + 1 < cap) {
        out->text[len++] = L'\x2026';
    }
    out->text[len] = L'\0';
    out->match_start = (uint8_t)(ms <= 255 ? ms : 255);
    out->match_len = (uint8_t)((me > ms && (me - ms) <= 255) ? (me - ms) : 0);
}

static void push_match(SearchClient *sc, SearchMatch m, const SearchSnippet *snip, bool *notified_first, DWORD *last_notify_tick, int32_t page_done) {
    EnterCriticalSection(&sc->cs);
    if (sc->match_count >= sc->match_cap) {
        int32_t ncap = sc->match_cap ? sc->match_cap * 2 : 256;
        SearchMatch *nm = (SearchMatch *)realloc(sc->matches, (size_t)ncap * sizeof(SearchMatch));
        SearchSnippet *ns = nm ? (SearchSnippet *)realloc(sc->snippets, (size_t)ncap * sizeof(SearchSnippet)) : NULL;
        if (nm) sc->matches = nm;
        if (ns) sc->snippets = ns;
        if (nm && ns) {
            sc->match_cap = ncap;
        }
    }
    if (sc->match_count < sc->match_cap && sc->matches && sc->snippets) {
        sc->matches[sc->match_count] = m;
        if (snip) sc->snippets[sc->match_count] = *snip;
        else memset(&sc->snippets[sc->match_count], 0, sizeof(SearchSnippet));
        sc->match_count++;
    }
    if (sc->first_match_ms < 0.0) {
        sc->first_match_ms = niro_now_ms() - sc->start_ms;
    }
    LeaveCriticalSection(&sc->cs);

    DWORD now = GetTickCount();
    if (!*notified_first || (now - *last_notify_tick) >= 120) {
        *notified_first = true;
        *last_notify_tick = now;
        if (sc->notify_hwnd)
            PostMessageW(sc->notify_hwnd, WM_APP_SEARCH_PROGRESS, (WPARAM)page_done, 0);
    }
}

static DWORD WINAPI search_thread_proc(LPVOID param) {
    SearchClient *sc = (SearchClient *)param;
    PdfEngineState *eng = sc->eng;
    int32_t page_count = pdf_engine_page_count(eng);
    if (!eng || page_count <= 0) {
        InterlockedExchange(&sc->running, 0);
        if (sc->notify_hwnd) PostMessageW(sc->notify_hwnd, WM_APP_SEARCH_DONE, 0, 0);
        return 0;
    }

    uint32_t *qnorm = NULL;
    size_t qlen = build_normalized_query(sc->query_w, sc->match_case, &qnorm);
    if (qlen == 0) {
        free(qnorm);
        InterlockedExchange(&sc->running, 0);
        if (sc->notify_hwnd) PostMessageW(sc->notify_hwnd, WM_APP_SEARCH_DONE, 0, 0);
        return 0;
    }

    int32_t start_page = sc->start_page;
    if (start_page < 0 || start_page >= page_count) start_page = 0;

    PdfSearchTextBuf buf = {0};
    bool notified_first = false;
    DWORD last_notify_tick = GetTickCount();

    for (int32_t step = 0; step < page_count; step++) {
        if (InterlockedCompareExchange(&sc->cancel_flag, 0, 0))
            break;

        int32_t pidx = (start_page + step) % page_count;
        bool purge_after = (((step + 1) % NIRO_SEARCH_PURGE_PAGES) == 0);

        if (!pdf_engine_extract_page_search_text(eng, pidx, sc->match_case, purge_after, &buf))
            continue;

        if (buf.len >= qlen) {
            size_t limit = buf.len - qlen;
            uint32_t q0 = qnorm[0];
            for (size_t i = 0; i <= limit; ) {
                if (buf.chars[i].norm_cp != q0) {
                    i++;
                    continue;
                }
                bool hit = true;
                for (size_t j = 1; j < qlen; j++) {
                    if (buf.chars[i + j].norm_cp != qnorm[j]) { hit = false; break; }
                }
                if (!hit) { i++; continue; }

                /* Merge consecutive glyph boxes on the same baseline */
                SearchSnippet snip;
                build_snippet(&buf, i, qlen, &snip);
                PdfPageChar first_c = buf.chars[i];
                float x0 = first_c.x0, y0 = first_c.y0, x1 = first_c.x1, y1 = first_c.y1;
                for (size_t j = 1; j < qlen; j++) {
                    PdfPageChar cc = buf.chars[i + j];
                    if (cc.x1 <= cc.x0 && cc.y1 <= cc.y0) continue;
                    if (fabsf(cc.y0 - y0) > (y1 - y0) * 0.8f && (x1 > x0)) {
                        SearchMatch m = { pidx, x0, y0, x1, y1 };
                        push_match(sc, m, &snip, &notified_first, &last_notify_tick, step + 1);
                        x0 = cc.x0; y0 = cc.y0; x1 = cc.x1; y1 = cc.y1;
                    } else {
                        if (cc.x0 < x0) x0 = cc.x0;
                        if (cc.y0 < y0) y0 = cc.y0;
                        if (cc.x1 > x1) x1 = cc.x1;
                        if (cc.y1 > y1) y1 = cc.y1;
                    }
                }
                SearchMatch m = { pidx, x0, y0, x1, y1 };
                push_match(sc, m, &snip, &notified_first, &last_notify_tick, step + 1);
                i += qlen;
            }
        }

        InterlockedExchange(&sc->pages_done, (LONG)(step + 1));
        if (((step + 1) % 128) == 0) {
            EmptyWorkingSet(GetCurrentProcess());
        }
        DWORD now = GetTickCount();
        if (sc->notify_hwnd && (now - last_notify_tick) >= 180) {
            last_notify_tick = now;
            PostMessageW(sc->notify_hwnd, WM_APP_SEARCH_PROGRESS, (WPARAM)(step + 1), 0);
        }
    }

    free(buf.chars);
    free(qnorm);
    if (!InterlockedCompareExchange(&sc->cancel_flag, 0, 0)) {
        pdf_engine_trim_memory(eng);
    }

    EnterCriticalSection(&sc->cs);
    sc->total_ms = niro_now_ms() - sc->start_ms;
    LeaveCriticalSection(&sc->cs);

    InterlockedExchange(&sc->running, 0);
    if (sc->notify_hwnd && !InterlockedCompareExchange(&sc->cancel_flag, 0, 0)) {
        PostMessageW(sc->notify_hwnd, WM_APP_SEARCH_DONE, (WPARAM)sc->match_count, 0);
    }
    return 0;
}

SearchClient *search_client_create(HWND notify_hwnd) {
    SearchClient *sc = (SearchClient *)calloc(1, sizeof(SearchClient));
    if (!sc) return NULL;
    sc->notify_hwnd = notify_hwnd;
    sc->first_match_ms = -1.0;
    InitializeCriticalSection(&sc->cs);
    return sc;
}

void search_client_destroy(SearchClient *sc) {
    if (!sc) return;
    search_client_cancel(sc);
    free(sc->matches);
    free(sc->snippets);
    DeleteCriticalSection(&sc->cs);
    free(sc);
}

void search_client_cancel(SearchClient *sc) {
    if (!sc) return;
    InterlockedExchange(&sc->cancel_flag, 1);
    if (sc->thread_handle) {
        WaitForSingleObject(sc->thread_handle, INFINITE);
        CloseHandle(sc->thread_handle);
        sc->thread_handle = NULL;
    }
    InterlockedExchange(&sc->running, 0);
}

void search_client_clear(SearchClient *sc) {
    if (!sc) return;
    search_client_cancel(sc);
    EnterCriticalSection(&sc->cs);
    free(sc->matches);
    free(sc->snippets);
    sc->matches = NULL;
    sc->snippets = NULL;
    sc->match_cap = 0;
    sc->match_count = 0;
    sc->first_match_ms = -1.0;
    sc->total_ms = 0.0;
    LeaveCriticalSection(&sc->cs);
    InterlockedExchange(&sc->pages_done, 0);
}

void search_client_wait(SearchClient *sc) {
    if (!sc || !sc->thread_handle) return;
    WaitForSingleObject(sc->thread_handle, INFINITE);
    CloseHandle(sc->thread_handle);
    sc->thread_handle = NULL;
}

bool search_client_start(
    SearchClient *sc,
    PdfEngineState *eng,
    const wchar_t *query_w,
    int32_t start_page,
    bool match_case)
{
    if (!sc || !eng || !pdf_engine_is_open(eng) || !query_w || !*query_w)
        return false;

    search_client_clear(sc);

    sc->eng = eng;
    wcsncpy_s(sc->query_w, 256, query_w, _TRUNCATE);
    sc->start_page = start_page;
    sc->match_case = match_case;
    sc->start_ms = niro_now_ms();
    sc->first_match_ms = -1.0;
    InterlockedExchange(&sc->cancel_flag, 0);
    InterlockedExchange(&sc->running, 1);

    sc->thread_handle = CreateThread(NULL, 128 * 1024, search_thread_proc, sc, 0, NULL);
    if (!sc->thread_handle) {
        InterlockedExchange(&sc->running, 0);
        return false;
    }
    SetThreadPriority(sc->thread_handle, THREAD_PRIORITY_BELOW_NORMAL);
    return true;
}

bool search_client_is_running(const SearchClient *sc) {
    return sc && InterlockedCompareExchange((volatile LONG *)&sc->running, 0, 0) != 0;
}

int32_t search_client_match_count(const SearchClient *sc) {
    return sc ? sc->match_count : 0;
}

int32_t search_client_pages_done(const SearchClient *sc) {
    return sc ? (int32_t)InterlockedCompareExchange((volatile LONG *)&sc->pages_done, 0, 0) : 0;
}

double search_client_first_match_ms(const SearchClient *sc) {
    return sc ? sc->first_match_ms : -1.0;
}

double search_client_total_ms(const SearchClient *sc) {
    return sc ? sc->total_ms : 0.0;
}

const SearchMatch *search_client_lock_matches(SearchClient *sc, int32_t *out_count) {
    if (!sc) {
        if (out_count) *out_count = 0;
        return NULL;
    }
    EnterCriticalSection(&sc->cs);
    if (out_count) *out_count = sc->match_count;
    return sc->matches;
}

const SearchSnippet *search_client_get_snippets_locked(const SearchClient *sc) {
    return sc ? sc->snippets : NULL;
}

void search_client_unlock_matches(SearchClient *sc) {
    if (!sc) return;
    LeaveCriticalSection(&sc->cs);
}
