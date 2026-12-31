#include "niro_index.h"

#define NIRO_IDX_MAGIC   0x5844494E524F4E49ULL /* "NIROINDX" */
#define NIRO_IDX_VERSION 3u

typedef struct NiroIdxHeader {
    uint64_t magic;
    uint32_t version;
    int32_t page_count;
    uint64_t file_size;
} NiroIdxHeader;

static uint64_t fnv1a_path(const wchar_t *path, uint64_t file_size) {
    uint64_t h = 14695981039346656037ULL;
    for (const wchar_t *p = path; p && *p; p++) {
        wchar_t c = (*p >= L'A' && *p <= L'Z') ? (wchar_t)(*p + 32) : *p;
        h ^= (uint64_t)(c & 0xFFu);
        h *= 1099511628211ULL;
        h ^= (uint64_t)((c >> 8) & 0xFFu);
        h *= 1099511628211ULL;
    }
    h ^= file_size;
    h *= 1099511628211ULL;
    return h;
}

#define NIRO_BLOOM_BIT_MASK ((NIRO_BLOOM_BYTES * 8u) - 1u)

static inline void bloom_set_trigram(uint8_t bloom[NIRO_BLOOM_BYTES], uint32_t a, uint32_t b, uint32_t c) {
    uint32_t h1 = (a * 2654435761u) ^ (b * 2246822519u) ^ (c * 3266489917u);
    uint32_t h2 = (h1 >> 16) ^ (a * 668265263u + b * 374761393u + c * 1597334677u);
    bloom[(h1 & NIRO_BLOOM_BIT_MASK) >> 3] |= (uint8_t)(1u << (h1 & 7u));
    bloom[(h2 & NIRO_BLOOM_BIT_MASK) >> 3] |= (uint8_t)(1u << (h2 & 7u));
}

static inline bool bloom_test_trigram(const uint8_t bloom[NIRO_BLOOM_BYTES], uint32_t a, uint32_t b, uint32_t c) {
    uint32_t h1 = (a * 2654435761u) ^ (b * 2246822519u) ^ (c * 3266489917u);
    uint32_t h2 = (h1 >> 16) ^ (a * 668265263u + b * 374761393u + c * 1597334677u);
    if ((bloom[(h1 & NIRO_BLOOM_BIT_MASK) >> 3] & (uint8_t)(1u << (h1 & 7u))) == 0) return false;
    if ((bloom[(h2 & NIRO_BLOOM_BIT_MASK) >> 3] & (uint8_t)(1u << (h2 & 7u))) == 0) return false;
    return true;
}

void niro_index_path_for_doc(const wchar_t *pdf_path, uint64_t file_size, wchar_t *out, size_t cap) {
    if (!out || cap == 0) return;
    out[0] = L'\0';
    wchar_t base[MAX_PATH] = {0};
    if (!GetEnvironmentVariableW(L"LOCALAPPDATA", base, MAX_PATH) || !base[0]) return;
    wchar_t dir[MAX_PATH];
    swprintf(dir, MAX_PATH, L"%s\\LectorPdf", base);
    CreateDirectoryW(dir, NULL);
    swprintf(dir, MAX_PATH, L"%s\\LectorPdf\\idx", base);
    CreateDirectoryW(dir, NULL);
    uint64_t h = fnv1a_path(pdf_path, file_size);
    swprintf(out, cap, L"%s\\%016llx.nidx", dir, (unsigned long long)h);
}

bool niro_index_builder_init(NiroTrigramIndex *idx, int32_t page_count, uint64_t file_size) {
    if (!idx || page_count <= 0) return false;
    memset(idx, 0, sizeof(*idx));
    idx->bloom = (uint8_t *)calloc((size_t)page_count, NIRO_BLOOM_BYTES);
    if (!idx->bloom) return false;
    idx->page_count = page_count;
    idx->file_size = file_size;
    return true;
}

void niro_index_builder_add_page_norm(NiroTrigramIndex *idx, int32_t page_index, const uint32_t *norm_cps, size_t len) {
    if (!idx || !idx->bloom || page_index < 0 || page_index >= idx->page_count || !norm_cps || len < 3) return;
    uint8_t *slot = idx->bloom + (size_t)page_index * NIRO_BLOOM_BYTES;
    for (size_t i = 0; i + 2 < len; i++) {
        bloom_set_trigram(slot, norm_cps[i], norm_cps[i + 1], norm_cps[i + 2]);
    }
}

bool niro_index_builder_save(const NiroTrigramIndex *idx, const wchar_t *pdf_path) {
    if (!idx || !idx->bloom || !pdf_path || !pdf_path[0]) return false;
    wchar_t path[MAX_PATH * 2], tmp_path[MAX_PATH * 2];
    niro_index_path_for_doc(pdf_path, idx->file_size, path, MAX_PATH * 2);
    if (!path[0]) return false;
    swprintf(tmp_path, MAX_PATH * 2, L"%s.tmp", path);

    HANDLE h = CreateFileW(tmp_path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return false;

    NiroIdxHeader hdr = { NIRO_IDX_MAGIC, NIRO_IDX_VERSION, idx->page_count, idx->file_size };
    DWORD wr = 0;
    BOOL ok = WriteFile(h, &hdr, sizeof(hdr), &wr, NULL) && wr == sizeof(hdr);
    if (ok) {
        size_t bytes = (size_t)idx->page_count * NIRO_BLOOM_BYTES;
        ok = WriteFile(h, idx->bloom, (DWORD)bytes, &wr, NULL) && wr == (DWORD)bytes;
    }
    if (ok) FlushFileBuffers(h);
    CloseHandle(h);
    if (!ok) { DeleteFileW(tmp_path); return false; }
    if (!MoveFileExW(tmp_path, path, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        DeleteFileW(tmp_path);
        return false;
    }
    return true;
}

void niro_index_builder_free(NiroTrigramIndex *idx) {
    if (!idx) return;
    free(idx->bloom);
    idx->bloom = NULL;
    idx->page_count = 0;
}

bool niro_index_open_view(const wchar_t *pdf_path, uint64_t file_size, int32_t expected_pages, NiroIndexView *out) {
    if (!out) return false;
    memset(out, 0, sizeof(*out));
    out->h_file = INVALID_HANDLE_VALUE;
    if (!pdf_path || !pdf_path[0] || expected_pages <= 0) return false;

    wchar_t path[MAX_PATH * 2];
    niro_index_path_for_doc(pdf_path, file_size, path, MAX_PATH * 2);
    if (!path[0]) return false;

    HANDLE h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return false;

    size_t expected_sz = sizeof(NiroIdxHeader) + (size_t)expected_pages * NIRO_BLOOM_BYTES;
    LARGE_INTEGER fsz = {0};
    if (!GetFileSizeEx(h, &fsz) || (size_t)fsz.QuadPart != expected_sz) {
        CloseHandle(h);
        return false;
    }

    HANDLE hm = CreateFileMappingW(h, NULL, PAGE_READONLY, 0, 0, NULL);
    if (!hm) { CloseHandle(h); return false; }

    const uint8_t *base = (const uint8_t *)MapViewOfFile(hm, FILE_MAP_READ, 0, 0, 0);
    if (!base) { CloseHandle(hm); CloseHandle(h); return false; }

    const NiroIdxHeader *hdr = (const NiroIdxHeader *)base;
    if (hdr->magic != NIRO_IDX_MAGIC || hdr->version != NIRO_IDX_VERSION ||
        hdr->page_count != expected_pages || hdr->file_size != file_size) {
        UnmapViewOfFile(base);
        CloseHandle(hm);
        CloseHandle(h);
        return false;
    }

    out->h_file = h;
    out->h_map = hm;
    out->base = base;
    out->page_count = expected_pages;
    return true;
}

void niro_index_close_view(NiroIndexView *v) {
    if (!v) return;
    if (v->base) UnmapViewOfFile(v->base);
    if (v->h_map) CloseHandle(v->h_map);
    if (v->h_file && v->h_file != INVALID_HANDLE_VALUE) CloseHandle(v->h_file);
    memset(v, 0, sizeof(*v));
    v->h_file = INVALID_HANDLE_VALUE;
}

bool niro_index_page_may_match(const NiroIndexView *v, int32_t page_index, const uint32_t *qnorm, size_t qlen) {
    if (!v || !v->base || page_index < 0 || page_index >= v->page_count || !qnorm || qlen < 3)
        return true; /* conservative: do not skip */
    const uint8_t *slot = v->base + sizeof(NiroIdxHeader) + (size_t)page_index * NIRO_BLOOM_BYTES;
    for (size_t i = 0; i + 2 < qlen; i++) {
        if (!bloom_test_trigram(slot, qnorm[i], qnorm[i + 1], qnorm[i + 2]))
            return false;
    }
    return true;
}
