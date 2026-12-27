#ifndef NIRO_APP_INTERNAL_H
#define NIRO_APP_INTERNAL_H

#include "common.h"
#include "viewport.h"
#include "pdf_engine.h"
#include "search_ipc.h"
#include "storage.h"
#include "tabs.h"
#include "sidebar.h"
#include "appendix_win.h"
#include "sessions_ui.h"
#include "ui_chrome.h"
#include "updater.h"
#include "i18n.h"
#include "print_pdf.h"
#include "home_ui.h"
#include "settings_ui.h"
#include "search_overlay.h"
#include "bench.h"
#include <commdlg.h>
#include <commctrl.h>
#include <shellapi.h>

/* Control IDs */
#define IDC_BTN_SIDEBAR    1001
#define IDC_BTN_OPEN       1002
#define IDC_BTN_PREV_PAGE  1003
#define IDC_EDIT_PAGE      1004
#define IDC_STATIC_TOTAL   1005
#define IDC_BTN_NEXT_PAGE  1006
#define IDC_BTN_ZOOM_OUT   1007
#define IDC_BTN_ZOOM_RESET 1008
#define IDC_BTN_ZOOM_IN    1009
#define IDC_BTN_FIT_WIDTH  1010
#define IDC_BTN_FIT_PAGE   1011
#define IDC_BTN_ROT_LEFT   1012
#define IDC_BTN_ROT_RIGHT  1013
#define IDC_BTN_VIEW_MODE  1014
#define IDC_BTN_SEARCH     1015
#define IDC_BTN_THEME      1016
#define IDC_BTN_FULLSCREEN 1017

/* Context menu IDs */
#define IDM_COPY_TEXT      2001
#define IDM_MODE_SINGLE    2002
#define IDM_MODE_CONT      2003
#define IDM_FIT_WIDTH      2004
#define IDM_FIT_PAGE       2005
#define IDM_ROT_LEFT       2006
#define IDM_ROT_RIGHT       2007
#define IDM_AP_MARK         2008
#define IDM_SESS_NEW        2009
#define IDM_PRINT           2010
#define IDM_MODE_TWO_PAGE   2011
#define IDM_AUTO_CROP       2012
#define IDM_NOTE_ADD        2013
#define IDM_NOTE_CLEAR_PAGE 2014
#define IDM_REVEAL_FILE     2015
#define IDM_SNAPSHOT        2016
#define IDM_VERIFY_SIG      2017
#define IDM_SMART_DARK      2018
#define IDM_SEARCH_ALL_TABS 2019
#define IDM_NOTES_EXP_JSON  2020
#define IDM_NOTES_IMP_JSON  2021
#define IDM_SETTINGS        2022
#define IDM_AP_OPEN_BASE    2100
#define IDM_AP_DEL_BASE     2200
#define IDM_SESS_START_BASE 2300

/* Timers */
#define IDT_DEFERRED_PAINT 3001
#define IDT_STATUS_MEM     3002
#define IDT_THUMB_RENDER   3003
#define IDT_SAVE_HISTORY     3004
#define IDT_SESSION_TICK     3005
#define IDT_SEARCH_DEBOUNCE  3006
#define IDT_FREE_BACKBUF     3007

/* Single-instance IPC message tag */
#define NIRO_COPYDATA_OPEN_PDF ((ULONG_PTR)0x4E504446u) /* "NPDF" */

/* Chrome dimensions (logical DIPs) */
#define TABBAR_H    32
#define TOOLBAR_H   40
#define STATUSBAR_H 30
#define SPLITTER_W   5

typedef struct AppState {
    HWND hwnd;
    HFONT ui_font;
    HFONT ui_font_bold;
    HFONT title_font;
    HBRUSH edit_bg_brush;
    HWND tooltip;

    /* Auto-released atomic viewport backbuffer (eliminates top-to-bottom tearing) */
    HDC vp_dc;
    HBITMAP vp_bmp;
    int vp_bw;
    int vp_bh;

    /* Toolbar controls */
    HWND btn_sidebar, btn_open;
    HWND btn_zoom_out, btn_zoom_reset, btn_zoom_in;
    HWND btn_fit_width, btn_fit_page;
    HWND btn_rot_left, btn_rot_right;
    HWND btn_view_mode, btn_search, btn_theme, btn_fullscreen;
    int  tb_sep_x[4];
    int  tb_title_x;

    /* Statusbar page navigation controls */
    HWND btn_prev_page, edit_page, lbl_total, btn_next_page;

    /* Floating search overlay module */
    SearchOverlay *search_ov;
    bool search_debounce_pending;

    PdfEngineState *engine;
    ViewportLayout viewport;
    SearchClient *search;
    TabManager tabs;
    SidebarState *sidebar;

    /* Global preferences */
    ReadingTheme theme;
    ViewMode default_view_mode;
    bool auto_crop;
    bool smart_dark_mode;
    bool auto_check_updates;
    double dpi_scale;

    /* Active view runtime state */
    int32_t current_page;
    double zoom;
    ZoomMode zoom_mode;
    ViewMode view_mode;
    int32_t rotation_steps;
    double scroll_x;
    double scroll_y;
    bool is_thumb_tracking;
    bool search_bar_visible;
    bool search_match_case;
    bool search_whole_word;
    int32_t active_match;
    bool jumped_to_first_match;
    int32_t last_displayed_page;
    wchar_t status_override[256];
    bool hover_note_active;
    int32_t hover_link_page;
    wchar_t hover_link_preview[96];

    /* Region snapshot (Ctrl+Shift+S) */
    bool snapshot_mode;
    bool is_dragging_snapshot;
    POINT snap_start;
    POINT snap_cur;

    /* Text selection & links */
    PdfTextSelection sel;
    bool is_selecting_text;
    int32_t sel_anchor_char;
    int32_t sel_page_index;
    POINT mouse_down_pt;
    bool has_pending_link;
    PdfLinkTarget pending_link;
    ULONGLONG last_hover_tick;

    /* Splitter dragging */
    bool is_dragging_splitter;

    /* Fullscreen state */
    bool is_fullscreen;
    WINDOWPLACEMENT pre_fs_placement;
    DWORD pre_fs_style;
    bool pre_fs_sidebar;

    /* Recent history for Home tab */
    HistoryEntry recent[NIRO_MAX_HISTORY];
    int32_t recent_count;

    /* Home scroll & hover state */
    int home_scroll_y;
    int home_content_h;
    int home_hover_kind;
    int home_hover_idx;
    bool checking_update;
    bool applying_update;
    bool silent_update_check;
    bool update_checked_once;
    wchar_t available_update_tag[32];

    /* Tab bar hover tracking */
    int hover_tab_zone; /* -2=none, -1=home, 0..N-1=tab, 1000+i=close, 2000=+ */
    bool tracking_mouse;

    /* Appendices for active document */
    AppendixEntry appendices[NIRO_MAX_APPENDICES];
    int32_t appendix_count;
    AppendixWindow *appendix_win;

    /* Lazy study notes/highlights for active document (NULL when 0 notes!) */
    StudyNote *notes;
    int32_t note_count;

    /* Reading sessions & timer */
    ReadingSessionPlan sessions[NIRO_MAX_SESSIONS];
    int32_t session_count;
    int32_t active_session_idx; /* -1 if none */
    bool session_running;
    int32_t unsaved_session_sec;
    RECT status_sess_rc;
    RECT status_pause_rc;
    RECT status_stop_rc;
} AppState;


extern AppState *g_app;

/* app_commands.c */
void app_enable_dpi_awareness(void);
void app_apply_dwm_titlebar_theme(HWND hwnd, ReadingTheme theme);
int app_spx(const AppState *app, int logical);
bool app_has_doc(const AppState *app);
int app_tabbar_h(const AppState *app);
int app_toolbar_h(const AppState *app);
int app_status_h(const AppState *app);
int app_top_chrome_h(const AppState *app);
int app_sidebar_total_x(const AppState *app);
double app_current_px_per_pt(const AppState *app);
void app_get_viewport_rect(const AppState *app, RECT *out);
void app_get_viewport_size(const AppState *app, int *out_w, int *out_h);
void app_invalidate_viewport(AppState *app);
void app_invalidate_statusbar(AppState *app);
void app_invalidate_chrome(AppState *app);
void app_refresh_recent(AppState *app);
void app_save_current_history(AppState *app);
void app_schedule_history_save(AppState *app);
void app_save_active_tab_state(AppState *app);
void app_compute_effective_zoom(AppState *app);
void app_update_scrollbars(AppState *app);
void app_sync_page_box_and_title(AppState *app);
void app_update_controls_state(AppState *app);
void app_rebuild_main_tooltips(AppState *app);
void app_toggle_language(AppState *app);
void app_do_print_active(AppState *app);
void app_clear_selection(AppState *app);
void app_go_to_page(AppState *app, int32_t page_index, bool scroll_to_bottom, bool record_jump);
void app_navigate_jump_history(AppState *app, bool back);
void app_layout_controls(AppState *app);
void app_toggle_search_bar(AppState *app, bool show);
void app_update_search_label(AppState *app);
void app_jump_to_match(AppState *app, int32_t index);
void app_execute_search(AppState *app);
void app_free_viewport_backbuffer(AppState *app);
bool app_ensure_viewport_backbuffer(AppState *app, HDC hdc_ref, int w, int h);
void app_save_open_tabs_session(const AppState *app);
void app_switch_to_tab(AppState *app, int32_t new_idx);
void app_open_pdf_path(AppState *app, const wchar_t *path_w);
void app_close_tab(AppState *app, int32_t idx);
void app_prompt_open_pdf(AppState *app);
void app_set_view_mode(AppState *app, ViewMode mode);
void app_toggle_auto_crop(AppState *app);
void app_toggle_smart_dark_mode(AppState *app);
void app_save_settings(const AppState *app);
void app_apply_settings(AppState *app, const AppSettings *next);
void app_cycle_theme(AppState *app);
void app_set_zoom_mode(AppState *app, ZoomMode zm);
void app_set_manual_zoom(AppState *app, double new_zoom);
void app_rotate_by(AppState *app, int delta);
void app_toggle_fullscreen(AppState *app);
void app_copy_selected_text(AppState *app);

/* app_chrome.c */
int app_tabbar_zone_at(const AppState *app, int mx, int my);
void app_paint_tabbar(AppState *app, HDC hdc, int w);
bool app_hit_test_tabbar(AppState *app, int mx, int my, bool middle_click);
void app_sync_notes_to_engine(AppState *app);
void app_load_notes_for_active_doc(AppState *app, const wchar_t *file_path);
void app_add_note_from_selection(AppState *app);
void app_edit_note_index(AppState *app, int32_t idx);
void app_set_note_color_index(AppState *app, int32_t idx, uint8_t color_id);
void app_delete_note_index(AppState *app, int32_t idx);
void app_export_notes_markdown(AppState *app);
void app_export_notes_json(AppState *app);
void app_import_notes_json(AppState *app);
void app_search_all_open_tabs(AppState *app);
void app_clear_notes_on_current_page(AppState *app);
void app_toggle_snapshot_mode(AppState *app);
void app_copy_snapshot_rect(AppState *app, RECT vr_rel);
void app_reveal_active_file_in_explorer(AppState *app);
void app_mark_current_page_as_appendix(AppState *app);
void app_open_appendix_index(AppState *app, int32_t idx);
void app_remove_appendix_index(AppState *app, int32_t idx);
void app_activate_session_index(AppState *app, int32_t idx, bool open_linked);
void app_toggle_pause_session(AppState *app);
void app_stop_active_session(AppState *app);
void app_create_new_session(AppState *app, bool auto_start);
void app_edit_session_index(AppState *app, int32_t idx);
void app_delete_session_index(AppState *app, int32_t idx);
void app_show_quick_sessions_menu(AppState *app);
void app_show_settings_dialog(AppState *app);
void app_home_hit_test(const AppState *app, int mx, int my, int *out_kind, int *out_idx);
void app_paint_home_screen(AppState *app, HDC hdc, RECT vr);
bool app_handle_home_click(AppState *app, int mx, int my);
void app_paint_statusbar(AppState *app, HDC hdc);
void app_draw_owner_button(AppState *app, const DRAWITEMSTRUCT *dis);
HWND app_make_btn(HWND parent, const wchar_t *text, int id);
void app_show_page_context_menu(AppState *app, int screen_x, int screen_y);

/* app_input.c */
LRESULT app_handle_lbuttondown(AppState *app, HWND hwnd, LPARAM lParam);
LRESULT app_handle_lbuttondblclk(AppState *app, LPARAM lParam);
LRESULT app_handle_mbuttondown(AppState *app, LPARAM lParam);
LRESULT app_handle_mouseleave(AppState *app, HWND hwnd);
LRESULT app_handle_mousemove(AppState *app, HWND hwnd, WPARAM wParam, LPARAM lParam);
LRESULT app_handle_lbuttonup(AppState *app, HWND hwnd, LPARAM lParam);
bool app_handle_rbuttonup(AppState *app, HWND hwnd, LPARAM lParam);
bool app_handle_xbuttondown(AppState *app, WPARAM wParam);
LRESULT app_handle_vscroll(AppState *app, HWND hwnd, WPARAM wParam);
LRESULT app_handle_hscroll(AppState *app, HWND hwnd, WPARAM wParam);
LRESULT app_handle_mousewheel(AppState *app, WPARAM wParam);
bool app_handle_keydown(AppState *app, HWND hwnd, const MSG *msg);

#endif /* NIRO_APP_INTERNAL_H */