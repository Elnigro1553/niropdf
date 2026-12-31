#ifndef NIRO_SIDEBAR_INTERNAL_H
#define NIRO_SIDEBAR_INTERNAL_H

#include "sidebar.h"
#include "ui_chrome.h"
#include "i18n.h"
#include <commctrl.h>

#define MAX_THUMB_CACHE        16
#define THUMB_ITEM_H_LOGICAL  184
#define THUMB_MAX_W_LOGICAL   124
#define THUMB_MAX_H_LOGICAL   152
#define SIDEBAR_TAB_H_LOGICAL  30
#define FILTER_BAR_H_LOGICAL   36
#define OUTLINE_ROW_H_LOGICAL  24
#define RESULT_ITEM_H_LOGICAL  54
#define RESULT_HDR_H_LOGICAL   24
#define NOTE_BAR_H_LOGICAL     64
#define NOTE_ITEM_H_LOGICAL    58

#define IDC_SB_FILTER         4001
#define IDC_SB_NOTE_FILTER    4002
#define IDT_SB_FILTER         1

typedef struct ThumbCacheEntry {
    int32_t page_index;
    HBITMAP hbmp;
    int w;
    int h;
    uint32_t last_use;
} ThumbCacheEntry;

typedef struct OutlineFlatRow {
    const PdfOutlineNode *node;
    uint16_t depth;
    uint8_t has_children;
    uint8_t expanded;
    uint32_t pad;
} OutlineFlatRow;

typedef struct ExpandedSet {
    const PdfOutlineNode **items;
    int32_t count;
    int32_t cap;
} ExpandedSet;

struct SidebarState {
    HWND parent;
    HWND host;
    HWND filter_edit;
    HWND tree;
    HWND thumbs;
    HWND results;
    HWND notes_wnd;
    HWND note_filter_edit;
    HFONT font;
    HFONT font_bold;
    HBRUSH edit_bg;
    ReadingTheme theme;
    double dpi_scale;

    bool visible;
    int width_px;
    int active_tab; /* 0 = Índice, 1 = Miniaturas, 2 = Resultados, 3 = Notas */
    bool outline_loaded;
    bool has_outline_items;
    bool filter_has_text;
    bool has_filtered_items;
    PdfOutlineNode *outline_root;
    OutlineFlatRow *rows;
    int32_t row_count;
    int32_t row_cap;
    int32_t selected_row;
    int32_t hover_row;
    int outline_scroll_y;
    ExpandedSet expanded;

    int32_t page_count;
    int32_t current_page;
    int thumb_scroll_y;
    int results_scroll_y;
    int notes_scroll_y;
    int32_t hover_note;
    const StudyNote *notes_ptr;
    int32_t note_count;
    int32_t active_match;
    SearchClient *search;
    uint32_t tick;

    ThumbCacheEntry cache[MAX_THUMB_CACHE];
};

extern SidebarState *g_sb_host_ctx;

int sb_spx(const SidebarState *sb, int logical);
void sb_exp_clear(ExpandedSet *es);
void sb_exp_free(ExpandedSet *es);
void sb_exp_toggle(ExpandedSet *es, const PdfOutlineNode *n);
void sb_clear_thumb_cache(SidebarState *sb);
ThumbCacheEntry *sb_find_thumb(SidebarState *sb, int32_t page_index);
void sb_store_thumb(SidebarState *sb, int32_t page_index, HBITMAP hbmp, int w, int h);
void sb_update_virtual_scrollbar(HWND hwnd, int32_t item_count, int item_h, int *io_scroll_y);
void sb_update_outline_scrollbar(SidebarState *sb);
void sb_update_thumb_scrollbar(SidebarState *sb);
void sb_update_results_scrollbar(SidebarState *sb);
void sb_update_notes_scrollbar(SidebarState *sb);
void sb_notes_refresh_lang(SidebarState *sb);
void sb_notes_sync_layout(SidebarState *sb);
void sb_update_tab0_visibility(SidebarState *sb);
void sb_rebuild_outline_tree(SidebarState *sb);
void sb_ensure_outline_loaded(SidebarState *sb, PdfEngineState *eng);

LRESULT CALLBACK sb_OutlineWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
LRESULT CALLBACK sb_ThumbsWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
LRESULT CALLBACK sb_ResultsWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
LRESULT CALLBACK sb_NotesWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);

#endif /* NIRO_SIDEBAR_INTERNAL_H */