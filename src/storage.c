#include "storage.h"
#include <shlobj.h>

static bool get_store_dir(wchar_t *out_dir, size_t cap) {
    wchar_t base[MAX_PATH];
    DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", base, MAX_PATH);
    if (n == 0 || n >= MAX_PATH - 32) return false;
    swprintf(out_dir, cap, L"%s\\LectorPdf", base);
    CreateDirectoryW(out_dir, NULL);
    return true;
}

static char *read_file_utf8(const wchar_t *path_w, size_t *out_len) {
    HANDLE h = CreateFileW(path_w, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return NULL;
    LARGE_INTEGER sz;
    if (!GetFileSizeEx(h, &sz) || sz.QuadPart <= 0 || sz.QuadPart > (1024 * 1024)) {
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

static bool write_file_utf8(const wchar_t *path_w, const char *data, size_t len) {
    HANDLE h = CreateFileW(path_w, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD wr = 0;
    BOOL ok = WriteFile(h, data, (DWORD)len, &wr, NULL);
    CloseHandle(h);
    return ok && wr == (DWORD)len;
}

static const char *skip_ws(const char *p) {
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
    return p;
}

static bool json_find_key_in_object(const char *obj_start, const char *obj_end, const char *key, const char **out_val) {
    char pat[64];
    snprintf(pat, sizeof(pat), "\"%s\"", key);
    size_t klen = strlen(pat);
    const char *p = obj_start;
    while (p < obj_end) {
        const char *hit = strstr(p, pat);
        if (!hit || hit >= obj_end) return false;
        const char *after = skip_ws(hit + klen);
        if (after < obj_end && *after == ':') {
            *out_val = skip_ws(after + 1);
            return true;
        }
        p = hit + klen;
    }
    return false;
}

static bool json_parse_string(const char *p, char *out, size_t cap) {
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
                /* Skip \uXXXX conservatively into ASCII if <128 */
                unsigned int code = 0;
                if (sscanf(p, "%4x", &code) == 1) {
                    p += 4;
                    if (code < 0x80) c = (char)code;
                    else if (code < 0x800 && len + 2 < cap) {
                        out[len++] = (char)(0xC0 | (code >> 6));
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

static void json_append_escaped(char *dst, size_t cap, size_t *pos, const char *s) {
    if (*pos + 1 < cap) dst[(*pos)++] = '"';
    for (; *s; s++) {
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

void storage_load_settings(AppSettings *out) {
    out->theme = THEME_LIGHT;
    out->view_mode = VIEW_SINGLE_PAGE; /* Always default to single-page */

    wchar_t dir[MAX_PATH], path[MAX_PATH];
    if (!get_store_dir(dir, MAX_PATH)) return;
    swprintf(path, MAX_PATH, L"%s\\settings.json", dir);

    size_t len = 0;
    char *json = read_file_utf8(path, &len);
    if (!json) return;

    const char *v = NULL;
    if (json_find_key_in_object(json, json + len, "Theme", &v)) {
        if (strncmp(v, "\"Sepia\"", 7) == 0 || *v == '1') out->theme = THEME_SEPIA;
        else if (strncmp(v, "\"Dark\"", 6) == 0 || *v == '2') out->theme = THEME_DARK;
        else out->theme = THEME_LIGHT;
    }
    if (json_find_key_in_object(json, json + len, "ViewMode", &v)) {
        if (*v == '1' || strncmp(v, "\"Continuous\"", 12) == 0) out->view_mode = VIEW_CONTINUOUS;
        else out->view_mode = VIEW_SINGLE_PAGE;
    }
    free(json);
}

void storage_save_settings(const AppSettings *settings) {
    if (!settings) return;
    wchar_t dir[MAX_PATH], path[MAX_PATH];
    if (!get_store_dir(dir, MAX_PATH)) return;
    swprintf(path, MAX_PATH, L"%s\\settings.json", dir);

    char buf[256];
    int n = snprintf(buf, sizeof(buf),
        "{\r\n  \"Theme\": %d,\r\n  \"ViewMode\": %d\r\n}\r\n",
        (int)settings->theme, (int)settings->view_mode);
    if (n > 0) write_file_utf8(path, buf, (size_t)n);
}

int32_t storage_load_history(HistoryEntry *out_entries, int32_t max_entries) {
    if (!out_entries || max_entries <= 0) return 0;

    wchar_t dir[MAX_PATH], path[MAX_PATH];
    if (!get_store_dir(dir, MAX_PATH)) return 0;
    swprintf(path, MAX_PATH, L"%s\\history.json", dir);

    size_t len = 0;
    char *json = read_file_utf8(path, &len);
    if (!json) return 0;

    int32_t count = 0;
    const char *p = json;
    const char *end = json + len;
    while (p < end && count < max_entries) {
        const char *os = strchr(p, '{');
        if (!os) break;
        const char *oe = strchr(os + 1, '}');
        if (!oe) break;

        HistoryEntry e;
        memset(&e, 0, sizeof(e));
        e.zoom = 1.0;
        e.zoom_mode = ZOOM_FIT_WIDTH;

        const char *v = NULL;
        if (json_find_key_in_object(os, oe, "FilePath", &v)) {
            char fp_u8[MAX_PATH * 3];
            if (json_parse_string(v, fp_u8, sizeof(fp_u8))) {
                wchar_t *fp_w = niro_utf8_to_wide(fp_u8);
                if (fp_w) {
                    wcsncpy_s(e.file_path, MAX_PATH * 2, fp_w, _TRUNCATE);
                    free(fp_w);
                }
            }
        }
        if (e.file_path[0]) {
            if (json_find_key_in_object(os, oe, "LastPageIndex", &v)) e.last_page_index = (int32_t)atoi(v);
            if (json_find_key_in_object(os, oe, "PageCount", &v))     e.page_count = (int32_t)atoi(v);
            if (json_find_key_in_object(os, oe, "Zoom", &v))          e.zoom = atof(v);
            if (json_find_key_in_object(os, oe, "RotationSteps", &v)) e.rotation_steps = ((atoi(v) % 4) + 4) % 4;
            if (json_find_key_in_object(os, oe, "ZoomMode", &v)) {
                if (strncmp(v, "\"FitPage\"", 9) == 0 || *v == '1') e.zoom_mode = ZOOM_FIT_PAGE;
                else if (strncmp(v, "\"Manual\"", 8) == 0 || *v == '2') e.zoom_mode = ZOOM_MANUAL;
                else e.zoom_mode = ZOOM_FIT_WIDTH;
            }
            if (e.zoom < 0.25 || e.zoom > 6.0) e.zoom = 1.0;
            out_entries[count++] = e;
        }
        p = oe + 1;
    }
    free(json);
    return count;
}

bool storage_get_history_entry(const wchar_t *file_path, HistoryEntry *out_entry) {
    if (!file_path || !out_entry) return false;
    HistoryEntry list[NIRO_MAX_HISTORY];
    int32_t n = storage_load_history(list, NIRO_MAX_HISTORY);
    for (int32_t i = 0; i < n; i++) {
        if (_wcsicmp(list[i].file_path, file_path) == 0) {
            *out_entry = list[i];
            return true;
        }
    }
    return false;
}

static void save_history_array(const HistoryEntry *entries, int32_t count) {
    wchar_t dir[MAX_PATH], path[MAX_PATH];
    if (!get_store_dir(dir, MAX_PATH)) return;
    swprintf(path, MAX_PATH, L"%s\\history.json", dir);

    size_t cap = (size_t)(count + 1) * 1024 + 64;
    char *buf = (char *)malloc(cap);
    if (!buf) return;
    size_t pos = 0;
    pos += (size_t)snprintf(buf + pos, cap - pos, "[\r\n");

    SYSTEMTIME st;
    GetSystemTime(&st);
    char iso[48];
    snprintf(iso, sizeof(iso), "%04d-%02d-%02dT%02d:%02d:%02dZ",
             st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);

    for (int32_t i = 0; i < count; i++) {
        char *fp_u8 = niro_wide_to_utf8(entries[i].file_path);
        if (!fp_u8) continue;
        pos += (size_t)snprintf(buf + pos, cap - pos, "  {\r\n    \"FilePath\": ");
        json_append_escaped(buf, cap, &pos, fp_u8);
        free(fp_u8);
        pos += (size_t)snprintf(buf + pos, cap - pos,
            ",\r\n    \"LastPageIndex\": %d,\r\n"
            "    \"PageCount\": %d,\r\n"
            "    \"ZoomMode\": %d,\r\n"
            "    \"Zoom\": %.4f,\r\n"
            "    \"RotationSteps\": %d,\r\n"
            "    \"LastOpenedUtc\": \"%s\"\r\n  }%s\r\n",
            (int)entries[i].last_page_index,
            (int)entries[i].page_count,
            (int)entries[i].zoom_mode,
            entries[i].zoom,
            (int)entries[i].rotation_steps,
            iso,
            (i + 1 < count) ? "," : "");
    }
    pos += (size_t)snprintf(buf + pos, cap - pos, "]\r\n");
    write_file_utf8(path, buf, pos);
    free(buf);
}

void storage_upsert_history(const HistoryEntry *entry) {
    if (!entry || !entry->file_path[0]) return;
    HistoryEntry existing[NIRO_MAX_HISTORY];
    int32_t n = storage_load_history(existing, NIRO_MAX_HISTORY);

    HistoryEntry merged[NIRO_MAX_HISTORY];
    int32_t out_n = 0;
    merged[out_n++] = *entry;

    for (int32_t i = 0; i < n && out_n < NIRO_MAX_HISTORY; i++) {
        if (_wcsicmp(existing[i].file_path, entry->file_path) != 0) {
            merged[out_n++] = existing[i];
        }
    }
    save_history_array(merged, out_n);
}

void storage_clear_history(void) {
    save_history_array(NULL, 0);
}
