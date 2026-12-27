#include "tabs.h"

void tabs_init(TabManager *tm) {
    memset(tm, 0, sizeof(*tm));
    tm->active_index = -1;
}

void tabs_free(TabManager *tm) {
    free(tm->items);
    memset(tm, 0, sizeof(*tm));
    tm->active_index = -1;
}

int32_t tabs_find_by_path(const TabManager *tm, const wchar_t *path_w) {
    if (!tm || !path_w) return -1;
    for (int32_t i = 0; i < tm->count; i++) {
        if (_wcsicmp(tm->items[i].file_path, path_w) == 0)
            return i;
    }
    return -1;
}

int32_t tabs_add(TabManager *tm, const wchar_t *path_w, int32_t page_count, ViewMode default_view_mode) {
    if (!tm || !path_w) return -1;
    if (tm->count >= tm->cap) {
        int32_t ncap = tm->cap ? tm->cap * 2 : 8;
        DocumentTab *ni = (DocumentTab *)realloc(tm->items, (size_t)ncap * sizeof(DocumentTab));
        if (!ni) return -1;
        tm->items = ni;
        tm->cap = ncap;
    }

    DocumentTab *t = &tm->items[tm->count];
    memset(t, 0, sizeof(*t));
    wcsncpy_s(t->file_path, MAX_PATH * 2, path_w, _TRUNCATE);
    const wchar_t *slash = wcsrchr(path_w, L'\\');
    if (!slash) slash = wcsrchr(path_w, L'/');
    wcsncpy_s(t->file_name, MAX_PATH, slash ? slash + 1 : path_w, _TRUNCATE);
    t->page_count = page_count;
    t->current_page = 0;
    t->zoom = 1.0;
    t->zoom_mode = ZOOM_FIT_WIDTH;
    t->view_mode = default_view_mode;
    t->rotation_steps = 0;

    return tm->count++;
}

void tabs_remove(TabManager *tm, int32_t index) {
    if (!tm || index < 0 || index >= tm->count) return;
    if (index < tm->count - 1) {
        memmove(&tm->items[index], &tm->items[index + 1], (size_t)(tm->count - 1 - index) * sizeof(DocumentTab));
    }
    tm->count--;
    if (tm->count == 0) {
        tm->active_index = -1;
    } else if (tm->active_index >= tm->count) {
        tm->active_index = tm->count - 1;
    } else if (tm->active_index > index) {
        tm->active_index--;
    }
}

DocumentTab *tabs_active(TabManager *tm) {
    if (!tm || tm->active_index < 0 || tm->active_index >= tm->count)
        return NULL;
    return &tm->items[tm->active_index];
}

void tab_push_back(DocumentTab *tab, int32_t page_index) {
    if (!tab || page_index < 0) return;
    if (tab->back_top > 0 && tab->back_stack[tab->back_top - 1] == page_index)
        return;
    if (tab->back_top < NIRO_JUMP_HIST_MAX) {
        tab->back_stack[tab->back_top++] = page_index;
    } else {
        memmove(&tab->back_stack[0], &tab->back_stack[1], (NIRO_JUMP_HIST_MAX - 1) * sizeof(int32_t));
        tab->back_stack[NIRO_JUMP_HIST_MAX - 1] = page_index;
    }
    tab->fwd_top = 0;
}

bool tab_navigate_back(DocumentTab *tab, int32_t *out_page) {
    if (!tab || tab->back_top <= 0) return false;
    int32_t dest = tab->back_stack[--tab->back_top];
    if (tab->fwd_top < NIRO_JUMP_HIST_MAX) {
        tab->fwd_stack[tab->fwd_top++] = tab->current_page;
    }
    if (out_page) *out_page = dest;
    return true;
}

bool tab_navigate_forward(DocumentTab *tab, int32_t *out_page) {
    if (!tab || tab->fwd_top <= 0) return false;
    int32_t dest = tab->fwd_stack[--tab->fwd_top];
    if (tab->back_top < NIRO_JUMP_HIST_MAX) {
        tab->back_stack[tab->back_top++] = tab->current_page;
    }
    if (out_page) *out_page = dest;
    return true;
}
