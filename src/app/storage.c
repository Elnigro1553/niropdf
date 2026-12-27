#include "storage.h"
#include "i18n.h"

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

static bool write_file_utf8(const wchar_t *path_w, const char *data, size_t len) {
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

static const char *skip_ws(const char *p) {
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

static const char *json_find_char_outside_strings(const char *p, const char *end, char target) {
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

static const char *json_find_matching(const char *open, const char *end, char open_ch, char close_ch) {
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
        const char *cl = json_find_matching(p, end, '{', '}');
        return cl ? (cl + 1) : end;
    }
    if (*p == '[') {
        const char *cl = json_find_matching(p, end, '[', ']');
        return cl ? (cl + 1) : end;
    }
    while (p < end && *p != ',' && *p != '}' && *p != ']' &&
           *p != ' ' && *p != '\t' && *p != '\r' && *p != '\n') {
        p++;
    }
    return p;
}

/* Quote-aware, depth-1 JSON object key lookup (never matches inside string values or nested objects) */
static bool json_find_key_in_object(const char *obj_start, const char *obj_end, const char *key, const char **out_val) {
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

static void json_append_escaped(char *dst, size_t cap, size_t *pos, const char *s) {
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

/* --- Settings --- */

void storage_load_settings(AppSettings *out) {
    out->theme = THEME_LIGHT;
    out->view_mode = VIEW_SINGLE_PAGE;
    out->language = LANG_AUTO;
    out->auto_crop = false;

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
        if (*v == '2' || strncmp(v, "\"TwoPage\"", 9) == 0 || strncmp(v, "\"Book\"", 6) == 0) out->view_mode = VIEW_TWO_PAGE;
        else if (*v == '1' || strncmp(v, "\"Continuous\"", 12) == 0) out->view_mode = VIEW_CONTINUOUS;
        else out->view_mode = VIEW_SINGLE_PAGE;
    }
    if (json_find_key_in_object(json, json + len, "Language", &v)) {
        int lv = atoi(v);
        if (lv == LANG_ES || strncmp(v, "\"es\"", 4) == 0) out->language = LANG_ES;
        else if (lv == LANG_EN || strncmp(v, "\"en\"", 4) == 0) out->language = LANG_EN;
        else out->language = LANG_AUTO;
    }
    if (json_find_key_in_object(json, json + len, "AutoCrop", &v)) {
        out->auto_crop = (*v == '1' || strncmp(v, "true", 4) == 0);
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
        "{\r\n  \"Theme\": %d,\r\n  \"ViewMode\": %d,\r\n  \"Language\": %d,\r\n  \"AutoCrop\": %s\r\n}\r\n",
        (int)settings->theme, (int)settings->view_mode, (int)settings->language,
        settings->auto_crop ? "true" : "false");
    if (n > 0) write_file_utf8(path, buf, (size_t)n);
}

/* --- History --- */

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
        const char *os = json_find_char_outside_strings(p, end, '{');
        if (!os || os >= end) break;
        const char *oe = json_find_matching(os, end, '{', '}');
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
            if (json_find_key_in_object(os, oe, "LastOpenedUtc", &v)) {
                json_parse_string(v, e.last_opened_utc, sizeof(e.last_opened_utc));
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

static void get_now_iso_utc(char out[32]) {
    SYSTEMTIME st;
    GetSystemTime(&st);
    snprintf(out, 32, "%04d-%02d-%02dT%02d:%02d:%02dZ",
             st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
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

    char now_iso[32];
    get_now_iso_utc(now_iso);

    for (int32_t i = 0; i < count; i++) {
        char *fp_u8 = niro_wide_to_utf8(entries[i].file_path);
        if (!fp_u8) continue;
        const char *ts = entries[i].last_opened_utc[0] ? entries[i].last_opened_utc : now_iso;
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
            ts,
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
    merged[out_n] = *entry;
    get_now_iso_utc(merged[out_n].last_opened_utc);
    out_n++;

    for (int32_t i = 0; i < n && out_n < NIRO_MAX_HISTORY; i++) {
        if (_wcsicmp(existing[i].file_path, entry->file_path) != 0) {
            merged[out_n++] = existing[i];
        }
    }
    save_history_array(merged, out_n);
}

void storage_remove_history(const wchar_t *file_path) {
    if (!file_path || !file_path[0]) return;
    HistoryEntry existing[NIRO_MAX_HISTORY];
    int32_t n = storage_load_history(existing, NIRO_MAX_HISTORY);
    HistoryEntry kept[NIRO_MAX_HISTORY];
    int32_t out_n = 0;
    for (int32_t i = 0; i < n; i++) {
        if (_wcsicmp(existing[i].file_path, file_path) != 0) {
            kept[out_n++] = existing[i];
        }
    }
    save_history_array(kept, out_n);
}

void storage_clear_history(void) {
    save_history_array(NULL, 0);
}

void storage_format_relative_utc(const char *iso_utc, wchar_t *out, size_t cap) {
    if (!out || cap == 0) return;
    out[0] = L'\0';
    if (!iso_utc || !iso_utc[0]) return;

    int y = 0, mo = 0, d = 0, h = 0, mi = 0, s = 0;
    if (sscanf(iso_utc, "%d-%d-%dT%d:%d:%d", &y, &mo, &d, &h, &mi, &s) < 5)
        return;

    SYSTEMTIME utc, loc, now;
    memset(&utc, 0, sizeof(utc));
    utc.wYear = (WORD)y;
    utc.wMonth = (WORD)mo;
    utc.wDay = (WORD)d;
    utc.wHour = (WORD)h;
    utc.wMinute = (WORD)mi;
    utc.wSecond = (WORD)s;

    if (!SystemTimeToTzSpecificLocalTime(NULL, &utc, &loc)) loc = utc;
    GetLocalTime(&now);

    /* Compare local calendar dates using midnight FILETIME */
    SYSTEMTIME lday = loc, nday = now;
    lday.wHour = lday.wMinute = lday.wSecond = lday.wMilliseconds = 0;
    nday.wHour = nday.wMinute = nday.wSecond = nday.wMilliseconds = 0;
    FILETIME ftl, ftn;
    if (SystemTimeToFileTime(&lday, &ftl) && SystemTimeToFileTime(&nday, &ftn)) {
        ULARGE_INTEGER ul, un;
        ul.LowPart = ftl.dwLowDateTime; ul.HighPart = ftl.dwHighDateTime;
        un.LowPart = ftn.dwLowDateTime; un.HighPart = ftn.dwHighDateTime;
        const ULONGLONG DAY_100NS = 864000000000ULL;
        if (un.QuadPart >= ul.QuadPart) {
            ULONGLONG diff_days = (un.QuadPart - ul.QuadPart) / DAY_100NS;
            if (diff_days == 0) {
                swprintf(out, cap, i18n_is_en() ? L"Today, %02d:%02d" : L"Hoy, %02d:%02d", (int)loc.wHour, (int)loc.wMinute);
                return;
            }
            if (diff_days == 1) {
                swprintf(out, cap, i18n_is_en() ? L"Yesterday, %02d:%02d" : L"Ayer, %02d:%02d", (int)loc.wHour, (int)loc.wMinute);
                return;
            }
        }
    }

    static const wchar_t *MONTHS_ES[12] = {
        L"ene", L"feb", L"mar", L"abr", L"may", L"jun",
        L"jul", L"ago", L"sep", L"oct", L"nov", L"dic"
    };
    static const wchar_t *MONTHS_EN[12] = {
        L"Jan", L"Feb", L"Mar", L"Apr", L"May", L"Jun",
        L"Jul", L"Aug", L"Sep", L"Oct", L"Nov", L"Dec"
    };
    const wchar_t *mstr = (loc.wMonth >= 1 && loc.wMonth <= 12)
        ? (i18n_is_en() ? MONTHS_EN[loc.wMonth - 1] : MONTHS_ES[loc.wMonth - 1])
        : L"";
    swprintf(out, cap, L"%d %s %04d", (int)loc.wDay, mstr, (int)loc.wYear);
}

/* --- Appendices (dictionary JSON preserving other documents) --- */

typedef struct AppDocBucket {
    wchar_t file_path[MAX_PATH * 2];
    AppendixEntry entries[NIRO_MAX_APPENDICES];
    int32_t count;
} AppDocBucket;

static int32_t load_all_appendix_buckets(AppDocBucket *buckets, int32_t max_buckets) {
    wchar_t dir[MAX_PATH], path[MAX_PATH];
    if (!get_store_dir(dir, MAX_PATH)) return 0;
    swprintf(path, MAX_PATH, L"%s\\appendices.json", dir);

    size_t len = 0;
    char *json = read_file_utf8(path, &len);
    if (!json) return 0;

    int32_t bcount = 0;
    const char *p = skip_ws(json);
    if (*p != '{') { free(json); return 0; }
    p++;

    while (*p && bcount < max_buckets) {
        p = skip_ws(p);
        if (*p == '}') break;
        if (*p == ',') { p++; continue; }
        if (*p != '"') break;

        char key_u8[MAX_PATH * 3];
        if (!json_parse_string(p, key_u8, sizeof(key_u8))) break;
        /* Advance past closing quote */
        p++;
        while (*p && *p != '"') { if (*p == '\\' && *(p + 1)) p += 2; else p++; }
        if (*p == '"') p++;
        p = skip_ws(p);
        if (*p != ':') break;
        p = skip_ws(p + 1);
        if (*p != '[') break;
        const char *arr_end = json_find_matching(p, json + len, '[', ']');
        if (!arr_end) break;

        AppDocBucket *b = &buckets[bcount];
        memset(b, 0, sizeof(*b));
        wchar_t *kw = niro_utf8_to_wide(key_u8);
        if (kw) { wcsncpy_s(b->file_path, MAX_PATH * 2, kw, _TRUNCATE); free(kw); }

        const char *ap = p + 1;
        while (ap < arr_end && b->count < NIRO_MAX_APPENDICES) {
            const char *os = json_find_char_outside_strings(ap, arr_end, '{');
            if (!os || os >= arr_end) break;
            const char *oe = json_find_matching(os, arr_end, '{', '}');
            if (!oe || oe >= arr_end) break;

            AppendixEntry ae;
            memset(&ae, 0, sizeof(ae));
            const char *v = NULL;
            if (json_find_key_in_object(os, oe, "Name", &v)) {
                char nu8[384];
                if (json_parse_string(v, nu8, sizeof(nu8))) {
                    wchar_t *nw = niro_utf8_to_wide(nu8);
                    if (nw) { wcsncpy_s(ae.name, 128, nw, _TRUNCATE); free(nw); }
                }
            }
            if (json_find_key_in_object(os, oe, "StartPageIndex", &v)) {
                ae.start_page_index = (int32_t)atoi(v);
            }
            if (ae.name[0]) b->entries[b->count++] = ae;
            ap = oe + 1;
        }
        if (b->file_path[0] && b->count > 0) bcount++;
        p = arr_end + 1;
    }

    free(json);
    return bcount;
}

int32_t storage_load_appendices(const wchar_t *file_path, AppendixEntry *out_entries, int32_t max_entries) {
    if (!file_path || !out_entries || max_entries <= 0) return 0;
    AppDocBucket *buckets = (AppDocBucket *)calloc(32, sizeof(AppDocBucket));
    if (!buckets) return 0;
    int32_t nb = load_all_appendix_buckets(buckets, 32);
    int32_t found = 0;
    for (int32_t i = 0; i < nb; i++) {
        if (_wcsicmp(buckets[i].file_path, file_path) == 0) {
            found = buckets[i].count;
            if (found > max_entries) found = max_entries;
            memcpy(out_entries, buckets[i].entries, (size_t)found * sizeof(AppendixEntry));
            break;
        }
    }
    free(buckets);
    return found;
}

void storage_save_appendices(const wchar_t *file_path, const AppendixEntry *entries, int32_t count) {
    if (!file_path) return;
    wchar_t dir[MAX_PATH], path[MAX_PATH];
    if (!get_store_dir(dir, MAX_PATH)) return;
    swprintf(path, MAX_PATH, L"%s\\appendices.json", dir);

    AppDocBucket *buckets = (AppDocBucket *)calloc(33, sizeof(AppDocBucket));
    if (!buckets) return;
    int32_t nb = load_all_appendix_buckets(buckets, 32);

    int32_t match = -1;
    for (int32_t i = 0; i < nb; i++) {
        if (_wcsicmp(buckets[i].file_path, file_path) == 0) { match = i; break; }
    }
    if (count <= 0) {
        if (match >= 0) {
            for (int32_t i = match; i + 1 < nb; i++) buckets[i] = buckets[i + 1];
            nb--;
        }
    } else {
        if (match < 0) match = nb++;
        wcsncpy_s(buckets[match].file_path, MAX_PATH * 2, file_path, _TRUNCATE);
        int32_t c = count > NIRO_MAX_APPENDICES ? NIRO_MAX_APPENDICES : count;
        memcpy(buckets[match].entries, entries, (size_t)c * sizeof(AppendixEntry));
        buckets[match].count = c;
    }

    size_t cap = (size_t)(nb + 1) * 4096 + 128;
    char *buf = (char *)malloc(cap);
    if (!buf) { free(buckets); return; }
    size_t pos = 0;
    pos += (size_t)snprintf(buf + pos, cap - pos, "{\r\n");

    for (int32_t i = 0; i < nb; i++) {
        char *fp_u8 = niro_wide_to_utf8(buckets[i].file_path);
        if (!fp_u8) continue;
        pos += (size_t)snprintf(buf + pos, cap - pos, "  ");
        json_append_escaped(buf, cap, &pos, fp_u8);
        free(fp_u8);
        pos += (size_t)snprintf(buf + pos, cap - pos, ": [\r\n");
        for (int32_t j = 0; j < buckets[i].count; j++) {
            char *nu8 = niro_wide_to_utf8(buckets[i].entries[j].name);
            pos += (size_t)snprintf(buf + pos, cap - pos, "    {\r\n      \"Name\": ");
            json_append_escaped(buf, cap, &pos, nu8 ? nu8 : "");
            free(nu8);
            pos += (size_t)snprintf(buf + pos, cap - pos, ",\r\n      \"StartPageIndex\": %d\r\n    }%s\r\n",
                                    (int)buckets[i].entries[j].start_page_index,
                                    (j + 1 < buckets[i].count) ? "," : "");
        }
        pos += (size_t)snprintf(buf + pos, cap - pos, "  ]%s\r\n", (i + 1 < nb) ? "," : "");
    }
    pos += (size_t)snprintf(buf + pos, cap - pos, "}\r\n");
    write_file_utf8(path, buf, pos);
    free(buf);
    free(buckets);
}

/* --- Study Highlights & Notes (notes.json, multi-document dictionary) --- */

typedef struct NoteDocBucket {
    wchar_t file_path[MAX_PATH * 2];
    StudyNote *entries;
    int32_t count;
} NoteDocBucket;

static void free_note_buckets(NoteDocBucket *buckets, int32_t nb) {
    if (!buckets) return;
    for (int32_t i = 0; i < nb; i++) free(buckets[i].entries);
    free(buckets);
}

static int32_t load_all_note_buckets(NoteDocBucket *buckets, int32_t max_buckets) {
    wchar_t dir[MAX_PATH], path[MAX_PATH];
    if (!get_store_dir(dir, MAX_PATH)) return 0;
    swprintf(path, MAX_PATH, L"%s\\notes.json", dir);

    size_t len = 0;
    char *json = read_file_utf8(path, &len);
    if (!json) return 0;

    int32_t bcount = 0;
    const char *p = skip_ws(json);
    if (*p != '{') { free(json); return 0; }
    p++;

    while (*p && bcount < max_buckets) {
        p = skip_ws(p);
        if (*p == '}') break;
        if (*p == ',') { p++; continue; }
        if (*p != '"') break;

        char key_u8[MAX_PATH * 3];
        if (!json_parse_string(p, key_u8, sizeof(key_u8))) break;
        p++;
        while (*p && *p != '"') { if (*p == '\\' && *(p + 1)) p += 2; else p++; }
        if (*p == '"') p++;
        p = skip_ws(p);
        if (*p != ':') break;
        p = skip_ws(p + 1);
        if (*p != '[') break;
        const char *arr_end = json_find_matching(p, json + len, '[', ']');
        if (!arr_end) break;

        NoteDocBucket *b = &buckets[bcount];
        memset(b, 0, sizeof(*b));
        b->entries = (StudyNote *)calloc(NIRO_MAX_NOTES, sizeof(StudyNote));
        if (!b->entries) break;
        wchar_t *kw = niro_utf8_to_wide(key_u8);
        if (kw) { wcsncpy_s(b->file_path, MAX_PATH * 2, kw, _TRUNCATE); free(kw); }

        const char *ap = p + 1;
        while (ap < arr_end && b->count < NIRO_MAX_NOTES) {
            const char *os = json_find_char_outside_strings(ap, arr_end, '{');
            if (!os || os >= arr_end) break;
            const char *oe = json_find_matching(os, arr_end, '{', '}');
            if (!oe || oe >= arr_end) break;

            StudyNote sn;
            memset(&sn, 0, sizeof(sn));
            const char *v = NULL;
            if (json_find_key_in_object(os, oe, "PageIndex", &v)) sn.page_index = (int32_t)atoi(v);
            if (json_find_key_in_object(os, oe, "X0", &v)) sn.x0 = (float)atof(v);
            if (json_find_key_in_object(os, oe, "Y0", &v)) sn.y0 = (float)atof(v);
            if (json_find_key_in_object(os, oe, "X1", &v)) sn.x1 = (float)atof(v);
            if (json_find_key_in_object(os, oe, "Y1", &v)) sn.y1 = (float)atof(v);
            if (json_find_key_in_object(os, oe, "ColorId", &v)) sn.color_id = (uint8_t)(atoi(v) & 3);
            if (json_find_key_in_object(os, oe, "Text", &v)) {
                char tu8[768];
                if (json_parse_string(v, tu8, sizeof(tu8))) {
                    wchar_t *tw = niro_utf8_to_wide(tu8);
                    if (tw) { wcsncpy_s(sn.text, 256, tw, _TRUNCATE); free(tw); }
                }
            }
            if (sn.x1 > sn.x0 && sn.y1 > sn.y0) b->entries[b->count++] = sn;
            ap = oe + 1;
        }
        if (b->file_path[0] && b->count > 0) bcount++;
        else { free(b->entries); b->entries = NULL; }
        p = arr_end + 1;
    }

    free(json);
    return bcount;
}

int32_t storage_load_notes(const wchar_t *file_path, StudyNote *out_notes, int32_t max_notes) {
    if (!file_path || !out_notes || max_notes <= 0) return 0;
    NoteDocBucket *buckets = (NoteDocBucket *)calloc(32, sizeof(NoteDocBucket));
    if (!buckets) return 0;
    int32_t nb = load_all_note_buckets(buckets, 32);
    int32_t found = 0;
    for (int32_t i = 0; i < nb; i++) {
        if (_wcsicmp(buckets[i].file_path, file_path) == 0) {
            found = buckets[i].count;
            if (found > max_notes) found = max_notes;
            memcpy(out_notes, buckets[i].entries, (size_t)found * sizeof(StudyNote));
            break;
        }
    }
    free_note_buckets(buckets, nb);
    return found;
}

void storage_save_notes(const wchar_t *file_path, const StudyNote *notes, int32_t count) {
    if (!file_path) return;
    wchar_t dir[MAX_PATH], path[MAX_PATH];
    if (!get_store_dir(dir, MAX_PATH)) return;
    swprintf(path, MAX_PATH, L"%s\\notes.json", dir);

    NoteDocBucket *buckets = (NoteDocBucket *)calloc(33, sizeof(NoteDocBucket));
    if (!buckets) return;
    int32_t nb = load_all_note_buckets(buckets, 32);

    int32_t match = -1;
    for (int32_t i = 0; i < nb; i++) {
        if (_wcsicmp(buckets[i].file_path, file_path) == 0) { match = i; break; }
    }
    if (count <= 0) {
        if (match >= 0) {
            free(buckets[match].entries);
            for (int32_t i = match; i + 1 < nb; i++) buckets[i] = buckets[i + 1];
            nb--;
            buckets[nb].entries = NULL;
        }
    } else {
        if (match < 0) {
            match = nb++;
            buckets[match].entries = (StudyNote *)calloc(NIRO_MAX_NOTES, sizeof(StudyNote));
        }
        if (buckets[match].entries) {
            wcsncpy_s(buckets[match].file_path, MAX_PATH * 2, file_path, _TRUNCATE);
            int32_t c = count > NIRO_MAX_NOTES ? NIRO_MAX_NOTES : count;
            memcpy(buckets[match].entries, notes, (size_t)c * sizeof(StudyNote));
            buckets[match].count = c;
        }
    }

    size_t cap = (size_t)(nb + 1) * 8192 + 256;
    for (int32_t i = 0; i < nb; i++) cap += (size_t)buckets[i].count * 1024;
    char *buf = (char *)malloc(cap);
    if (!buf) { free_note_buckets(buckets, nb); return; }
    size_t pos = 0;
    pos += (size_t)snprintf(buf + pos, cap - pos, "{\r\n");

    for (int32_t i = 0; i < nb; i++) {
        char *fp_u8 = niro_wide_to_utf8(buckets[i].file_path);
        if (!fp_u8) continue;
        pos += (size_t)snprintf(buf + pos, cap - pos, "  ");
        json_append_escaped(buf, cap, &pos, fp_u8);
        free(fp_u8);
        pos += (size_t)snprintf(buf + pos, cap - pos, ": [\r\n");
        for (int32_t j = 0; j < buckets[i].count; j++) {
            const StudyNote *sn = &buckets[i].entries[j];
            char *tu8 = niro_wide_to_utf8(sn->text);
            pos += (size_t)snprintf(buf + pos, cap - pos,
                "    {\"PageIndex\":%d,\"X0\":%.2f,\"Y0\":%.2f,\"X1\":%.2f,\"Y1\":%.2f,\"ColorId\":%u,\"Text\":",
                (int)sn->page_index, (double)sn->x0, (double)sn->y0, (double)sn->x1, (double)sn->y1, (unsigned)sn->color_id);
            json_append_escaped(buf, cap, &pos, tu8 ? tu8 : "");
            free(tu8);
            pos += (size_t)snprintf(buf + pos, cap - pos, "}%s\r\n", (j + 1 < buckets[i].count) ? "," : "");
        }
        pos += (size_t)snprintf(buf + pos, cap - pos, "  ]%s\r\n", (i + 1 < nb) ? "," : "");
    }
    pos += (size_t)snprintf(buf + pos, cap - pos, "}\r\n");
    write_file_utf8(path, buf, pos);
    free(buf);
    free_note_buckets(buckets, nb);
}

/* --- Reading Sessions --- */

void storage_today_key(char out[16]) {
    SYSTEMTIME st;
    GetLocalTime(&st);
    snprintf(out, 16, "%04d-%02d-%02d", st.wYear, st.wMonth, st.wDay);
}

void session_generate_id(char out[40]) {
    LARGE_INTEGER li;
    QueryPerformanceCounter(&li);
    snprintf(out, 40, "s%llx%lx", (unsigned long long)li.QuadPart, (unsigned long)GetTickCount());
}

int32_t session_effective_today_sec(const ReadingSessionPlan *s) {
    if (!s) return 0;
    char today[16];
    storage_today_key(today);
    return (strcmp(s->last_active_date, today) == 0) ? s->today_seconds : 0;
}

void session_add_second(ReadingSessionPlan *s) {
    if (!s) return;
    char today[16];
    storage_today_key(today);
    if (strcmp(s->last_active_date, today) != 0) {
        strncpy_s(s->last_active_date, sizeof(s->last_active_date), today, _TRUNCATE);
        s->today_seconds = 0;
    }
    s->today_seconds++;
    s->total_seconds++;
}

void session_format_duration(int32_t total_sec, wchar_t *out, size_t cap) {
    if (total_sec < 0) total_sec = 0;
    int32_t h = total_sec / 3600;
    int32_t m = (total_sec % 3600) / 60;
    int32_t s = total_sec % 60;
    if (h > 0) swprintf(out, cap, L"%d:%02d:%02d", h, m, s);
    else swprintf(out, cap, L"%02d:%02d", m, s);
}

void session_format_target(int32_t target_min, wchar_t *out, size_t cap) {
    if (target_min < 60) {
        swprintf(out, cap, L"%d min", target_min);
    } else {
        int32_t h = target_min / 60;
        int32_t m = target_min % 60;
        if (m == 0) swprintf(out, cap, L"%d h", h);
        else swprintf(out, cap, L"%d h %d min", h, m);
    }
}

int32_t storage_load_sessions(ReadingSessionPlan *out_entries, int32_t max_entries) {
    if (!out_entries || max_entries <= 0) return 0;
    wchar_t dir[MAX_PATH], path[MAX_PATH];
    if (!get_store_dir(dir, MAX_PATH)) return 0;
    swprintf(path, MAX_PATH, L"%s\\sessions.json", dir);

    size_t len = 0;
    char *json = read_file_utf8(path, &len);
    if (!json) return 0;

    int32_t count = 0;
    const char *p = json;
    const char *end = json + len;
    while (p < end && count < max_entries) {
        const char *os = json_find_char_outside_strings(p, end, '{');
        if (!os || os >= end) break;
        const char *oe = json_find_matching(os, end, '{', '}');
        if (!oe) break;

        ReadingSessionPlan s;
        memset(&s, 0, sizeof(s));
        s.target_minutes = 30;
        const char *v = NULL;

        if (json_find_key_in_object(os, oe, "Id", &v)) json_parse_string(v, s.id, sizeof(s.id));
        if (json_find_key_in_object(os, oe, "Name", &v)) {
            char nu8[384];
            if (json_parse_string(v, nu8, sizeof(nu8))) {
                wchar_t *nw = niro_utf8_to_wide(nu8);
                if (nw) { wcsncpy_s(s.name, 128, nw, _TRUNCATE); free(nw); }
            }
        }
        if (json_find_key_in_object(os, oe, "FilePath", &v) && *v == '"') {
            char fp_u8[MAX_PATH * 3];
            if (json_parse_string(v, fp_u8, sizeof(fp_u8))) {
                wchar_t *fp_w = niro_utf8_to_wide(fp_u8);
                if (fp_w) { wcsncpy_s(s.file_path, MAX_PATH * 2, fp_w, _TRUNCATE); free(fp_w); }
            }
        }
        if (json_find_key_in_object(os, oe, "TargetMinutes", &v)) s.target_minutes = (int32_t)atoi(v);
        if (json_find_key_in_object(os, oe, "LastActiveDateKey", &v)) json_parse_string(v, s.last_active_date, sizeof(s.last_active_date));
        if (json_find_key_in_object(os, oe, "TodaySeconds", &v)) s.today_seconds = (int32_t)atoi(v);
        if (json_find_key_in_object(os, oe, "TotalSeconds", &v)) s.total_seconds = (int32_t)atoi(v);

        if (s.target_minutes < 1) s.target_minutes = 1;
        if (s.target_minutes > 1440) s.target_minutes = 1440;
        if (!s.id[0]) session_generate_id(s.id);
        if (s.name[0]) out_entries[count++] = s;
        p = oe + 1;
    }
    free(json);
    return count;
}

void storage_save_sessions(const ReadingSessionPlan *entries, int32_t count) {
    wchar_t dir[MAX_PATH], path[MAX_PATH];
    if (!get_store_dir(dir, MAX_PATH)) return;
    swprintf(path, MAX_PATH, L"%s\\sessions.json", dir);

    size_t cap = (size_t)(count + 1) * 1024 + 64;
    char *buf = (char *)malloc(cap);
    if (!buf) return;
    size_t pos = 0;
    pos += (size_t)snprintf(buf + pos, cap - pos, "[\r\n");

    for (int32_t i = 0; i < count; i++) {
        char *nu8 = niro_wide_to_utf8(entries[i].name);
        char *fp_u8 = entries[i].file_path[0] ? niro_wide_to_utf8(entries[i].file_path) : NULL;
        pos += (size_t)snprintf(buf + pos, cap - pos, "  {\r\n    \"Id\": ");
        json_append_escaped(buf, cap, &pos, entries[i].id);
        pos += (size_t)snprintf(buf + pos, cap - pos, ",\r\n    \"Name\": ");
        json_append_escaped(buf, cap, &pos, nu8 ? nu8 : "");
        pos += (size_t)snprintf(buf + pos, cap - pos, ",\r\n    \"FilePath\": ");
        if (fp_u8) json_append_escaped(buf, cap, &pos, fp_u8);
        else pos += (size_t)snprintf(buf + pos, cap - pos, "null");
        pos += (size_t)snprintf(buf + pos, cap - pos,
            ",\r\n    \"TargetMinutes\": %d,\r\n"
            "    \"LastActiveDateKey\": \"%s\",\r\n"
            "    \"TodaySeconds\": %d,\r\n"
            "    \"TotalSeconds\": %d\r\n  }%s\r\n",
            (int)entries[i].target_minutes,
            entries[i].last_active_date,
            (int)entries[i].today_seconds,
            (int)entries[i].total_seconds,
            (i + 1 < count) ? "," : "");
        free(nu8);
        free(fp_u8);
    }
    pos += (size_t)snprintf(buf + pos, cap - pos, "]\r\n");
    write_file_utf8(path, buf, pos);
    free(buf);
}

/* --- Open Tabs Session Persistence --- */

void storage_save_open_tabs(const OpenTabsSession *session) {
    if (!session) return;
    wchar_t dir[MAX_PATH], path[MAX_PATH];
    if (!get_store_dir(dir, MAX_PATH)) return;
    swprintf(path, MAX_PATH, L"%s\\open_tabs.json", dir);

    int32_t c = session->count;
    if (c < 0) c = 0;
    if (c > NIRO_MAX_OPEN_TABS) c = NIRO_MAX_OPEN_TABS;

    size_t cap = (size_t)(c + 1) * 1024 + 128;
    char *buf = (char *)malloc(cap);
    if (!buf) return;
    size_t pos = 0;
    pos += (size_t)snprintf(buf + pos, cap - pos,
        "{\r\n  \"ActiveIndex\": %d,\r\n  \"Tabs\": [\r\n",
        (int)session->active_index);

    for (int32_t i = 0; i < c; i++) {
        char *pu8 = niro_wide_to_utf8(session->paths[i]);
        if (!pu8) continue;
        pos += (size_t)snprintf(buf + pos, cap - pos, "    ");
        json_append_escaped(buf, cap, &pos, pu8);
        free(pu8);
        pos += (size_t)snprintf(buf + pos, cap - pos, "%s\r\n", (i + 1 < c) ? "," : "");
    }
    pos += (size_t)snprintf(buf + pos, cap - pos, "  ]\r\n}\r\n");
    write_file_utf8(path, buf, pos);
    free(buf);
}

bool storage_load_open_tabs(OpenTabsSession *out_session) {
    if (!out_session) return false;
    memset(out_session, 0, sizeof(*out_session));
    out_session->active_index = -1;

    wchar_t dir[MAX_PATH], path[MAX_PATH];
    if (!get_store_dir(dir, MAX_PATH)) return false;
    swprintf(path, MAX_PATH, L"%s\\open_tabs.json", dir);

    size_t len = 0;
    char *json = read_file_utf8(path, &len);
    if (!json) return false;

    const char *v = NULL;
    if (json_find_key_in_object(json, json + len, "ActiveIndex", &v)) {
        out_session->active_index = (int32_t)atoi(v);
    }
    if (json_find_key_in_object(json, json + len, "Tabs", &v) && *v == '[') {
        const char *p = v + 1;
        const char *end = json_find_matching(v, json + len, '[', ']');
        if (!end) end = json + len;
        while (p < end && out_session->count < NIRO_MAX_OPEN_TABS) {
            p = skip_ws(p);
            if (*p == ',') { p++; continue; }
            if (*p != '"') break;
            char pu8[MAX_PATH * 3];
            if (!json_parse_string(p, pu8, sizeof(pu8))) break;
            p++;
            while (*p && *p != '"') { if (*p == '\\' && *(p + 1)) p += 2; else p++; }
            if (*p == '"') p++;
            wchar_t *pw = niro_utf8_to_wide(pu8);
            if (pw) {
                if (pw[0]) {
                    wcsncpy_s(out_session->paths[out_session->count], MAX_PATH * 2, pw, _TRUNCATE);
                    out_session->count++;
                }
                free(pw);
            }
        }
    }
    free(json);
    if (out_session->active_index >= out_session->count)
        out_session->active_index = out_session->count - 1;
    return out_session->count > 0;
}
