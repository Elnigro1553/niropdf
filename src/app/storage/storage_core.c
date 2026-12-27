#include "storage_internal.h"

/* --- Settings --- */

void storage_load_settings(AppSettings *out) {
    out->theme = THEME_LIGHT;
    out->view_mode = VIEW_SINGLE_PAGE;
    out->language = LANG_AUTO;
    out->auto_crop = false;
    out->smart_dark_mode = true;
    out->auto_check_updates = true;

    wchar_t dir[MAX_PATH], path[MAX_PATH];
    if (!st_get_store_dir(dir, MAX_PATH)) return;
    swprintf(path, MAX_PATH, L"%s\\settings.json", dir);

    size_t len = 0;
    char *json = st_read_file_utf8(path, &len);
    if (!json) return;

    const char *v = NULL;
    if (st_json_find_key_in_object(json, json + len, "Theme", &v)) {
        if (strncmp(v, "\"Sepia\"", 7) == 0 || *v == '1') out->theme = THEME_SEPIA;
        else if (strncmp(v, "\"Dark\"", 6) == 0 || *v == '2') out->theme = THEME_DARK;
        else out->theme = THEME_LIGHT;
    }
    if (st_json_find_key_in_object(json, json + len, "ViewMode", &v)) {
        if (*v == '2' || strncmp(v, "\"TwoPage\"", 9) == 0 || strncmp(v, "\"Book\"", 6) == 0) out->view_mode = VIEW_TWO_PAGE;
        else if (*v == '1' || strncmp(v, "\"Continuous\"", 12) == 0) out->view_mode = VIEW_CONTINUOUS;
        else out->view_mode = VIEW_SINGLE_PAGE;
    }
    if (st_json_find_key_in_object(json, json + len, "Language", &v)) {
        int lv = atoi(v);
        if (lv == LANG_ES || strncmp(v, "\"es\"", 4) == 0) out->language = LANG_ES;
        else if (lv == LANG_EN || strncmp(v, "\"en\"", 4) == 0) out->language = LANG_EN;
        else out->language = LANG_AUTO;
    }
    if (st_json_find_key_in_object(json, json + len, "AutoCrop", &v)) {
        out->auto_crop = (*v == '1' || strncmp(v, "true", 4) == 0);
    }
    if (st_json_find_key_in_object(json, json + len, "SmartDarkMode", &v)) {
        out->smart_dark_mode = !(*v == '0' || strncmp(v, "false", 5) == 0);
    }
    if (st_json_find_key_in_object(json, json + len, "AutoCheckUpdates", &v)) {
        out->auto_check_updates = !(*v == '0' || strncmp(v, "false", 5) == 0);
    }
    free(json);
}

void storage_save_settings(const AppSettings *settings) {
    if (!settings) return;
    wchar_t dir[MAX_PATH], path[MAX_PATH];
    if (!st_get_store_dir(dir, MAX_PATH)) return;
    swprintf(path, MAX_PATH, L"%s\\settings.json", dir);

    char buf[384];
    int n = snprintf(buf, sizeof(buf),
        "{\r\n  \"Theme\": %d,\r\n  \"ViewMode\": %d,\r\n  \"Language\": %d,\r\n  \"AutoCrop\": %s,\r\n  \"SmartDarkMode\": %s,\r\n  \"AutoCheckUpdates\": %s\r\n}\r\n",
        (int)settings->theme, (int)settings->view_mode, (int)settings->language,
        settings->auto_crop ? "true" : "false",
        settings->smart_dark_mode ? "true" : "false",
        settings->auto_check_updates ? "true" : "false");
    if (n > 0) st_write_file_utf8(path, buf, (size_t)n);
}

/* --- History --- */

int32_t storage_load_history(HistoryEntry *out_entries, int32_t max_entries) {
    if (!out_entries || max_entries <= 0) return 0;

    wchar_t dir[MAX_PATH], path[MAX_PATH];
    if (!st_get_store_dir(dir, MAX_PATH)) return 0;
    swprintf(path, MAX_PATH, L"%s\\history.json", dir);

    size_t len = 0;
    char *json = st_read_file_utf8(path, &len);
    if (!json) return 0;

    int32_t count = 0;
    const char *p = json;
    const char *end = json + len;
    while (p < end && count < max_entries) {
        const char *os = st_json_find_char_outside_strings(p, end, '{');
        if (!os || os >= end) break;
        const char *oe = st_json_find_matching(os, end, '{', '}');
        if (!oe) break;

        HistoryEntry e;
        memset(&e, 0, sizeof(e));
        e.zoom = 1.0;
        e.zoom_mode = ZOOM_FIT_WIDTH;

        const char *v = NULL;
        if (st_json_find_key_in_object(os, oe, "FilePath", &v)) {
            char fp_u8[MAX_PATH * 3];
            if (st_json_parse_string(v, fp_u8, sizeof(fp_u8))) {
                wchar_t *fp_w = niro_utf8_to_wide(fp_u8);
                if (fp_w) {
                    wcsncpy_s(e.file_path, MAX_PATH * 2, fp_w, _TRUNCATE);
                    free(fp_w);
                }
            }
        }
        if (e.file_path[0]) {
            if (st_json_find_key_in_object(os, oe, "LastPageIndex", &v)) e.last_page_index = (int32_t)atoi(v);
            if (st_json_find_key_in_object(os, oe, "PageCount", &v))     e.page_count = (int32_t)atoi(v);
            if (st_json_find_key_in_object(os, oe, "Zoom", &v))          e.zoom = atof(v);
            if (st_json_find_key_in_object(os, oe, "RotationSteps", &v)) e.rotation_steps = ((atoi(v) % 4) + 4) % 4;
            if (st_json_find_key_in_object(os, oe, "ZoomMode", &v)) {
                if (strncmp(v, "\"FitPage\"", 9) == 0 || *v == '1') e.zoom_mode = ZOOM_FIT_PAGE;
                else if (strncmp(v, "\"Manual\"", 8) == 0 || *v == '2') e.zoom_mode = ZOOM_MANUAL;
                else e.zoom_mode = ZOOM_FIT_WIDTH;
            }
            if (st_json_find_key_in_object(os, oe, "LastOpenedUtc", &v)) {
                st_json_parse_string(v, e.last_opened_utc, sizeof(e.last_opened_utc));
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
    if (!st_get_store_dir(dir, MAX_PATH)) return;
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
        st_json_append_escaped(buf, cap, &pos, fp_u8);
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
    st_write_file_utf8(path, buf, pos);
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
    if (!st_get_store_dir(dir, MAX_PATH)) return 0;
    swprintf(path, MAX_PATH, L"%s\\sessions.json", dir);

    size_t len = 0;
    char *json = st_read_file_utf8(path, &len);
    if (!json) return 0;

    int32_t count = 0;
    const char *p = json;
    const char *end = json + len;
    while (p < end && count < max_entries) {
        const char *os = st_json_find_char_outside_strings(p, end, '{');
        if (!os || os >= end) break;
        const char *oe = st_json_find_matching(os, end, '{', '}');
        if (!oe) break;

        ReadingSessionPlan s;
        memset(&s, 0, sizeof(s));
        s.target_minutes = 30;
        const char *v = NULL;

        if (st_json_find_key_in_object(os, oe, "Id", &v)) st_json_parse_string(v, s.id, sizeof(s.id));
        if (st_json_find_key_in_object(os, oe, "Name", &v)) {
            char nu8[384];
            if (st_json_parse_string(v, nu8, sizeof(nu8))) {
                wchar_t *nw = niro_utf8_to_wide(nu8);
                if (nw) { wcsncpy_s(s.name, 128, nw, _TRUNCATE); free(nw); }
            }
        }
        if (st_json_find_key_in_object(os, oe, "FilePath", &v) && *v == '"') {
            char fp_u8[MAX_PATH * 3];
            if (st_json_parse_string(v, fp_u8, sizeof(fp_u8))) {
                wchar_t *fp_w = niro_utf8_to_wide(fp_u8);
                if (fp_w) { wcsncpy_s(s.file_path, MAX_PATH * 2, fp_w, _TRUNCATE); free(fp_w); }
            }
        }
        if (st_json_find_key_in_object(os, oe, "TargetMinutes", &v)) s.target_minutes = (int32_t)atoi(v);
        if (st_json_find_key_in_object(os, oe, "LastActiveDateKey", &v)) st_json_parse_string(v, s.last_active_date, sizeof(s.last_active_date));
        if (st_json_find_key_in_object(os, oe, "TodaySeconds", &v)) s.today_seconds = (int32_t)atoi(v);
        if (st_json_find_key_in_object(os, oe, "TotalSeconds", &v)) s.total_seconds = (int32_t)atoi(v);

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
    if (!st_get_store_dir(dir, MAX_PATH)) return;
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
        st_json_append_escaped(buf, cap, &pos, entries[i].id);
        pos += (size_t)snprintf(buf + pos, cap - pos, ",\r\n    \"Name\": ");
        st_json_append_escaped(buf, cap, &pos, nu8 ? nu8 : "");
        pos += (size_t)snprintf(buf + pos, cap - pos, ",\r\n    \"FilePath\": ");
        if (fp_u8) st_json_append_escaped(buf, cap, &pos, fp_u8);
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
    st_write_file_utf8(path, buf, pos);
    free(buf);
}

/* --- Open Tabs Session Persistence --- */

void storage_save_open_tabs(const OpenTabsSession *session) {
    if (!session) return;
    wchar_t dir[MAX_PATH], path[MAX_PATH];
    if (!st_get_store_dir(dir, MAX_PATH)) return;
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
        st_json_append_escaped(buf, cap, &pos, pu8);
        free(pu8);
        pos += (size_t)snprintf(buf + pos, cap - pos, "%s\r\n", (i + 1 < c) ? "," : "");
    }
    pos += (size_t)snprintf(buf + pos, cap - pos, "  ]\r\n}\r\n");
    st_write_file_utf8(path, buf, pos);
    free(buf);
}

bool storage_load_open_tabs(OpenTabsSession *out_session) {
    if (!out_session) return false;
    memset(out_session, 0, sizeof(*out_session));
    out_session->active_index = -1;

    wchar_t dir[MAX_PATH], path[MAX_PATH];
    if (!st_get_store_dir(dir, MAX_PATH)) return false;
    swprintf(path, MAX_PATH, L"%s\\open_tabs.json", dir);

    size_t len = 0;
    char *json = st_read_file_utf8(path, &len);
    if (!json) return false;

    const char *v = NULL;
    if (st_json_find_key_in_object(json, json + len, "ActiveIndex", &v)) {
        out_session->active_index = (int32_t)atoi(v);
    }
    if (st_json_find_key_in_object(json, json + len, "Tabs", &v) && *v == '[') {
        const char *p = v + 1;
        const char *end = st_json_find_matching(v, json + len, '[', ']');
        if (!end) end = json + len;
        while (p < end && out_session->count < NIRO_MAX_OPEN_TABS) {
            p = st_skip_ws(p);
            if (*p == ',') { p++; continue; }
            if (*p != '"') break;
            char pu8[MAX_PATH * 3];
            if (!st_json_parse_string(p, pu8, sizeof(pu8))) break;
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
