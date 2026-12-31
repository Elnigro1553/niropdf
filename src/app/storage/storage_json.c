#include "storage_internal.h"

bool st_get_store_dir(wchar_t *out_dir, size_t cap) {
    wchar_t base[MAX_PATH];
    DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", base, MAX_PATH);
    if (n == 0 || n >= MAX_PATH - 32) return false;
    swprintf(out_dir, cap, L"%s\\LectorPdf", base);
    CreateDirectoryW(out_dir, NULL);
    return true;
}

char *st_read_file_utf8(const wchar_t *path_w, size_t *out_len) {
    HANDLE h = CreateFileW(path_w, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return NULL;
    LARGE_INTEGER sz;
    if (!GetFileSizeEx(h, &sz) || sz.QuadPart <= 0 || sz.QuadPart > (2 * 1024 * 1024)) {
        CloseHandle(h);
        return NULL;
    }
    char *buf = (char *)malloc((size_t)sz.QuadPart + 1);
    if (!buf) { CloseHandle(h); return NULL; }
    DWORD got = 0;
    BOOL ok = ReadFile(h, buf, (DWORD)sz.QuadPart, &got, NULL);
    CloseHandle(h);
    if (!ok) { free(buf); return NULL; }
    buf[got] = '\0';
    if (out_len) *out_len = got;
    return buf;
}

bool st_write_file_utf8(const wchar_t *path_w, const char *data, size_t len) {
    wchar_t tmp_path[MAX_PATH * 2];
    if (swprintf(tmp_path, MAX_PATH * 2, L"%s.tmp", path_w) <= 0)
        return false;

    HANDLE h = CreateFileW(tmp_path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD wr = 0;
    BOOL ok = (len == 0) ? TRUE : WriteFile(h, data, (DWORD)len, &wr, NULL);
    if (ok) FlushFileBuffers(h);
    CloseHandle(h);
    if (!ok || wr != (DWORD)len) {
        DeleteFileW(tmp_path);
        return false;
    }
    if (!MoveFileExW(tmp_path, path_w, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        DeleteFileW(tmp_path);
        return false;
    }
    return true;
}

const char *st_skip_ws(const char *p) {
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
    return p;
}

static const char *json_skip_string(const char *p, const char *end) {
    if (p >= end || *p != '"') return p;
    p++;
    while (p < end) {
        if (*p == '\\' && (p + 1) < end) { p += 2; continue; }
        if (*p == '"') return p + 1;
        p++;
    }
    return end;
}

const char *st_json_find_char_outside_strings(const char *p, const char *end, char target) {
    while (p < end) {
        if (*p == '"') {
            p = json_skip_string(p, end);
            continue;
        }
        if (*p == target) return p;
        p++;
    }
    return NULL;
}

const char *st_json_find_matching(const char *open, const char *end, char open_ch, char close_ch) {
    if (!open || open >= end || *open != open_ch) return NULL;
    int depth = 1;
    const char *p = open + 1;
    while (p < end && depth > 0) {
        if (*p == '"') {
            p = json_skip_string(p, end);
            continue;
        }
        if (*p == open_ch) depth++;
        else if (*p == close_ch) {
            depth--;
            if (depth == 0) return p;
        }
        p++;
    }
    return NULL;
}

static const char *json_skip_value(const char *p, const char *end) {
    while (p < end && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) p++;
    if (p >= end) return end;
    if (*p == '"') return json_skip_string(p, end);
    if (*p == '{') {
        const char *cl = st_json_find_matching(p, end, '{', '}');
        return cl ? (cl + 1) : end;
    }
    if (*p == '[') {
        const char *cl = st_json_find_matching(p, end, '[', ']');
        return cl ? (cl + 1) : end;
    }
    while (p < end && *p != ',' && *p != '}' && *p != ']' &&
           *p != ' ' && *p != '\t' && *p != '\r' && *p != '\n') {
        p++;
    }
    return p;
}

/* Quote-aware, depth-1 JSON object key lookup (never matches inside string values or nested objects) */
bool st_json_find_key_in_object(const char *obj_start, const char *obj_end, const char *key, const char **out_val) {
    if (!obj_start || !obj_end || obj_start >= obj_end || !key) return false;
    const char *p = obj_start;
    while (p < obj_end && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) p++;
    if (p < obj_end && *p == '{') p++;

    size_t klen = strlen(key);
    while (p < obj_end) {
        while (p < obj_end && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n' || *p == ',')) p++;
        if (p >= obj_end || *p == '}') return false;
        if (*p != '"') return false;

        const char *ks = p + 1;
        const char *ke = json_skip_string(p, obj_end);
        if (ke <= ks || *(ke - 1) != '"') return false;
        size_t cur_len = (size_t)((ke - 1) - ks);
        bool match = (cur_len == klen && memcmp(ks, key, klen) == 0);

        p = ke;
        while (p < obj_end && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) p++;
        if (p >= obj_end || *p != ':') return false;
        p++;
        while (p < obj_end && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) p++;
        if (p >= obj_end) return false;

        if (match) {
            *out_val = p;
            return true;
        }
        p = json_skip_value(p, obj_end);
    }
    return false;
}

bool st_json_parse_string(const char *p, char *out, size_t cap) {
    if (*p != '"') return false;
    p++;
    size_t len = 0;
    while (*p && *p != '"') {
        char c = *p++;
        if (c == '\\' && *p) {
            char e = *p++;
            if (e == '"' || e == '\\' || e == '/') c = e;
            else if (e == 'n') c = '\n';
            else if (e == 'r') c = '\r';
            else if (e == 't') c = '\t';
            else if (e == 'u') {
                unsigned int code = 0;
                if (sscanf(p, "%4x", &code) == 1) {
                    p += 4;
                    if (code < 0x80) c = (char)code;
                    else if (code < 0x800 && len + 2 < cap) {
                        out[len++] = (char)(0xC0 | (code >> 6));
                        c = (char)(0x80 | (code & 0x3F));
                    } else if (len + 3 < cap) {
                        out[len++] = (char)(0xE0 | (code >> 12));
                        out[len++] = (char)(0x80 | ((code >> 6) & 0x3F));
                        c = (char)(0x80 | (code & 0x3F));
                    } else {
                        c = '?';
                    }
                }
            }
        }
        if (len + 1 < cap) out[len++] = c;
    }
    out[len] = '\0';
    return *p == '"';
}

void st_json_append_escaped(char *dst, size_t cap, size_t *pos, const char *s) {
    if (*pos + 1 < cap) dst[(*pos)++] = '"';
    for (; s && *s; s++) {
        unsigned char c = (unsigned char)*s;
        if (c == '\\' || c == '"') {
            if (*pos + 2 < cap) { dst[(*pos)++] = '\\'; dst[(*pos)++] = (char)c; }
        } else if (c == '\n') {
            if (*pos + 2 < cap) { dst[(*pos)++] = '\\'; dst[(*pos)++] = 'n'; }
        } else if (c == '\r') {
            if (*pos + 2 < cap) { dst[(*pos)++] = '\\'; dst[(*pos)++] = 'r'; }
        } else if (c == '\t') {
            if (*pos + 2 < cap) { dst[(*pos)++] = '\\'; dst[(*pos)++] = 't'; }
        } else if (c >= 0x20) {
            if (*pos + 1 < cap) dst[(*pos)++] = (char)c;
        }
    }
    if (*pos + 1 < cap) dst[(*pos)++] = '"';
    dst[*pos] = '\0';
}

