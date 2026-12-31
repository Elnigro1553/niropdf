#ifndef NIRO_INDEX_H
#define NIRO_INDEX_H

#include "common.h"

/* On-disk 256-byte/page (2048-bit) trigram bloom filter index.
 * Stored under %LocalAppData%\LectorPdf\idx\<fnv64>.nidx.
 * 0 KB idle RAM: only mapped while running a search with normalized query len >= 3. */
#define NIRO_BLOOM_BYTES 256

typedef struct NiroTrigramIndex {
    int32_t page_count;
    uint64_t file_size;
    uint8_t *bloom; /* page_count * NIRO_BLOOM_BYTES (when building in RAM) */
} NiroTrigramIndex;

void niro_index_path_for_doc(const wchar_t *pdf_path, uint64_t file_size, wchar_t *out, size_t cap);

/* Builder API (populated for free during first full search) */
bool niro_index_builder_init(NiroTrigramIndex *idx, int32_t page_count, uint64_t file_size);
void niro_index_builder_add_page_norm(NiroTrigramIndex *idx, int32_t page_index, const uint32_t *norm_cps, size_t len);
bool niro_index_builder_save(const NiroTrigramIndex *idx, const wchar_t *pdf_path);
void niro_index_builder_free(NiroTrigramIndex *idx);

/* Zero-copy reader API (mapped only during search) */
typedef struct NiroIndexView {
    HANDLE h_file;
    HANDLE h_map;
    const uint8_t *base;
    int32_t page_count;
} NiroIndexView;

bool niro_index_open_view(const wchar_t *pdf_path, uint64_t file_size, int32_t expected_pages, NiroIndexView *out);
void niro_index_close_view(NiroIndexView *v);
bool niro_index_page_may_match(const NiroIndexView *v, int32_t page_index, const uint32_t *qnorm, size_t qlen);

#endif /* NIRO_INDEX_H */
