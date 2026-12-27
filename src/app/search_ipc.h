#ifndef NIRO_SEARCH_IPC_H
#define NIRO_SEARCH_IPC_H

#include "common.h"
#include "pdf_engine.h"

typedef struct SearchSnippet {
    wchar_t text[64];
    uint8_t match_start;
    uint8_t match_len;
} SearchSnippet;

typedef struct SearchClient SearchClient;

SearchClient *search_client_create(HWND notify_hwnd);
void search_client_destroy(SearchClient *sc);

/* In-process priority-aware search sharing the already-open PdfEngineState (zero extra process/xref copy) */
bool search_client_start(
    SearchClient *sc,
    PdfEngineState *eng,
    const wchar_t *query_w,
    int32_t start_page,
    bool match_case);

bool search_client_start_ex(
    SearchClient *sc,
    PdfEngineState *eng,
    const wchar_t *query_w,
    int32_t start_page,
    bool match_case,
    bool whole_word);

void search_client_cancel(SearchClient *sc);
void search_client_clear(SearchClient *sc);
void search_client_wait(SearchClient *sc);

bool search_client_is_running(const SearchClient *sc);
int32_t search_client_match_count(const SearchClient *sc);
int32_t search_client_pages_done(const SearchClient *sc);
double search_client_first_match_ms(const SearchClient *sc);
double search_client_total_ms(const SearchClient *sc);

/* Thread-safe snapshot pointer access for UI paint thread (call lock/unlock around reads) */
const SearchMatch *search_client_lock_matches(SearchClient *sc, int32_t *out_count);
const SearchSnippet *search_client_get_snippets_locked(const SearchClient *sc);
void search_client_unlock_matches(SearchClient *sc);

#endif /* NIRO_SEARCH_IPC_H */
