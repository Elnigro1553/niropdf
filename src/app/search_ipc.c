#include "search_ipc.h"
#include "niro_core.h"
#include "niro_search.h"
#include "niro_index.h"

struct SearchClient {
    HWND notify_hwnd;
    CRITICAL_SECTION cs;

    PdfEngineState *eng;
    wchar_t query_w[256];
    int32_t start_page;
    bool match_case;
    bool whole_word;

    SearchMatch *matches;
    SearchSnippet *snippets;
    int32_t match_count;
    int32_t match_cap;

    volatile LONG running;
    volatile LONG cancel_flag;
    volatile LONG pages_done;
    volatile LONG pages_skipped;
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

static void build_snippet_generic(const void *base, size_t stride, size_t orig_off, size_t norm_off,
                                  size_t total_len, size_t match_idx, size_t match_len, SearchSnippet *out) {
    memset(out, 0, sizeof(*out));
    if (!base || match_idx >= total_len) return;
    const uint8_t *bytes = (const uint8_t *)base;
    const size_t cap = 64, max_chars = cap - 2;
    size_t start = (match_idx > 18) ? (match_idx - 18) : 0;
    size_t match_end = match_idx + match_len;
    if (match_end > total_len) match_end = total_len;
    size_t len = 0;
    if (start > 0) out->text[len++] = L'\x2026';
    for (size_t k = start; k < match_idx && len < 22; k++) {
        uint32_t orig = *(const uint32_t *)(bytes + k * stride + orig_off);
        uint32_t norm = *(const uint32_t *)(bytes + k * stride + norm_off);
        append_cp_utf16(out->text, cap - 1, &len, orig ? orig : norm);
    }
    size_t ms = len;
    for (size_t k = match_idx; k < match_end && len < max_chars; k++) {
        uint32_t orig = *(const uint32_t *)(bytes + k * stride + orig_off);
        uint32_t norm = *(const uint32_t *)(bytes + k * stride + norm_off);
        append_cp_utf16(out->text, cap - 1, &len, orig ? orig : norm);
    }
    size_t me = len;
    size_t k = match_end;
    while (k < total_len && len < max_chars) {
        uint32_t orig = *(const uint32_t *)(bytes + k * stride + orig_off);
        uint32_t norm = *(const uint32_t *)(bytes + k * stride + norm_off);
        size_t before = len;
        append_cp_utf16(out->text, cap - 1, &len, orig ? orig : norm);
        if (len == before) break;
        k++;
    }
    if (k < total_len && len + 1 < cap) out->text[len++] = L'\x2026';
    out->text[len] = L'\0';
    out->match_start = (uint8_t)(ms <= 255 ? ms : 255);
    out->match_len = (uint8_t)((me > ms && (me - ms) <= 255) ? (me - ms) : 0);
}

static void build_snippet_from_extracted(const NiroExtractedChar *chars, size_t total_len,
                                         size_t match_idx, size_t match_len, SearchSnippet *out) {
    build_snippet_generic(chars, sizeof(NiroExtractedChar),
                          offsetof(NiroExtractedChar, orig_cp),
                          offsetof(NiroExtractedChar, norm_cp),
                          total_len, match_idx, match_len, out);
}

static void build_snippet(const PdfSearchTextBuf *buf, size_t match_idx, size_t match_len, SearchSnippet *out) {
    if (!buf) { memset(out, 0, sizeof(*out)); return; }
    build_snippet_generic(buf->chars, sizeof(PdfPageChar),
                          offsetof(PdfPageChar, orig_cp),
                          offsetof(PdfPageChar, norm_cp),
                          buf->len, match_idx, match_len, out);
}

static void push_match(SearchClient *sc, SearchMatch m, const SearchSnippet *snip, bool *notified_first, DWORD *last_notify_tick, int32_t page_done) {
    EnterCriticalSection(&sc->cs);
    if (sc->match_count >= sc->match_cap) {
        int32_t ncap = sc->match_cap ? sc->match_cap * 2 : 256;
        SearchMatch *nm = (SearchMatch *)realloc(sc->matches, (size_t)ncap * sizeof(SearchMatch));
        SearchSnippet *ns = nm ? (SearchSnippet *)realloc(sc->snippets, (size_t)ncap * sizeof(SearchSnippet)) : NULL;
        if (nm) sc->matches = nm;
        if (ns) sc->snippets = ns;
        if (nm && ns) sc->match_cap = ncap;
    }
    if (sc->match_count < sc->match_cap && sc->matches && sc->snippets) {
        sc->matches[sc->match_count] = m;
        sc->snippets[sc->match_count] = snip ? *snip : (SearchSnippet){0};
        sc->match_count++;
    }
    if (sc->first_match_ms < 0.0) {
        sc->first_match_ms = niro_now_ms() - sc->start_ms;
    }
    LeaveCriticalSection(&sc->cs);

    if (sc->notify_hwnd) {
        DWORD now = GetTickCount();
        if (!*notified_first || (now - *last_notify_tick) >= 120) {
            *notified_first = true;
            *last_notify_tick = now;
            PostMessageW(sc->notify_hwnd, WM_APP_SEARCH_PROGRESS, (WPARAM)page_done, 0);
        }
    }
}

/* --- Multi-threaded lock-free NiroCore search worker --- */

typedef struct MtHit {
    int32_t step;
    SearchMatch m;
    SearchSnippet snip;
} MtHit;

static inline bool sc_is_word_cp(uint32_t cp) {
    if (cp >= '0' && cp <= '9') return true;
    if (cp >= 'A' && cp <= 'Z') return true;
    if (cp >= 'a' && cp <= 'z') return true;
    if (cp == '_') return true;
    if (cp >= 0xC0 && cp <= 0x024F) return true;
    if (cp >= 0x0370 && cp <= 0x04FF) return true;
    return false;
}

typedef struct MtSearchCtx {
    SearchClient *sc;
    const NiroCoreDoc *core;
    int32_t page_count;
    int32_t start_page;
    const uint32_t *qnorm;
    size_t qlen;
    bool match_case;
    bool whole_word;
    volatile LONG next_step;
    volatile LONG notified_first;

    const NiroIndexView *idx_view;
    bool use_index;
    NiroTrigramIndex *idx_builder; /* non-NULL only if !match_case && building index */
    HANDLE heap;

    CRITICAL_SECTION hits_cs;
    MtHit *hits;
    int32_t hit_count;
    int32_t hit_cap;
} MtSearchCtx;

static void mt_push_hit(MtSearchCtx *mc, int32_t step, SearchMatch m, const SearchSnippet *snip) {
    EnterCriticalSection(&mc->hits_cs);
    if (mc->hit_count >= mc->hit_cap) {
        int32_t ncap = mc->hit_cap ? mc->hit_cap * 2 : 256;
        MtHit *nh;
        if (mc->heap) {
            nh = (MtHit *)(mc->hits ? HeapReAlloc(mc->heap, 0, mc->hits, (SIZE_T)ncap * sizeof(MtHit))
                                    : HeapAlloc(mc->heap, 0, (SIZE_T)ncap * sizeof(MtHit)));
        } else {
            nh = (MtHit *)realloc(mc->hits, (size_t)ncap * sizeof(MtHit));
        }
        if (nh) { mc->hits = nh; mc->hit_cap = ncap; }
    }
    if (mc->hit_count < mc->hit_cap && mc->hits) {
        mc->hits[mc->hit_count].step = step;
        mc->hits[mc->hit_count].m = m;
        mc->hits[mc->hit_count].snip = *snip;
        mc->hit_count++;
    }
    if (mc->sc->first_match_ms < 0.0) {
        mc->sc->first_match_ms = niro_now_ms() - mc->sc->start_ms;
    }
    LeaveCriticalSection(&mc->hits_cs);
}

static DWORD WINAPI mt_worker_proc(LPVOID param) {
    MtSearchCtx *mc = (MtSearchCtx *)param;
    NiroSearchScratch scratch;
    niro_search_scratch_init_heap(&scratch, mc->heap);
    NiroCharVec vec;
    niro_char_vec_init_heap(&vec, mc->heap);
    uint32_t *norm_buf = NULL;
    size_t norm_cap = 0;

    for (;;) {
        if (InterlockedCompareExchange(&mc->sc->cancel_flag, 0, 0)) break;
        LONG step = InterlockedIncrement(&mc->next_step) - 1;
        if (step >= mc->page_count) break;

        int32_t pidx = (mc->start_page + (int32_t)step) % mc->page_count;

        /* Skip guaranteed non-matching pages using 32-byte/page trigram bloom index! */
        if (mc->use_index && mc->qlen >= 3 && !niro_index_page_may_match(mc->idx_view, pidx, mc->qnorm, mc->qlen)) {
            LONG done = InterlockedIncrement(&mc->sc->pages_done);
            InterlockedIncrement(&mc->sc->pages_skipped);
            if ((done & 511) == 0) EmptyWorkingSet(GetCurrentProcess());
            continue;
        }

        if (!niro_search_extract_page(mc->core, pidx, mc->match_case, true, &scratch, &vec)) {
            LONG done = InterlockedIncrement(&mc->sc->pages_done);
            if ((done & 511) == 0) EmptyWorkingSet(GetCurrentProcess());
            continue;
        }

        /* Populate trigram bloom index for free on first full scan (case-insensitive) */
        if (mc->idx_builder && vec.len >= 3) {
            if (vec.len > norm_cap) {
                uint32_t *nb;
                if (mc->heap) {
                    nb = (uint32_t *)(norm_buf ? HeapReAlloc(mc->heap, 0, norm_buf, (SIZE_T)vec.len * sizeof(uint32_t))
                                               : HeapAlloc(mc->heap, 0, (SIZE_T)vec.len * sizeof(uint32_t)));
                } else {
                    nb = (uint32_t *)realloc(norm_buf, vec.len * sizeof(uint32_t));
                }
                if (nb) { norm_buf = nb; norm_cap = vec.len; }
            }
            if (norm_buf && norm_cap >= vec.len) {
                for (size_t k = 0; k < vec.len; k++) norm_buf[k] = vec.items[k].norm_cp;
                niro_index_builder_add_page_norm(mc->idx_builder, pidx, norm_buf, vec.len);
            }
        }

        if (vec.len >= mc->qlen) {
            size_t limit = vec.len - mc->qlen;
            uint32_t q0 = mc->qnorm[0];
            for (size_t i = 0; i <= limit; ) {
                if (vec.items[i].norm_cp != q0) { i++; continue; }
                bool hit = true;
                for (size_t j = 1; j < mc->qlen; j++) {
                    if (vec.items[i + j].norm_cp != mc->qnorm[j]) { hit = false; break; }
                }
                if (!hit) { i++; continue; }
                if (mc->whole_word) {
                    if (i > 0 && sc_is_word_cp(vec.items[i - 1].norm_cp)) { i++; continue; }
                    if (i + mc->qlen < vec.len && sc_is_word_cp(vec.items[i + mc->qlen].norm_cp)) { i++; continue; }
                }

                SearchSnippet snip;
                build_snippet_from_extracted(vec.items, vec.len, i, mc->qlen, &snip);
                NiroExtractedChar fc = vec.items[i];
                float x0 = fc.x0, y0 = fc.y0, x1 = fc.x1, y1 = fc.y1;
                for (size_t j = 1; j < mc->qlen; j++) {
                    NiroExtractedChar cc = vec.items[i + j];
                    if (cc.x1 <= cc.x0 && cc.y1 <= cc.y0) continue;
                    if (fabsf(cc.y0 - y0) > (y1 - y0) * 0.8f && (x1 > x0)) {
                        SearchMatch m = { pidx, x0, y0, x1, y1 };
                        mt_push_hit(mc, (int32_t)step, m, &snip);
                        x0 = cc.x0; y0 = cc.y0; x1 = cc.x1; y1 = cc.y1;
                    } else {
                        if (cc.x0 < x0) x0 = cc.x0;
                        if (cc.y0 < y0) y0 = cc.y0;
                        if (cc.x1 > x1) x1 = cc.x1;
                        if (cc.y1 > y1) y1 = cc.y1;
                    }
                }
                SearchMatch m = { pidx, x0, y0, x1, y1 };
                mt_push_hit(mc, (int32_t)step, m, &snip);
                i += mc->qlen;
            }
        }
        LONG done = InterlockedIncrement(&mc->sc->pages_done);
        if ((done & 511) == 0) EmptyWorkingSet(GetCurrentProcess());
    }

    if (norm_buf) {
        if (mc->heap) HeapFree(mc->heap, 0, norm_buf);
        else free(norm_buf);
    }
    niro_char_vec_free(&vec);
    niro_search_scratch_free(&scratch);
    return 0;
}

static int cmp_mt_hit(const void *a, const void *b) {
    const MtHit *ha = (const MtHit *)a;
    const MtHit *hb = (const MtHit *)b;
    if (ha->step != hb->step) return ha->step - hb->step;
    if (ha->m.y0 != hb->m.y0) return (ha->m.y0 < hb->m.y0) ? -1 : 1;
    return (ha->m.x0 < hb->m.x0) ? -1 : (ha->m.x0 > hb->m.x0 ? 1 : 0);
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

    /* Fast path: lock-free multi-threaded NiroCore search + trigram bloom index! */
    const NiroCoreDoc *core = pdf_engine_get_nirocore(eng);
    if (core) {
        MtSearchCtx mc;
        memset(&mc, 0, sizeof(mc));
        mc.sc = sc;
        mc.core = core;
        mc.page_count = page_count;
        mc.start_page = start_page;
        mc.qnorm = qnorm;
        mc.qlen = qlen;
        mc.match_case = sc->match_case;
        mc.whole_word = sc->whole_word;
        InitializeCriticalSection(&mc.hits_cs);

        NiroIndexView idx_view;
        bool has_idx = (!sc->match_case && qlen >= 3) &&
                       niro_index_open_view(niro_core_path(core), niro_core_file_size(core), page_count, &idx_view);
        if (has_idx) {
            mc.idx_view = &idx_view;
            mc.use_index = true;
        }

        NiroTrigramIndex idx_builder;
        bool build_idx = (!has_idx && !sc->match_case && page_count >= 64) &&
                         niro_index_builder_init(&idx_builder, page_count, niro_core_file_size(core));
        if (build_idx) mc.idx_builder = &idx_builder;

        /* All search scratch allocations live in a private destroyable Win32 heap
         * so 100% of temporary pages return to Windows immediately after search! */
        HANDLE search_heap = HeapCreate(0, 0, 0);
        mc.heap = search_heap;

        SYSTEM_INFO si; GetSystemInfo(&si);
        int nthreads = (int)si.dwNumberOfProcessors;
        if (nthreads > 2) nthreads = 2; /* 2 threads: minimal peak RAM & LFH churn */
        if (nthreads < 1) nthreads = 1;
        if (page_count < 32) nthreads = 1;

        HANDLE ths[2] = {0};
        for (int t = 1; t < nthreads; t++) {
            ths[t] = CreateThread(NULL, 128 * 1024, mt_worker_proc, &mc, 0, NULL);
            if (ths[t]) SetThreadPriority(ths[t], THREAD_PRIORITY_BELOW_NORMAL);
        }
        mt_worker_proc(&mc);
        for (int t = 1; t < nthreads; t++) {
            if (ths[t]) { WaitForSingleObject(ths[t], INFINITE); CloseHandle(ths[t]); }
        }

        if (has_idx) niro_index_close_view(&idx_view);
        if (build_idx) {
            if (!InterlockedCompareExchange(&sc->cancel_flag, 0, 0)) {
                niro_index_builder_save(&idx_builder, niro_core_path(core));
            }
            niro_index_builder_free(&idx_builder);
        }

        if (!InterlockedCompareExchange(&sc->cancel_flag, 0, 0) && mc.hit_count > 0) {
            qsort(mc.hits, (size_t)mc.hit_count, sizeof(MtHit), cmp_mt_hit);
            EnterCriticalSection(&sc->cs);
            sc->matches = (SearchMatch *)malloc((size_t)mc.hit_count * sizeof(SearchMatch));
            sc->snippets = (SearchSnippet *)malloc((size_t)mc.hit_count * sizeof(SearchSnippet));
            if (sc->matches && sc->snippets) {
                for (int32_t i = 0; i < mc.hit_count; i++) {
                    sc->matches[i] = mc.hits[i].m;
                    sc->snippets[i] = mc.hits[i].snip;
                }
                sc->match_count = mc.hit_count;
                sc->match_cap = mc.hit_count;
            }
            LeaveCriticalSection(&sc->cs);
        }

        if (search_heap) {
            HeapDestroy(search_heap);
            mc.hits = NULL;
        } else {
            free(mc.hits);
        }
        DeleteCriticalSection(&mc.hits_cs);
        free(qnorm);
        niro_core_trim_caches((NiroCoreDoc *)core);
        HeapCompact(GetProcessHeap(), 0);
        EmptyWorkingSet(GetCurrentProcess());
        EnterCriticalSection(&sc->cs);
        sc->total_ms = niro_now_ms() - sc->start_ms;
        LeaveCriticalSection(&sc->cs);
        InterlockedExchange(&sc->running, 0);
        if (sc->notify_hwnd && !InterlockedCompareExchange(&sc->cancel_flag, 0, 0)) {
            PostMessageW(sc->notify_hwnd, WM_APP_SEARCH_DONE, (WPARAM)sc->match_count, 0);
        }
        return 0;
    }

    /* Fallback single-threaded path (encrypted/corrupt PDFs via sandboxed niro_fallback.exe) */
    PdfSearchTextBuf buf = {0};
    bool notified_first = false;
    DWORD last_notify_tick = GetTickCount();

    for (int32_t step = 0; step < page_count; step++) {
        if (InterlockedCompareExchange(&sc->cancel_flag, 0, 0)) break;
        int32_t pidx = (start_page + step) % page_count;
        bool purge_after = (((step + 1) % NIRO_SEARCH_PURGE_PAGES) == 0);
        if (!pdf_engine_extract_page_search_text(eng, pidx, sc->match_case, purge_after, &buf)) continue;

        if (buf.len >= qlen) {
            size_t limit = buf.len - qlen;
            uint32_t q0 = qnorm[0];
            for (size_t i = 0; i <= limit; ) {
                if (buf.chars[i].norm_cp != q0) { i++; continue; }
                bool hit = true;
                for (size_t j = 1; j < qlen; j++) {
                    if (buf.chars[i + j].norm_cp != qnorm[j]) { hit = false; break; }
                }
                if (!hit) { i++; continue; }
                if (sc->whole_word) {
                    if (i > 0 && sc_is_word_cp(buf.chars[i - 1].norm_cp)) { i++; continue; }
                    if (i + qlen < buf.len && sc_is_word_cp(buf.chars[i + qlen].norm_cp)) { i++; continue; }
                }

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
    }

    free(buf.chars);
    free(qnorm);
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
    InterlockedExchange(&sc->pages_skipped, 0);
}

void search_client_wait(SearchClient *sc) {
    if (!sc || !sc->thread_handle) return;
    WaitForSingleObject(sc->thread_handle, INFINITE);
    CloseHandle(sc->thread_handle);
    sc->thread_handle = NULL;
}

bool search_client_start_ex(SearchClient *sc, PdfEngineState *eng, const wchar_t *query_w, int32_t start_page, bool match_case, bool whole_word) {
    if (!sc || !eng || !pdf_engine_is_open(eng) || !query_w || !*query_w) return false;
    search_client_clear(sc);
    sc->eng = eng;
    wcsncpy_s(sc->query_w, 256, query_w, _TRUNCATE);
    sc->start_page = start_page;
    sc->match_case = match_case;
    sc->whole_word = whole_word;
    sc->start_ms = niro_now_ms();
    sc->first_match_ms = -1.0;
    InterlockedExchange(&sc->cancel_flag, 0);
    InterlockedExchange(&sc->running, 1);
    sc->thread_handle = CreateThread(NULL, 128 * 1024, search_thread_proc, sc, 0, NULL);
    if (!sc->thread_handle) { InterlockedExchange(&sc->running, 0); return false; }
    SetThreadPriority(sc->thread_handle, THREAD_PRIORITY_BELOW_NORMAL);
    return true;
}

bool search_client_start(SearchClient *sc, PdfEngineState *eng, const wchar_t *query_w, int32_t start_page, bool match_case) {
    return search_client_start_ex(sc, eng, query_w, start_page, match_case, false);
}

bool search_client_is_running(const SearchClient *sc) {
    return sc && InterlockedCompareExchange((volatile LONG *)&sc->running, 0, 0) != 0;
}
int32_t search_client_match_count(const SearchClient *sc) { return sc ? sc->match_count : 0; }
int32_t search_client_pages_done(const SearchClient *sc) {
    return sc ? (int32_t)InterlockedCompareExchange((volatile LONG *)&sc->pages_done, 0, 0) : 0;
}
double search_client_first_match_ms(const SearchClient *sc) { return sc ? sc->first_match_ms : -1.0; }
double search_client_total_ms(const SearchClient *sc) { return sc ? sc->total_ms : 0.0; }

const SearchMatch *search_client_lock_matches(SearchClient *sc, int32_t *out_count) {
    if (!sc) { if (out_count) *out_count = 0; return NULL; }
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
