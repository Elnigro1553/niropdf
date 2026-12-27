#ifndef NIRO_TABS_H
#define NIRO_TABS_H

#include "common.h"

#define NIRO_JUMP_HIST_MAX 64

typedef struct DocumentTab {
    wchar_t file_path[MAX_PATH * 2];
    wchar_t file_name[MAX_PATH];
    int32_t page_count;
    int32_t current_page;
    double zoom;
    ZoomMode zoom_mode;
    ViewMode view_mode;
    int32_t rotation_steps;
    double scroll_x;
    double scroll_y;

    int32_t back_stack[NIRO_JUMP_HIST_MAX];
    int32_t back_top;
    int32_t fwd_stack[NIRO_JUMP_HIST_MAX];
    int32_t fwd_top;
} DocumentTab;

typedef struct TabManager {
    DocumentTab *items;
    int32_t count;
    int32_t cap;
    int32_t active_index; /* -1 = Inicio tab */
} TabManager;

void tabs_init(TabManager *tm);
void tabs_free(TabManager *tm);
int32_t tabs_find_by_path(const TabManager *tm, const wchar_t *path_w);
int32_t tabs_add(TabManager *tm, const wchar_t *path_w, int32_t page_count, ViewMode default_view_mode);
void tabs_remove(TabManager *tm, int32_t index);
DocumentTab *tabs_active(TabManager *tm);

void tab_push_back(DocumentTab *tab, int32_t page_index);
bool tab_navigate_back(DocumentTab *tab, int32_t *out_page);
bool tab_navigate_forward(DocumentTab *tab, int32_t *out_page);

#endif /* NIRO_TABS_H */
