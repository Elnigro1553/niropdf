#ifndef NIRO_STORAGE_H
#define NIRO_STORAGE_H

#include "common.h"

#define NIRO_MAX_HISTORY 20

typedef struct AppSettings {
    ReadingTheme theme;
    ViewMode view_mode; /* Default: VIEW_SINGLE_PAGE (0) */
} AppSettings;

typedef struct HistoryEntry {
    wchar_t file_path[MAX_PATH * 2];
    int32_t last_page_index;
    int32_t page_count;
    ZoomMode zoom_mode;
    double zoom;
    int32_t rotation_steps;
} HistoryEntry;

void storage_load_settings(AppSettings *out);
void storage_save_settings(const AppSettings *settings);

int32_t storage_load_history(HistoryEntry *out_entries, int32_t max_entries);
bool storage_get_history_entry(const wchar_t *file_path, HistoryEntry *out_entry);
void storage_upsert_history(const HistoryEntry *entry);
void storage_clear_history(void);

#endif /* NIRO_STORAGE_H */
