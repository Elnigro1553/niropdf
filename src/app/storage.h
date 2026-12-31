#ifndef NIRO_STORAGE_H
#define NIRO_STORAGE_H

#include "common.h"

#define NIRO_MAX_HISTORY    20
#define NIRO_MAX_APPENDICES 64
#define NIRO_MAX_NOTES      256
#define NIRO_MAX_SESSIONS   32
#define NIRO_MAX_OPEN_TABS  16

typedef struct OpenTabsSession {
    wchar_t paths[NIRO_MAX_OPEN_TABS][MAX_PATH * 2];
    int32_t count;
    int32_t active_index;
} OpenTabsSession;

typedef struct AppSettings {
    ReadingTheme theme;
    ViewMode view_mode;      /* Default: VIEW_SINGLE_PAGE (0) */
    AppLanguage language;    /* Default: LANG_AUTO (0) */
    bool auto_crop;          /* Default: false */
    bool smart_dark_mode;    /* Default: true (preserve color photos in Dark Mode) */
    bool auto_check_updates; /* Default: true (silent startup check) */
} AppSettings;

typedef struct HistoryEntry {
    wchar_t file_path[MAX_PATH * 2];
    int32_t last_page_index;
    int32_t page_count;
    ZoomMode zoom_mode;
    double zoom;
    int32_t rotation_steps;
    char last_opened_utc[32];
} HistoryEntry;

typedef struct AppendixEntry {
    wchar_t name[128];
    int32_t start_page_index;
} AppendixEntry;

typedef struct StudyNote {
    int32_t page_index;
    float x0, y0, x1, y1;
    uint8_t color_id; /* 0=yellow, 1=green, 2=blue, 3=pink */
    wchar_t text[256];
} StudyNote;

typedef struct ReadingSessionPlan {
    char id[40];
    wchar_t name[128];
    wchar_t file_path[MAX_PATH * 2];
    int32_t target_minutes;
    char last_active_date[16]; /* yyyy-MM-dd */
    int32_t today_seconds;
    int32_t total_seconds;
} ReadingSessionPlan;

void storage_load_settings(AppSettings *out);
void storage_save_settings(const AppSettings *settings);

int32_t storage_load_history(HistoryEntry *out_entries, int32_t max_entries);
bool storage_get_history_entry(const wchar_t *file_path, HistoryEntry *out_entry);
void storage_upsert_history(const HistoryEntry *entry);
void storage_remove_history(const wchar_t *file_path);
void storage_clear_history(void);
void storage_format_relative_utc(const char *iso_utc, wchar_t *out, size_t cap);

int32_t storage_load_appendices(const wchar_t *file_path, AppendixEntry *out_entries, int32_t max_entries);
void storage_save_appendices(const wchar_t *file_path, const AppendixEntry *entries, int32_t count);

int32_t storage_load_notes(const wchar_t *file_path, StudyNote *out_notes, int32_t max_notes);
void storage_save_notes(const wchar_t *file_path, const StudyNote *notes, int32_t count);
bool storage_export_notes_json_file(const wchar_t *out_path, const StudyNote *notes, int32_t count);
int32_t storage_import_notes_json_file(const wchar_t *in_path, StudyNote *out_notes, int32_t max_notes, int32_t page_count);

int32_t storage_load_sessions(ReadingSessionPlan *out_entries, int32_t max_entries);
void storage_save_sessions(const ReadingSessionPlan *entries, int32_t count);

void storage_today_key(char out[16]);
void session_generate_id(char out[40]);
int32_t session_effective_today_sec(const ReadingSessionPlan *s);
void session_add_second(ReadingSessionPlan *s);
void session_format_duration(int32_t total_sec, wchar_t *out, size_t cap);
void session_format_target(int32_t target_min, wchar_t *out, size_t cap);

void storage_save_open_tabs(const OpenTabsSession *session);
bool storage_load_open_tabs(OpenTabsSession *out_session);

#endif /* NIRO_STORAGE_H */
