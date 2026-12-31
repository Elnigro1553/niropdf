#include "storage_internal.h"

/* --- Appendices (dictionary JSON preserving other documents) --- */

typedef struct AppDocBucket {
    wchar_t file_path[MAX_PATH * 2];
    AppendixEntry entries[NIRO_MAX_APPENDICES];
    int32_t count;
} AppDocBucket;

static int32_t load_all_appendix_buckets(AppDocBucket *buckets, int32_t max_buckets) {
    wchar_t dir[MAX_PATH], path[MAX_PATH];
    if (!st_get_store_dir(dir, MAX_PATH)) return 0;
    swprintf(path, MAX_PATH, L"%s\\appendices.json", dir);

    size_t len = 0;
    char *json = st_read_file_utf8(path, &len);
    if (!json) return 0;

    int32_t bcount = 0;
    const char *p = st_skip_ws(json);
    if (*p != '{') { free(json); return 0; }
    p++;

    while (*p && bcount < max_buckets) {
        p = st_skip_ws(p);
        if (*p == '}') break;
        if (*p == ',') { p++; continue; }
        if (*p != '"') break;

        char key_u8[MAX_PATH * 3];
        if (!st_json_parse_string(p, key_u8, sizeof(key_u8))) break;
        /* Advance past closing quote */
        p++;
        while (*p && *p != '"') { if (*p == '\\' && *(p + 1)) p += 2; else p++; }
        if (*p == '"') p++;
        p = st_skip_ws(p);
        if (*p != ':') break;
        p = st_skip_ws(p + 1);
        if (*p != '[') break;
        const char *arr_end = st_json_find_matching(p, json + len, '[', ']');
        if (!arr_end) break;

        AppDocBucket *b = &buckets[bcount];
        memset(b, 0, sizeof(*b));
        wchar_t *kw = niro_utf8_to_wide(key_u8);
        if (kw) { wcsncpy_s(b->file_path, MAX_PATH * 2, kw, _TRUNCATE); free(kw); }

        const char *ap = p + 1;
        while (ap < arr_end && b->count < NIRO_MAX_APPENDICES) {
            const char *os = st_json_find_char_outside_strings(ap, arr_end, '{');
            if (!os || os >= arr_end) break;
            const char *oe = st_json_find_matching(os, arr_end, '{', '}');
            if (!oe || oe >= arr_end) break;

            AppendixEntry ae;
            memset(&ae, 0, sizeof(ae));
            const char *v = NULL;
            if (st_json_find_key_in_object(os, oe, "Name", &v)) {
                char nu8[384];
                if (st_json_parse_string(v, nu8, sizeof(nu8))) {
                    wchar_t *nw = niro_utf8_to_wide(nu8);
                    if (nw) { wcsncpy_s(ae.name, 128, nw, _TRUNCATE); free(nw); }
                }
            }
            if (st_json_find_key_in_object(os, oe, "StartPageIndex", &v)) {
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
    if (!st_get_store_dir(dir, MAX_PATH)) return;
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
        st_json_append_escaped(buf, cap, &pos, fp_u8);
        free(fp_u8);
        pos += (size_t)snprintf(buf + pos, cap - pos, ": [\r\n");
        for (int32_t j = 0; j < buckets[i].count; j++) {
            char *nu8 = niro_wide_to_utf8(buckets[i].entries[j].name);
            pos += (size_t)snprintf(buf + pos, cap - pos, "    {\r\n      \"Name\": ");
            st_json_append_escaped(buf, cap, &pos, nu8 ? nu8 : "");
            free(nu8);
            pos += (size_t)snprintf(buf + pos, cap - pos, ",\r\n      \"StartPageIndex\": %d\r\n    }%s\r\n",
                                    (int)buckets[i].entries[j].start_page_index,
                                    (j + 1 < buckets[i].count) ? "," : "");
        }
        pos += (size_t)snprintf(buf + pos, cap - pos, "  ]%s\r\n", (i + 1 < nb) ? "," : "");
    }
    pos += (size_t)snprintf(buf + pos, cap - pos, "}\r\n");
    st_write_file_utf8(path, buf, pos);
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
    if (!st_get_store_dir(dir, MAX_PATH)) return 0;
    swprintf(path, MAX_PATH, L"%s\\notes.json", dir);

    size_t len = 0;
    char *json = st_read_file_utf8(path, &len);
    if (!json) return 0;

    int32_t bcount = 0;
    const char *p = st_skip_ws(json);
    if (*p != '{') { free(json); return 0; }
    p++;

    while (*p && bcount < max_buckets) {
        p = st_skip_ws(p);
        if (*p == '}') break;
        if (*p == ',') { p++; continue; }
        if (*p != '"') break;

        char key_u8[MAX_PATH * 3];
        if (!st_json_parse_string(p, key_u8, sizeof(key_u8))) break;
        p++;
        while (*p && *p != '"') { if (*p == '\\' && *(p + 1)) p += 2; else p++; }
        if (*p == '"') p++;
        p = st_skip_ws(p);
        if (*p != ':') break;
        p = st_skip_ws(p + 1);
        if (*p != '[') break;
        const char *arr_end = st_json_find_matching(p, json + len, '[', ']');
        if (!arr_end) break;

        NoteDocBucket *b = &buckets[bcount];
        memset(b, 0, sizeof(*b));
        b->entries = (StudyNote *)calloc(NIRO_MAX_NOTES, sizeof(StudyNote));
        if (!b->entries) break;
        wchar_t *kw = niro_utf8_to_wide(key_u8);
        if (kw) { wcsncpy_s(b->file_path, MAX_PATH * 2, kw, _TRUNCATE); free(kw); }

        const char *ap = p + 1;
        while (ap < arr_end && b->count < NIRO_MAX_NOTES) {
            const char *os = st_json_find_char_outside_strings(ap, arr_end, '{');
            if (!os || os >= arr_end) break;
            const char *oe = st_json_find_matching(os, arr_end, '{', '}');
            if (!oe || oe >= arr_end) break;

            StudyNote sn;
            memset(&sn, 0, sizeof(sn));
            const char *v = NULL;
            if (st_json_find_key_in_object(os, oe, "PageIndex", &v)) sn.page_index = (int32_t)atoi(v);
            if (st_json_find_key_in_object(os, oe, "X0", &v)) sn.x0 = (float)atof(v);
            if (st_json_find_key_in_object(os, oe, "Y0", &v)) sn.y0 = (float)atof(v);
            if (st_json_find_key_in_object(os, oe, "X1", &v)) sn.x1 = (float)atof(v);
            if (st_json_find_key_in_object(os, oe, "Y1", &v)) sn.y1 = (float)atof(v);
            if (st_json_find_key_in_object(os, oe, "ColorId", &v)) sn.color_id = (uint8_t)(atoi(v) & 3);
            if (st_json_find_key_in_object(os, oe, "Text", &v)) {
                char tu8[768];
                if (st_json_parse_string(v, tu8, sizeof(tu8))) {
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
    if (!st_get_store_dir(dir, MAX_PATH)) return;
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
        st_json_append_escaped(buf, cap, &pos, fp_u8);
        free(fp_u8);
        pos += (size_t)snprintf(buf + pos, cap - pos, ": [\r\n");
        for (int32_t j = 0; j < buckets[i].count; j++) {
            const StudyNote *sn = &buckets[i].entries[j];
            char *tu8 = niro_wide_to_utf8(sn->text);
            pos += (size_t)snprintf(buf + pos, cap - pos,
                "    {\"PageIndex\":%d,\"X0\":%.2f,\"Y0\":%.2f,\"X1\":%.2f,\"Y1\":%.2f,\"ColorId\":%u,\"Text\":",
                (int)sn->page_index, (double)sn->x0, (double)sn->y0, (double)sn->x1, (double)sn->y1, (unsigned)sn->color_id);
            st_json_append_escaped(buf, cap, &pos, tu8 ? tu8 : "");
            free(tu8);
            pos += (size_t)snprintf(buf + pos, cap - pos, "}%s\r\n", (j + 1 < buckets[i].count) ? "," : "");
        }
        pos += (size_t)snprintf(buf + pos, cap - pos, "  ]%s\r\n", (i + 1 < nb) ? "," : "");
    }
    pos += (size_t)snprintf(buf + pos, cap - pos, "}\r\n");
    st_write_file_utf8(path, buf, pos);
    free(buf);
    free_note_buckets(buckets, nb);
}

bool storage_export_notes_json_file(const wchar_t *out_path, const StudyNote *notes, int32_t count) {
    if (!out_path || !*out_path || !notes || count <= 0) return false;
    size_t cap = (size_t)count * 1024 + 64;
    char *buf = (char *)malloc(cap);
    if (!buf) return false;
    size_t pos = 0;
    pos += (size_t)snprintf(buf + pos, cap - pos, "[\r\n");
    for (int32_t i = 0; i < count; i++) {
        const StudyNote *sn = &notes[i];
        char *tu8 = niro_wide_to_utf8(sn->text);
        pos += (size_t)snprintf(buf + pos, cap - pos,
            "  {\"page\":%d,\"x0\":%.2f,\"y0\":%.2f,\"x1\":%.2f,\"y1\":%.2f,\"color\":%u,\"text\":",
            (int)sn->page_index, (double)sn->x0, (double)sn->y0, (double)sn->x1, (double)sn->y1, (unsigned)(sn->color_id & 3));
        st_json_append_escaped(buf, cap, &pos, tu8 ? tu8 : "");
        free(tu8);
        pos += (size_t)snprintf(buf + pos, cap - pos, "}%s\r\n", (i + 1 < count) ? "," : "");
    }
    pos += (size_t)snprintf(buf + pos, cap - pos, "]\r\n");
    bool ok = st_write_file_utf8(out_path, buf, pos);
    free(buf);
    return ok;
}

int32_t storage_import_notes_json_file(const wchar_t *in_path, StudyNote *out_notes, int32_t max_notes, int32_t page_count) {
    if (!in_path || !*in_path || !out_notes || max_notes <= 0 || page_count <= 0) return 0;
    size_t len = 0;
    char *json = st_read_file_utf8(in_path, &len);
    if (!json || len == 0 || len > (2u * 1024u * 1024u)) { free(json); return 0; }
    const char *end = json + len;
    const char *p = st_skip_ws(json);
    if (*p != '[') { free(json); return 0; }
    const char *arr_end = st_json_find_matching(p, end, '[', ']');
    if (!arr_end) { free(json); return 0; }
    int32_t got = 0;
    const char *ap = p + 1;
    while (ap < arr_end && got < max_notes) {
        const char *os = st_json_find_char_outside_strings(ap, arr_end, '{');
        if (!os || os >= arr_end) break;
        const char *oe = st_json_find_matching(os, arr_end, '{', '}');
        if (!oe || oe >= arr_end) break;
        StudyNote sn; memset(&sn, 0, sizeof(sn));
        const char *v = NULL;
        if (st_json_find_key_in_object(os, oe, "page", &v) || st_json_find_key_in_object(os, oe, "PageIndex", &v))
            sn.page_index = (int32_t)atoi(v);
        if (st_json_find_key_in_object(os, oe, "x0", &v) || st_json_find_key_in_object(os, oe, "X0", &v))
            sn.x0 = (float)atof(v);
        if (st_json_find_key_in_object(os, oe, "y0", &v) || st_json_find_key_in_object(os, oe, "Y0", &v))
            sn.y0 = (float)atof(v);
        if (st_json_find_key_in_object(os, oe, "x1", &v) || st_json_find_key_in_object(os, oe, "X1", &v))
            sn.x1 = (float)atof(v);
        if (st_json_find_key_in_object(os, oe, "y1", &v) || st_json_find_key_in_object(os, oe, "Y1", &v))
            sn.y1 = (float)atof(v);
        if (st_json_find_key_in_object(os, oe, "color", &v) || st_json_find_key_in_object(os, oe, "ColorId", &v))
            sn.color_id = (uint8_t)(atoi(v) & 3);
        if (st_json_find_key_in_object(os, oe, "text", &v) || st_json_find_key_in_object(os, oe, "Text", &v)) {
            char tu8[768] = {0};
            if (st_json_parse_string(v, tu8, sizeof(tu8))) {
                wchar_t *tw = niro_utf8_to_wide(tu8);
                if (tw) { wcsncpy_s(sn.text, 256, tw, _TRUNCATE); free(tw); }
            }
        }
        if (sn.page_index >= 0 && sn.page_index < page_count && sn.x1 > sn.x0 && sn.y1 > sn.y0) {
            out_notes[got++] = sn;
        }
        ap = oe + 1;
    }
    free(json);
    return got;
}

