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

#define IDC_EDIT_SEARCH    1020
#define IDC_BTN_PREV_MATCH 1021
#define IDC_BTN_NEXT_MATCH 1022
#define IDC_BTN_MATCH_CASE 1023
#define IDC_STATIC_MATCH   1024
#define IDC_BTN_CLOSE_SCH  1025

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
#define SEARCH_OV_W 396
#define SEARCH_OV_H  42

/* Hover hit-test IDs for Home screen */
enum {
    HOME_HIT_NONE = 0,
    HOME_HIT_OPEN,
    HOME_HIT_CONTINUE,
    HOME_HIT_ASSOC_PDF,
    HOME_HIT_UPDATE,
    HOME_HIT_NEW_SESSION,
    HOME_HIT_SESS_PLAY,
    HOME_HIT_SESS_EDIT,
    HOME_HIT_SESS_DEL,
    HOME_HIT_CLEAR_HIST,
    HOME_HIT_RECENT_CARD,
    HOME_HIT_RECENT_DEL
};

typedef struct AppState {
    HWND hwnd;
    HFONT ui_font;
    HFONT ui_font_bold;
    HFONT title_font;
    HBRUSH edit_bg_brush;
    HBRUSH card_bg_brush;
    HWND tooltip;
    HWND search_tooltip;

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

    /* Floating search overlay & controls */
    HWND search_overlay;
    HWND edit_search, btn_prev_match, btn_next_match, btn_match_case, lbl_match, btn_close_search;
    bool search_debounce_pending;

    PdfEngineState *engine;
    ViewportLayout viewport;
    SearchClient *search;
    TabManager tabs;
    SidebarState *sidebar;

    /* Global preferences */
    ReadingTheme theme;
    ViewMode default_view_mode;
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
    int32_t active_match;
    bool jumped_to_first_match;
    int32_t last_displayed_page;
    wchar_t status_override[256];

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

    /* Tab bar hover tracking */
    int hover_tab_zone; /* -2=none, -1=home, 0..N-1=tab, 1000+i=close, 2000=+ */
    bool tracking_mouse;

    /* Appendices for active document */
    AppendixEntry appendices[NIRO_MAX_APPENDICES];
    int32_t appendix_count;
    AppendixWindow *appendix_win;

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

static AppState *g_app = NULL;

/* --- DPI & DWM Helpers --- */

static void enable_dpi_awareness(void) {
    HMODULE user32 = GetModuleHandleW(L"user32.dll");
    if (!user32) return;
    typedef BOOL(WINAPI *SetDpiCtxFn)(DPI_AWARENESS_CONTEXT);
    SetDpiCtxFn fn = (SetDpiCtxFn)GetProcAddress(user32, "SetProcessDpiAwarenessContext");
    if (fn) fn(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
}

static void apply_dwm_titlebar_theme(HWND hwnd, ReadingTheme theme) {
    ui_apply_dwm_titlebar(hwnd, theme);
    ui_apply_dark_scrollbars(hwnd, theme);
}

static int spx(const AppState *app, int logical) {
    return (int)lround((double)logical * app->dpi_scale);
}

static bool has_doc(const AppState *app) {
    return app->tabs.active_index >= 0 && pdf_engine_is_open(app->engine);
}

static int tabbar_h(const AppState *app) { return app->is_fullscreen ? 0 : spx(app, TABBAR_H); }
static int toolbar_h(const AppState *app) { return app->is_fullscreen ? 0 : spx(app, TOOLBAR_H); }
static int status_h(const AppState *app) { return app->is_fullscreen ? 0 : spx(app, STATUSBAR_H); }
static int top_chrome_h(const AppState *app) { return tabbar_h(app) + toolbar_h(app); }

static int sidebar_total_x(const AppState *app) {
    if (app->is_fullscreen || !has_doc(app) || !sidebar_is_visible(app->sidebar))
        return 0;
    return sidebar_width(app->sidebar) + spx(app, SPLITTER_W);
}

static double current_px_per_pt(const AppState *app) {
    return (96.0 / 72.0) * app->zoom * app->dpi_scale;
}

static void get_viewport_rect(const AppState *app, RECT *out) {
    RECT rc; GetClientRect(app->hwnd, &rc);
    out->left = sidebar_total_x(app);
    out->top = top_chrome_h(app);
    out->right = rc.right;
    out->bottom = rc.bottom - status_h(app);
    if (out->right < out->left + 1) out->right = out->left + 1;
    if (out->bottom < out->top + 1) out->bottom = out->top + 1;
}

static void get_viewport_size(const AppState *app, int *out_w, int *out_h) {
    RECT vr; get_viewport_rect(app, &vr);
    *out_w = vr.right - vr.left;
    *out_h = vr.bottom - vr.top;
}

static void invalidate_viewport(AppState *app) {
    RECT vr; get_viewport_rect(app, &vr);
    InvalidateRect(app->hwnd, &vr, FALSE);
}

static void invalidate_statusbar(AppState *app) {
    if (app->is_fullscreen) return;
    RECT rc; GetClientRect(app->hwnd, &rc);
    rc.top = rc.bottom - status_h(app);
    InvalidateRect(app->hwnd, &rc, FALSE);
}

static void invalidate_chrome(AppState *app) {
    if (app->is_fullscreen) return;
    RECT rc; GetClientRect(app->hwnd, &rc);
    rc.bottom = top_chrome_h(app);
    InvalidateRect(app->hwnd, &rc, FALSE);
}

static void refresh_recent(AppState *app) {
    app->recent_count = storage_load_history(app->recent, NIRO_MAX_HISTORY);
}

static void save_current_history(AppState *app) {
    DocumentTab *tab = tabs_active(&app->tabs);
    if (!tab || !pdf_engine_is_open(app->engine)) return;
    HistoryEntry e;
    memset(&e, 0, sizeof(e));
    wcsncpy_s(e.file_path, MAX_PATH * 2, tab->file_path, _TRUNCATE);
    e.last_page_index = app->current_page;
    e.page_count = tab->page_count;
    e.zoom_mode = app->zoom_mode;
    e.zoom = app->zoom;
    e.rotation_steps = app->rotation_steps;
    storage_upsert_history(&e);
}

static void schedule_history_save(AppState *app) {
    KillTimer(app->hwnd, IDT_SAVE_HISTORY);
    SetTimer(app->hwnd, IDT_SAVE_HISTORY, 600, NULL);
}

static void save_active_tab_state(AppState *app) {
    DocumentTab *tab = tabs_active(&app->tabs);
    if (!tab) return;
    tab->current_page = app->current_page;
    tab->zoom = app->zoom;
    tab->zoom_mode = app->zoom_mode;
    tab->view_mode = app->view_mode;
    tab->rotation_steps = app->rotation_steps;
    tab->scroll_x = app->scroll_x;
    tab->scroll_y = app->scroll_y;
    save_current_history(app);
}

static void compute_effective_zoom(AppState *app) {
    if (app->zoom_mode == ZOOM_MANUAL || !has_doc(app) || app->viewport.page_count <= 0)
        return;
    int vw = 0, vh = 0;
    get_viewport_size(app, &vw, &vh);
    double margin = (app->view_mode == VIEW_SINGLE_PAGE) ? 48.0 : 28.0 * app->dpi_scale;
    double avail_w = fmax(100.0, (double)vw - margin);
    double avail_h = fmax(100.0, (double)vh - margin);

    float dw = 612.0f, dh = 792.0f;
    if (app->view_mode == VIEW_SINGLE_PAGE) {
        viewport_get_page_display_size(&app->viewport, app->current_page, &dw, &dh);
    } else {
        dw = app->viewport.max_w_pts;
        viewport_get_page_display_size(&app->viewport, app->current_page, NULL, &dh);
    }
    double base_w = (double)dw * (96.0 / 72.0) * app->dpi_scale;
    double base_h = (double)dh * (96.0 / 72.0) * app->dpi_scale;
    if (base_w < 1.0 || base_h < 1.0) return;

    double fit_w = avail_w / base_w;
    double fit_p = fmin(fit_w, avail_h / base_h);
    double z = (app->zoom_mode == ZOOM_FIT_PAGE) ? fit_p : fit_w;
    if (z < 0.25) z = 0.25;
    if (z > 6.0) z = 6.0;
    app->zoom = z;
}

static void update_scrollbars(AppState *app) {
    if (!has_doc(app)) {
        int vw = 0, vh = 0;
        get_viewport_size(app, &vw, &vh);
        int max_y = app->home_content_h > vh ? app->home_content_h - vh : 0;
        if (app->home_scroll_y < 0) app->home_scroll_y = 0;
        if (app->home_scroll_y > max_y) app->home_scroll_y = max_y;

        SCROLLINFO si; memset(&si, 0, sizeof(si)); si.cbSize = sizeof(si);
        si.fMask = SIF_RANGE | SIF_PAGE | SIF_POS;
        if (max_y > 0) {
            si.nMin = 0; si.nMax = app->home_content_h; si.nPage = (UINT)vh; si.nPos = app->home_scroll_y;
        }
        SetScrollInfo(app->hwnd, SB_VERT, &si, TRUE);
        memset(&si, 0, sizeof(si)); si.cbSize = sizeof(si);
        si.fMask = SIF_RANGE | SIF_PAGE | SIF_POS;
        SetScrollInfo(app->hwnd, SB_HORZ, &si, TRUE);
        return;
    }

    int vw = 0, vh = 0;
    get_viewport_size(app, &vw, &vh);
    double ppp = current_px_per_pt(app);
    double total_w = 0.0, total_h = 0.0;

    if (app->view_mode == VIEW_SINGLE_PAGE) {
        pdf_engine_single_page_layout(&app->viewport, app->current_page, vw, vh, ppp, 24.0, 0.0, 0.0,
                                      NULL, NULL, NULL, NULL, &total_w, &total_h);
    } else {
        total_w = viewport_max_width_px(&app->viewport, ppp);
        total_h = viewport_total_height_px(&app->viewport, ppp);
    }

    double max_y = total_h > (double)vh ? total_h - (double)vh : 0.0;
    double max_x = total_w > (double)vw ? total_w - (double)vw : 0.0;
    if (app->scroll_y < 0.0) app->scroll_y = 0.0;
    if (app->scroll_y > max_y) app->scroll_y = max_y;
    if (app->scroll_x < 0.0) app->scroll_x = 0.0;
    if (app->scroll_x > max_x) app->scroll_x = max_x;

    const double MAX_SI = 100000000.0;
    SCROLLINFO si; memset(&si, 0, sizeof(si));
    si.cbSize = sizeof(si);
    si.fMask = SIF_RANGE | SIF_PAGE | SIF_POS;
    if (total_h > MAX_SI && total_h > 0.0) {
        double r = MAX_SI / total_h;
        si.nMin = 0; si.nMax = (int)MAX_SI; si.nPage = (UINT)((double)vh * r); si.nPos = (int)(app->scroll_y * r);
    } else {
        si.nMin = 0; si.nMax = (int)ceil(total_h); si.nPage = (UINT)vh; si.nPos = (int)lround(app->scroll_y);
    }
    SetScrollInfo(app->hwnd, SB_VERT, &si, TRUE);

    si.nMin = 0; si.nMax = (int)ceil(total_w); si.nPage = (UINT)vw; si.nPos = (int)lround(app->scroll_x);
    SetScrollInfo(app->hwnd, SB_HORZ, &si, TRUE);
}

static void sync_page_box_and_title(AppState *app) {
    if (!has_doc(app)) {
        SetWindowTextW(app->edit_page, L"");
        SetWindowTextW(app->lbl_total, L"/ 0");
        SetWindowTextW(app->hwnd, NIRO_APP_NAME);
        return;
    }
    if (app->view_mode == VIEW_CONTINUOUS) {
        double ppp = current_px_per_pt(app);
        app->current_page = viewport_page_at_y_pts(&app->viewport, (float)((app->scroll_y + 20.0) / ppp));
    }
    if (app->current_page != app->last_displayed_page) {
        app->last_displayed_page = app->current_page;
        wchar_t buf[32];
        swprintf(buf, 32, L"%d", app->current_page + 1);
        SetWindowTextW(app->edit_page, buf);
        sidebar_sync_page(app->sidebar, app->current_page);
    }
    wchar_t zbuf[24];
    swprintf(zbuf, 24, L"%.0f%%", app->zoom * 100.0);
    SetWindowTextW(app->btn_zoom_reset, zbuf);
}

static void update_controls_state(AppState *app) {
    bool doc = has_doc(app);
    HWND doc_btns[] = {
        app->btn_sidebar, app->btn_prev_page, app->edit_page, app->btn_next_page,
        app->btn_zoom_out, app->btn_zoom_reset, app->btn_zoom_in,
        app->btn_fit_width, app->btn_fit_page, app->btn_rot_left, app->btn_rot_right,
        app->btn_view_mode, app->btn_search
    };
    for (size_t i = 0; i < sizeof(doc_btns) / sizeof(doc_btns[0]); i++) {
        EnableWindow(doc_btns[i], doc);
    }
    SetWindowTextW(app->btn_view_mode, app->view_mode == VIEW_SINGLE_PAGE ? L"Individual" : L"Continuo");
    SetWindowTextW(app->btn_theme, niro_theme_name(app->theme));
    SetWindowTextW(app->btn_fullscreen, app->is_fullscreen ? L"Salir" : L"F11");

    for (size_t i = 0; i < sizeof(doc_btns) / sizeof(doc_btns[0]); i++) InvalidateRect(doc_btns[i], NULL, FALSE);
    InvalidateRect(app->btn_open, NULL, FALSE);
    InvalidateRect(app->btn_theme, NULL, FALSE);
    InvalidateRect(app->btn_fullscreen, NULL, FALSE);
    InvalidateRect(app->btn_match_case, NULL, FALSE);
}

static void clear_selection(AppState *app) {
    app->sel.page_index = -1;
    app->sel.start_char = -1;
    app->sel.char_count = 0;
    app->is_selecting_text = false;
}

static void go_to_page(AppState *app, int32_t page_index, bool scroll_to_bottom, bool record_jump) {
    if (!has_doc(app)) return;
    int32_t clamped = page_index;
    if (clamped < 0) clamped = 0;
    if (clamped >= app->viewport.page_count) clamped = app->viewport.page_count - 1;

    DocumentTab *tab = tabs_active(&app->tabs);
    if (tab && (record_jump || abs(clamped - app->current_page) > 1)) {
        tab_push_back(tab, app->current_page);
    }

    if (clamped != app->current_page) {
        clear_selection(app);
        pdf_engine_clear_interaction_cache(app->engine);
    }

    app->current_page = clamped;
    /* Fetch actual dimensions of target page BEFORE computing FitWidth/FitPage zoom */
    if (app->view_mode == VIEW_SINGLE_PAGE) {
        float rw = 0.0f, rh = 0.0f;
        if (pdf_engine_get_page_size(app->engine, clamped, &rw, &rh)) {
            viewport_update_page_size(&app->viewport, clamped, rw, rh);
        }
    }
    compute_effective_zoom(app);

    if (app->view_mode == VIEW_SINGLE_PAGE) {
        app->scroll_x = 0.0;
        if (scroll_to_bottom) {
            int vw = 0, vh = 0; get_viewport_size(app, &vw, &vh);
            double th = 0.0;
            pdf_engine_single_page_layout(&app->viewport, clamped, vw, vh, current_px_per_pt(app), 24.0, 0, 0,
                                          NULL, NULL, NULL, NULL, NULL, &th);
            app->scroll_y = fmax(0.0, th - (double)vh);
        } else {
            app->scroll_y = 0.0;
        }
    } else {
        app->scroll_y = viewport_get_page_y_px(&app->viewport, clamped, current_px_per_pt(app)) - 8.0 * app->dpi_scale;
    }

    update_scrollbars(app);
    sync_page_box_and_title(app);
    invalidate_viewport(app);
    invalidate_statusbar(app);
    schedule_history_save(app);
}

static void navigate_jump_history(AppState *app, bool back) {
    DocumentTab *tab = tabs_active(&app->tabs);
    if (!tab || !has_doc(app)) return;
    tab->current_page = app->current_page;
    int32_t dest = 0;
    bool ok = back ? tab_navigate_back(tab, &dest) : tab_navigate_forward(tab, &dest);
    if (ok) {
        go_to_page(app, dest, false, false);
    }
}

static void layout_controls(AppState *app) {
    RECT rc; GetClientRect(app->hwnd, &rc);
    int tbh = tabbar_h(app);
    int th = toolbar_h(app);
    int sth = status_h(app);
    int pad = spx(app, 8);
    int bh = spx(app, 28);
    int by = tbh + (th - bh) / 2;
    int show_tb = app->is_fullscreen ? SW_HIDE : SW_SHOW;

    /* Top toolbar — matching NiroPDF v1.0.3 grouping */
    int x = pad;
    MoveWindow(app->btn_sidebar, x, by, spx(app, 64), bh, TRUE); x += spx(app, 68);
    MoveWindow(app->btn_open,    x, by, spx(app, 52), bh, TRUE); x += spx(app, 58);

    app->tb_sep_x[0] = x; x += spx(app, 7);
    MoveWindow(app->btn_zoom_out,   x, by, spx(app, 26), bh, TRUE); x += spx(app, 28);
    MoveWindow(app->btn_zoom_reset, x, by, spx(app, 48), bh, TRUE); x += spx(app, 50);
    MoveWindow(app->btn_zoom_in,    x, by, spx(app, 26), bh, TRUE); x += spx(app, 32);
    MoveWindow(app->btn_fit_width,  x, by, spx(app, 54), bh, TRUE); x += spx(app, 58);
    MoveWindow(app->btn_fit_page,   x, by, spx(app, 54), bh, TRUE); x += spx(app, 60);

    app->tb_sep_x[1] = x; x += spx(app, 7);
    MoveWindow(app->btn_rot_left,  x, by, spx(app, 28), bh, TRUE); x += spx(app, 30);
    MoveWindow(app->btn_rot_right, x, by, spx(app, 28), bh, TRUE); x += spx(app, 34);

    app->tb_sep_x[2] = x; x += spx(app, 7);
    MoveWindow(app->btn_view_mode, x, by, spx(app, 78), bh, TRUE); x += spx(app, 82);
    MoveWindow(app->btn_search,    x, by, spx(app, 62), bh, TRUE); x += spx(app, 68);

    app->tb_sep_x[3] = x; x += spx(app, 7);
    MoveWindow(app->btn_theme,      x, by, spx(app, 64), bh, TRUE); x += spx(app, 68);
    MoveWindow(app->btn_fullscreen, x, by, spx(app, 42), bh, TRUE); x += spx(app, 50);
    app->tb_title_x = x;

    HWND tb_ctrls[] = {
        app->btn_sidebar, app->btn_open,
        app->btn_zoom_out, app->btn_zoom_reset, app->btn_zoom_in, app->btn_fit_width, app->btn_fit_page,
        app->btn_rot_left, app->btn_rot_right,
        app->btn_view_mode, app->btn_search,
        app->btn_theme, app->btn_fullscreen
    };
    for (size_t i = 0; i < sizeof(tb_ctrls) / sizeof(tb_ctrls[0]); i++) {
        ShowWindow(tb_ctrls[i], show_tb);
    }

    /* Bottom-left page navigation pill in status bar */
    int show_pg = (!app->is_fullscreen && has_doc(app)) ? SW_SHOW : SW_HIDE;
    int sbh = spx(app, 22);
    int sby = (rc.bottom - rc.top) - sth + (sth - sbh) / 2 + 1;
    int px = spx(app, 8);
    MoveWindow(app->btn_prev_page, px, sby, spx(app, 24), sbh, TRUE); px += spx(app, 28);
    MoveWindow(app->edit_page,     px, sby + spx(app, 3), spx(app, 46), sbh - spx(app, 6), TRUE); px += spx(app, 52);
    MoveWindow(app->lbl_total,     px, sby + spx(app, 3), spx(app, 50), sbh - spx(app, 4), TRUE); px += spx(app, 52);
    MoveWindow(app->btn_next_page, px, sby, spx(app, 24), sbh, TRUE);
    ShowWindow(app->btn_prev_page, show_pg);
    ShowWindow(app->edit_page,     show_pg);
    ShowWindow(app->lbl_total,     show_pg);
    ShowWindow(app->btn_next_page, show_pg);

    /* Sidebar */
    int top_y = top_chrome_h(app);
    int content_h = (rc.bottom - rc.top) - top_y - sth;
    if (content_h < 1) content_h = 1;
    if (!app->is_fullscreen && has_doc(app) && sidebar_is_visible(app->sidebar)) {
        sidebar_layout(app->sidebar, 0, top_y, sidebar_width(app->sidebar), content_h, app->dpi_scale);
    }

    /* Floating top-right Search Overlay card */
    if (app->search_overlay) {
        if (!app->is_fullscreen && app->search_bar_visible && has_doc(app)) {
            RECT vr; get_viewport_rect(app, &vr);
            int vw = vr.right - vr.left;
            int ow = spx(app, SEARCH_OV_W);
            if (ow > vw - spx(app, 24)) ow = vw - spx(app, 24);
            if (ow < spx(app, 240)) ow = spx(app, 240);
            int oh = spx(app, SEARCH_OV_H);
            int ox = vr.right - ow - spx(app, 24);
            int oy = vr.top + spx(app, 12);
            if (ox < vr.left + spx(app, 8)) ox = vr.left + spx(app, 8);

            SetWindowPos(app->search_overlay, HWND_TOP, ox, oy, ow, oh, SWP_SHOWWINDOW | SWP_NOACTIVATE);
            int r = spx(app, 12);
            SetWindowRgn(app->search_overlay, CreateRoundRectRgn(0, 0, ow + 1, oh + 1, r, r), TRUE);

            /* Internal overlay layout */
            int obh = spx(app, 26);
            int oby = (oh - obh) / 2;
            int rx = ow - spx(app, 8);
            rx -= spx(app, 24); MoveWindow(app->btn_close_search, rx, oby, spx(app, 24), obh, TRUE); rx -= spx(app, 3);
            rx -= spx(app, 28); MoveWindow(app->btn_match_case,   rx, oby, spx(app, 28), obh, TRUE); rx -= spx(app, 3);
            rx -= spx(app, 24); MoveWindow(app->btn_next_match,   rx, oby, spx(app, 24), obh, TRUE); rx -= spx(app, 2);
            rx -= spx(app, 24); MoveWindow(app->btn_prev_match,   rx, oby, spx(app, 24), obh, TRUE); rx -= spx(app, 6);
            int lw = spx(app, 68);
            MoveWindow(app->lbl_match, rx - lw, oby + spx(app, 5), lw, obh - spx(app, 6), TRUE);
            int ex0 = spx(app, 32);
            int ew = (rx - lw - spx(app, 10)) - ex0;
            if (ew < spx(app, 60)) ew = spx(app, 60);
            MoveWindow(app->edit_search, ex0, (oh - spx(app, 18)) / 2 + 1, ew, spx(app, 18), TRUE);
            InvalidateRect(app->search_overlay, NULL, FALSE);
        } else {
            ShowWindow(app->search_overlay, SW_HIDE);
        }
    }
}

static void toggle_search_bar(AppState *app, bool show) {
    if (show && !has_doc(app)) return;
    KillTimer(app->hwnd, IDT_SEARCH_DEBOUNCE);
    app->search_debounce_pending = false;
    app->search_bar_visible = show;
    layout_controls(app);
    if (show) {
        SetFocus(app->edit_search);
        SendMessageW(app->edit_search, EM_SETSEL, 0, -1);
    } else {
        search_client_clear(app->search);
        app->active_match = -1;
        app->jumped_to_first_match = false;
        SetWindowTextW(app->lbl_match, L"");
        SetFocus(app->hwnd);
    }
    InvalidateRect(app->btn_search, NULL, FALSE);
    invalidate_viewport(app);
    invalidate_statusbar(app);
}

static void update_search_label(AppState *app) {
    int32_t total = search_client_match_count(app->search);
    bool running = search_client_is_running(app->search);
    wchar_t buf[64];
    if (running) {
        int32_t done = search_client_pages_done(app->search);
        if (total > 0)
            swprintf(buf, 64, L"%d / %d+", app->active_match + 1, total);
        else
            swprintf(buf, 64, L"p.%d...", done);
    } else if (total == 0) {
        wchar_t q[16] = {0};
        GetWindowTextW(app->edit_search, q, 16);
        wcscpy_s(buf, 64, q[0] ? L"0 / 0" : L"");
    } else {
        swprintf(buf, 64, L"%d / %d", app->active_match + 1, total);
    }
    SetWindowTextW(app->lbl_match, buf);
}

static void jump_to_match(AppState *app, int32_t index) {
    int32_t count = 0;
    const SearchMatch *matches = search_client_lock_matches(app->search, &count);
    if (count > 0 && matches) {
        if (index < 0) index = count - 1;
        if (index >= count) index = 0;
        SearchMatch m = matches[index];
        search_client_unlock_matches(app->search);

        app->active_match = index;
        if (m.page_index != app->current_page) {
            go_to_page(app, m.page_index, false, false);
        }
        int vw = 0, vh = 0; get_viewport_size(app, &vw, &vh);
        double ppp = current_px_per_pt(app);
        if (app->view_mode == VIEW_CONTINUOUS) {
            double page_y = viewport_get_page_y_px(&app->viewport, m.page_index, ppp);
            app->scroll_y = page_y + (double)m.y0 * ppp - (double)vh * 0.35;
        } else {
            double th = 0.0;
            pdf_engine_single_page_layout(&app->viewport, m.page_index, vw, vh, ppp, 24.0, 0, 0,
                                          NULL, NULL, NULL, NULL, NULL, &th);
            if (th > (double)vh) {
                app->scroll_y = 24.0 + (double)m.y0 * ppp - (double)vh * 0.35;
            }
        }
        update_scrollbars(app);
        sync_page_box_and_title(app);
        update_search_label(app);
        invalidate_viewport(app);
        invalidate_statusbar(app);
    } else {
        search_client_unlock_matches(app->search);
    }
}

static void execute_search(AppState *app) {
    if (!has_doc(app)) return;
    wchar_t q[256] = {0};
    GetWindowTextW(app->edit_search, q, 256);
    if (!q[0]) {
        search_client_clear(app->search);
        app->active_match = -1;
        SetWindowTextW(app->lbl_match, L"");
        invalidate_viewport(app);
        return;
    }
    app->active_match = 0;
    app->jumped_to_first_match = false;
    search_client_start(app->search, app->engine, q, app->current_page, app->search_match_case);
    update_search_label(app);
}

static void free_viewport_backbuffer(AppState *app) {
    if (!app) return;
    if (app->vp_dc) { DeleteDC(app->vp_dc); app->vp_dc = NULL; }
    if (app->vp_bmp) { DeleteObject(app->vp_bmp); app->vp_bmp = NULL; }
    app->vp_bw = 0;
    app->vp_bh = 0;
}

static bool ensure_viewport_backbuffer(AppState *app, HDC hdc_ref, int w, int h) {
    if (!app || !hdc_ref || w < 1 || h < 1) return false;
    if (app->vp_dc && app->vp_bmp && app->vp_bw == w && app->vp_bh == h)
        return true;
    free_viewport_backbuffer(app);
    HDC dc = CreateCompatibleDC(hdc_ref);
    if (!dc) return false;
    HBITMAP bmp = CreateCompatibleBitmap(hdc_ref, w, h);
    if (!bmp) { DeleteDC(dc); return false; }
    SelectObject(dc, bmp);
    app->vp_dc = dc;
    app->vp_bmp = bmp;
    app->vp_bw = w;
    app->vp_bh = h;
    return true;
}

static void save_open_tabs_session(const AppState *app) {
    OpenTabsSession ots;
    memset(&ots, 0, sizeof(ots));
    ots.active_index = app->tabs.active_index;
    ots.count = app->tabs.count;
    if (ots.count > NIRO_MAX_OPEN_TABS) ots.count = NIRO_MAX_OPEN_TABS;
    for (int32_t i = 0; i < ots.count; i++) {
        wcsncpy_s(ots.paths[i], MAX_PATH * 2, app->tabs.items[i].file_path, _TRUNCATE);
    }
    storage_save_open_tabs(&ots);
}

static void switch_to_tab(AppState *app, int32_t new_idx) {
    if (new_idx == app->tabs.active_index && (new_idx == -1 || pdf_engine_is_open(app->engine)))
        return;

    save_active_tab_state(app);
    clear_selection(app);
    search_client_clear(app->search);
    free_viewport_backbuffer(app);
    app->active_match = -1;
    app->jumped_to_first_match = false;
    if (app->search_bar_visible) {
        app->search_bar_visible = false;
        SetWindowTextW(app->lbl_match, L"");
    }
    app->status_override[0] = L'\0';

    /* Full hibernation of outgoing document => 0 RAM for inactive tabs */
    if (app->appendix_win) { appendix_win_close(app->appendix_win); app->appendix_win = NULL; }
    app->appendix_count = 0;
    pdf_engine_close(app->engine);
    sidebar_clear_document(app->sidebar);
    viewport_free(&app->viewport);
    pdf_engine_trim_memory(app->engine);

    app->tabs.active_index = new_idx;

    if (new_idx < 0 || new_idx >= app->tabs.count) {
        app->tabs.active_index = -1;
        app->home_scroll_y = 0;
        app->home_hover_kind = HOME_HIT_NONE;
        sidebar_set_visible(app->sidebar, false, NULL, 0, 0);
        refresh_recent(app);
        save_open_tabs_session(app);
        layout_controls(app);
        update_controls_state(app);
        update_scrollbars(app);
        sync_page_box_and_title(app);
        InvalidateRect(app->hwnd, NULL, FALSE);
        return;
    }

    DocumentTab *tab = &app->tabs.items[new_idx];
    int32_t pc = 0;
    float p0w = 612.0f, p0h = 792.0f;
    wchar_t err[256] = {0};
    bool needs_pw = false;
    bool opened = pdf_engine_open_ex(app->engine, tab->file_path, NULL, &pc, &p0w, &p0h, &needs_pw, err, 256);

    if (!opened && needs_pw) {
        int attempt = 0;
        while (!opened && needs_pw) {
            wchar_t pw_w[256] = {0};
            if (!ui_prompt_password(app->hwnd, tab->file_name, attempt > 0, pw_w, 256, app->theme, app->ui_font, app->dpi_scale)) {
                SecureZeroMemory(pw_w, sizeof(pw_w));
                tabs_remove(&app->tabs, new_idx);
                switch_to_tab(app, app->tabs.count > 0 ? app->tabs.active_index : -1);
                return;
            }
            char *pw_u8 = niro_wide_to_utf8(pw_w);
            SecureZeroMemory(pw_w, sizeof(pw_w));
            err[0] = L'\0';
            needs_pw = false;
            opened = pdf_engine_open_ex(app->engine, tab->file_path, pw_u8, &pc, &p0w, &p0h, &needs_pw, err, 256);
            if (pw_u8) {
                SecureZeroMemory(pw_u8, strlen(pw_u8));
                free(pw_u8);
            }
            attempt++;
        }
    }

    if (!opened) {
        MessageBoxW(app->hwnd, err[0] ? err : L"No se pudo reabrir el archivo PDF.", NIRO_APP_NAME, MB_OK | MB_ICONWARNING);
        tabs_remove(&app->tabs, new_idx);
        switch_to_tab(app, app->tabs.count > 0 ? app->tabs.active_index : -1);
        return;
    }

    tab->page_count = pc;
    app->appendix_count = storage_load_appendices(tab->file_path, app->appendices, NIRO_MAX_APPENDICES);
    viewport_init(&app->viewport, pc, p0w, p0h);
    viewport_set_rotation(&app->viewport, tab->rotation_steps);

    app->current_page = tab->current_page;
    if (app->current_page >= pc) app->current_page = pc - 1;
    app->zoom = tab->zoom;
    app->zoom_mode = tab->zoom_mode;
    app->view_mode = tab->view_mode;
    app->rotation_steps = tab->rotation_steps;
    app->scroll_x = tab->scroll_x;
    app->scroll_y = tab->scroll_y;
    app->last_displayed_page = -1;

    wchar_t total_buf[32];
    swprintf(total_buf, 32, L"/ %d", pc);
    SetWindowTextW(app->lbl_total, total_buf);

    wchar_t title[MAX_PATH + 32];
    swprintf(title, MAX_PATH + 32, L"%s — %s", tab->file_name, NIRO_APP_NAME);
    SetWindowTextW(app->hwnd, title);

    sidebar_set_document(app->sidebar, app->engine, pc, app->current_page);
    layout_controls(app);
    {
        float rw = 0.0f, rh = 0.0f;
        if (pdf_engine_get_page_size(app->engine, app->current_page, &rw, &rh)) {
            viewport_update_page_size(&app->viewport, app->current_page, rw, rh);
        }
    }
    compute_effective_zoom(app);
    update_scrollbars(app);
    sync_page_box_and_title(app);
    update_controls_state(app);
    save_current_history(app);
    save_open_tabs_session(app);
    InvalidateRect(app->hwnd, NULL, FALSE);
}

static void open_pdf_path(AppState *app, const wchar_t *path_w) {
    int32_t existing = tabs_find_by_path(&app->tabs, path_w);
    if (existing >= 0) {
        switch_to_tab(app, existing);
        return;
    }

    int32_t idx = tabs_add(&app->tabs, path_w, 1, app->default_view_mode);
    if (idx < 0) return;

    HistoryEntry saved;
    if (storage_get_history_entry(path_w, &saved)) {
        DocumentTab *t = &app->tabs.items[idx];
        t->current_page = saved.last_page_index;
        t->zoom_mode = saved.zoom_mode;
        t->zoom = saved.zoom;
        t->rotation_steps = saved.rotation_steps;
    }

    switch_to_tab(app, idx);
}

static void close_tab(AppState *app, int32_t idx) {
    if (idx < 0 || idx >= app->tabs.count) return;
    bool was_active = (idx == app->tabs.active_index);
    if (was_active) {
        save_active_tab_state(app);
        search_client_clear(app->search);
        if (app->appendix_win) { appendix_win_close(app->appendix_win); app->appendix_win = NULL; }
        app->appendix_count = 0;
        pdf_engine_close(app->engine);
        sidebar_clear_document(app->sidebar);
        viewport_free(&app->viewport);
    }
    tabs_remove(&app->tabs, idx);
    save_open_tabs_session(app);
    if (was_active) {
        int32_t next = app->tabs.count > 0 ? app->tabs.active_index : -1;
        app->tabs.active_index = -2; /* force reload */
        switch_to_tab(app, next);
    } else {
        invalidate_chrome(app);
    }
}

static void prompt_open_pdf(AppState *app) {
    wchar_t file_buf[MAX_PATH * 2] = {0};
    OPENFILENAMEW ofn; memset(&ofn, 0, sizeof(ofn));
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = app->hwnd;
    ofn.lpstrFilter = L"Documentos PDF (*.pdf)\0*.pdf\0Todos los archivos (*.*)\0*.*\0";
    ofn.lpstrFile = file_buf;
    ofn.nMaxFile = MAX_PATH * 2;
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST;
    if (GetOpenFileNameW(&ofn)) {
        open_pdf_path(app, file_buf);
    }
}

static void set_view_mode(AppState *app, ViewMode mode) {
    app->view_mode = mode;
    app->default_view_mode = mode;
    AppSettings s = { app->theme, app->default_view_mode };
    storage_save_settings(&s);

    DocumentTab *tab = tabs_active(&app->tabs);
    if (tab) tab->view_mode = mode;

    if (has_doc(app)) {
        compute_effective_zoom(app);
        if (mode == VIEW_SINGLE_PAGE) {
            app->scroll_x = 0.0;
            app->scroll_y = 0.0;
        } else {
            app->scroll_y = viewport_get_page_y_px(&app->viewport, app->current_page, current_px_per_pt(app)) - 8.0 * app->dpi_scale;
        }
        update_scrollbars(app);
        sync_page_box_and_title(app);
        invalidate_viewport(app);
        invalidate_statusbar(app);
    }
    update_controls_state(app);
}

static void cycle_theme(AppState *app) {
    app->theme = (ReadingTheme)(((int)app->theme + 1) % 3);
    AppSettings s = { app->theme, app->default_view_mode };
    storage_save_settings(&s);

    if (app->edit_bg_brush) DeleteObject(app->edit_bg_brush);
    if (app->card_bg_brush) DeleteObject(app->card_bg_brush);
    ThemePalette pal = niro_get_palette(app->theme);
    app->edit_bg_brush = CreateSolidBrush(pal.input_bg);
    app->card_bg_brush = CreateSolidBrush(pal.card_bg);

    apply_dwm_titlebar_theme(app->hwnd, app->theme);
    sidebar_apply_theme(app->sidebar, app->theme);
    if (app->search_overlay) {
        InvalidateRect(app->search_overlay, NULL, TRUE);
        InvalidateRect(app->edit_search, NULL, TRUE);
        InvalidateRect(app->lbl_match, NULL, TRUE);
        InvalidateRect(app->btn_prev_match, NULL, FALSE);
        InvalidateRect(app->btn_next_match, NULL, FALSE);
        InvalidateRect(app->btn_match_case, NULL, FALSE);
        InvalidateRect(app->btn_close_search, NULL, FALSE);
    }
    if (appendix_win_is_open(app->appendix_win))
        appendix_win_refresh_theme(app->appendix_win, app->theme);
    update_controls_state(app);
    InvalidateRect(app->hwnd, NULL, FALSE);
}

static void set_zoom_mode(AppState *app, ZoomMode zm) {
    if (!has_doc(app)) return;
    app->zoom_mode = zm;
    compute_effective_zoom(app);
    update_scrollbars(app);
    sync_page_box_and_title(app);
    invalidate_viewport(app);
    invalidate_statusbar(app);
    update_controls_state(app);
    schedule_history_save(app);
}

static void set_manual_zoom(AppState *app, double new_zoom) {
    if (!has_doc(app)) return;
    app->zoom_mode = ZOOM_MANUAL;
    if (new_zoom < 0.25) new_zoom = 0.25;
    if (new_zoom > 6.0) new_zoom = 6.0;
    double old_ppp = current_px_per_pt(app);
    app->zoom = new_zoom;
    double new_ppp = current_px_per_pt(app);
    if (app->view_mode == VIEW_CONTINUOUS && old_ppp > 0.0) {
        app->scroll_y *= (new_ppp / old_ppp);
    }
    update_scrollbars(app);
    sync_page_box_and_title(app);
    invalidate_viewport(app);
    invalidate_statusbar(app);
    update_controls_state(app);
    schedule_history_save(app);
}

static void rotate_by(AppState *app, int delta) {
    if (!has_doc(app)) return;
    app->rotation_steps = ((app->rotation_steps + delta) % 4 + 4) % 4;
    viewport_set_rotation(&app->viewport, app->rotation_steps);
    compute_effective_zoom(app);
    update_scrollbars(app);
    sync_page_box_and_title(app);
    invalidate_viewport(app);
    invalidate_statusbar(app);
    schedule_history_save(app);
}

static void toggle_fullscreen(AppState *app) {
    if (!app->is_fullscreen) {
        app->pre_fs_placement.length = sizeof(WINDOWPLACEMENT);
        GetWindowPlacement(app->hwnd, &app->pre_fs_placement);
        app->pre_fs_style = (DWORD)GetWindowLongW(app->hwnd, GWL_STYLE);
        app->pre_fs_sidebar = sidebar_is_visible(app->sidebar);
        app->is_fullscreen = true;
        if (app->pre_fs_sidebar) sidebar_set_visible(app->sidebar, false, app->engine, app->viewport.page_count, app->current_page);

        MONITORINFO mi = { sizeof(mi) };
        GetMonitorInfoW(MonitorFromWindow(app->hwnd, MONITOR_DEFAULTTOPRIMARY), &mi);
        SetWindowLongW(app->hwnd, GWL_STYLE, app->pre_fs_style & ~(WS_CAPTION | WS_THICKFRAME));
        SetWindowPos(app->hwnd, HWND_TOP,
                     mi.rcMonitor.left, mi.rcMonitor.top,
                     mi.rcMonitor.right - mi.rcMonitor.left,
                     mi.rcMonitor.bottom - mi.rcMonitor.top,
                     SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
    } else {
        app->is_fullscreen = false;
        SetWindowLongW(app->hwnd, GWL_STYLE, app->pre_fs_style);
        SetWindowPlacement(app->hwnd, &app->pre_fs_placement);
        SetWindowPos(app->hwnd, NULL, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
        if (app->pre_fs_sidebar && has_doc(app)) {
            sidebar_set_visible(app->sidebar, true, app->engine, app->viewport.page_count, app->current_page);
        }
    }
    layout_controls(app);
    compute_effective_zoom(app);
    update_scrollbars(app);
    update_controls_state(app);
    InvalidateRect(app->hwnd, NULL, FALSE);
}

static void copy_selected_text(AppState *app) {
    if (!has_doc(app) || app->sel.char_count <= 0) return;
    wchar_t *txt = pdf_engine_copy_selection_text(app->engine, app->sel.page_index, app->sel.start_char, app->sel.char_count);
    if (!txt) return;
    size_t bytes = (wcslen(txt) + 1) * sizeof(wchar_t);
    if (OpenClipboard(app->hwnd)) {
        EmptyClipboard();
        HGLOBAL hg = GlobalAlloc(GMEM_MOVEABLE, bytes);
        if (hg) {
            void *p = GlobalLock(hg);
            if (p) {
                memcpy(p, txt, bytes);
                GlobalUnlock(hg);
                SetClipboardData(CF_UNICODETEXT, hg);
            } else {
                GlobalFree(hg);
            }
        }
        CloseClipboard();
        swprintf(app->status_override, 256, L"Texto copiado (%zu caracteres)", wcslen(txt));
        invalidate_statusbar(app);
    }
    free(txt);
}

/* --- Custom painted chrome: Tab bar, Home screen, Status bar, Owner-draw buttons --- */

static void draw_round_rect(HDC hdc, RECT rc, int r, COLORREF fill, COLORREF border) {
    ui_draw_round_rect(hdc, rc, r, fill, border);
}

static int tabbar_zone_at(const AppState *app, int mx, int my) {
    int tbh = tabbar_h(app);
    if (my < 0 || my >= tbh) return -2;
    RECT rc; GetClientRect(app->hwnd, &rc);
    int w = rc.right - rc.left;
    int x = spx(app, 6);
    int hw = spx(app, 64);
    if (mx >= x && mx < x + hw) return -1;
    x += hw + spx(app, 4);

    int tw = spx(app, 180);
    for (int32_t i = 0; i < app->tabs.count && x < w - spx(app, 40); i++) {
        if (mx >= x && mx < x + tw) {
            if (mx >= x + tw - spx(app, 22)) return 1000 + i;
            return i;
        }
        x += tw + spx(app, 4);
    }
    if (mx >= x && mx < x + spx(app, 26)) return 2000;
    return -2;
}

static void paint_tabbar(AppState *app, HDC hdc, int w) {
    int tbh = tabbar_h(app);
    if (tbh <= 0) return;
    ThemePalette pal = niro_get_palette(app->theme);
    RECT bar = { 0, 0, w, tbh };
    HBRUSH bg = CreateSolidBrush(pal.surface_bg);
    FillRect(hdc, &bar, bg);
    DeleteObject(bg);

    HFONT oldf = (HFONT)SelectObject(hdc, app->ui_font);
    SetBkMode(hdc, TRANSPARENT);
    int pad = spx(app, 6);
    int ty = spx(app, 4);
    int x = pad;

    /* Home tab */
    int hw = spx(app, 64);
    RECT hrc = { x, ty, x + hw, tbh };
    bool home_act = (app->tabs.active_index == -1);
    bool home_hov = (app->hover_tab_zone == -1);
    draw_round_rect(hdc, hrc, spx(app, 6),
        home_act ? pal.card_bg : (home_hov ? pal.btn_hover : pal.surface_bg),
        home_act ? pal.btn_active_border : pal.border_line);
    SetTextColor(hdc, home_act ? pal.btn_active_fg : (home_hov ? pal.text_primary : pal.text_secondary));
    DrawTextW(hdc, L"Inicio", -1, &hrc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    x += hw + spx(app, 4);

    /* Document tabs */
    int tw = spx(app, 180);
    for (int32_t i = 0; i < app->tabs.count && x < w - spx(app, 40); i++) {
        bool act = (i == app->tabs.active_index);
        bool hov = (app->hover_tab_zone == i || app->hover_tab_zone == 1000 + i);
        bool xhov = (app->hover_tab_zone == 1000 + i);
        RECT trc = { x, ty, x + tw, tbh };
        draw_round_rect(hdc, trc, spx(app, 6),
            act ? pal.card_bg : (hov ? pal.btn_hover : pal.surface_bg),
            act ? pal.btn_active_border : pal.border_line);
        RECT txt_rc = { x + spx(app, 8), ty, x + tw - spx(app, 24), tbh };
        SetTextColor(hdc, act ? pal.text_primary : pal.text_secondary);
        DrawTextW(hdc, app->tabs.items[i].file_name, -1, &txt_rc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
        RECT xrc = { x + tw - spx(app, 22), ty + spx(app, 4), x + tw - spx(app, 4), tbh - spx(app, 4) };
        if (xhov) draw_round_rect(hdc, xrc, spx(app, 4), pal.border_line, pal.border_line);
        SetTextColor(hdc, xhov ? pal.text_primary : pal.text_secondary);
        DrawTextW(hdc, L"×", -1, &xrc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        x += tw + spx(app, 4);
    }

    /* + button */
    bool phov = (app->hover_tab_zone == 2000);
    RECT prc = { x, ty + spx(app, 1), x + spx(app, 26), tbh - spx(app, 3) };
    draw_round_rect(hdc, prc, spx(app, 6), phov ? pal.btn_hover : pal.card_bg, phov ? pal.btn_active_border : pal.border_line);
    SetTextColor(hdc, pal.text_primary);
    DrawTextW(hdc, L"+", -1, &prc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);

    HPEN pen = CreatePen(PS_SOLID, 1, pal.border_line);
    HPEN op = (HPEN)SelectObject(hdc, pen);
    MoveToEx(hdc, 0, tbh - 1, NULL); LineTo(hdc, w, tbh - 1);
    SelectObject(hdc, op);
    DeleteObject(pen);
    SelectObject(hdc, oldf);
}

static bool hit_test_tabbar(AppState *app, int mx, int my, bool middle_click) {
    int z = tabbar_zone_at(app, mx, my);
    if (z == -2) return false;
    if (z == -1) {
        if (!middle_click) switch_to_tab(app, -1);
        return true;
    }
    if (z == 2000) {
        if (!middle_click) prompt_open_pdf(app);
        return true;
    }
    if (z >= 1000) {
        close_tab(app, z - 1000);
        return true;
    }
    if (middle_click) close_tab(app, z);
    else switch_to_tab(app, z);
    return true;
}

/* --- Appendices & Reading Sessions helpers --- */

static int cmp_appendix(const void *a, const void *b) {
    return ((const AppendixEntry *)a)->start_page_index - ((const AppendixEntry *)b)->start_page_index;
}

static void mark_current_page_as_appendix(AppState *app) {
    if (!has_doc(app) || app->appendix_count >= NIRO_MAX_APPENDICES) return;
    wchar_t def_name[64];
    swprintf(def_name, 64, L"Apéndice %d", app->appendix_count + 1);
    wchar_t chosen[128] = {0};
    if (!appendix_prompt_name(app->hwnd, app->current_page + 1, def_name, chosen, 128, app->theme, app->ui_font, app->dpi_scale))
        return;

    AppendixEntry ae;
    memset(&ae, 0, sizeof(ae));
    wcsncpy_s(ae.name, 128, chosen, _TRUNCATE);
    ae.start_page_index = app->current_page;
    app->appendices[app->appendix_count++] = ae;
    qsort(app->appendices, (size_t)app->appendix_count, sizeof(AppendixEntry), cmp_appendix);
    storage_save_appendices(pdf_engine_path(app->engine), app->appendices, app->appendix_count);

    if (appendix_win_is_open(app->appendix_win)) {
        appendix_win_update(app->appendix_win, app->appendices, app->appendix_count, -1);
    }
    swprintf(app->status_override, 256, L"Apéndice guardado: %s (Pág. %d)", ae.name, ae.start_page_index + 1);
    invalidate_statusbar(app);
}

static void open_appendix_index(AppState *app, int32_t idx) {
    if (!has_doc(app) || idx < 0 || idx >= app->appendix_count) return;
    if (appendix_win_is_open(app->appendix_win)) {
        appendix_win_update(app->appendix_win, app->appendices, app->appendix_count, idx);
    } else {
        if (app->appendix_win) appendix_win_close(app->appendix_win);
        app->appendix_win = appendix_win_open(
            app->hwnd, app->engine, app->appendices, app->appendix_count, idx,
            app->theme, app->ui_font, app->dpi_scale);
    }
}

static void remove_appendix_index(AppState *app, int32_t idx) {
    if (!has_doc(app) || idx < 0 || idx >= app->appendix_count) return;
    for (int32_t i = idx; i + 1 < app->appendix_count; i++) app->appendices[i] = app->appendices[i + 1];
    app->appendix_count--;
    storage_save_appendices(pdf_engine_path(app->engine), app->appendices, app->appendix_count);
    if (appendix_win_is_open(app->appendix_win)) {
        if (app->appendix_count == 0) { appendix_win_close(app->appendix_win); app->appendix_win = NULL; }
        else appendix_win_update(app->appendix_win, app->appendices, app->appendix_count, 0);
    }
}

static void activate_session_index(AppState *app, int32_t idx, bool open_linked) {
    if (idx < 0 || idx >= app->session_count) return;
    ReadingSessionPlan *s = &app->sessions[idx];
    if (open_linked && s->file_path[0]) {
        if (GetFileAttributesW(s->file_path) != INVALID_FILE_ATTRIBUTES) {
            if (!has_doc(app) || _wcsicmp(pdf_engine_path(app->engine), s->file_path) != 0) {
                open_pdf_path(app, s->file_path);
            }
        }
    }
    app->active_session_idx = idx;
    app->session_running = true;
    app->unsaved_session_sec = 0;
    SetTimer(app->hwnd, IDT_SESSION_TICK, 1000, NULL);
    invalidate_statusbar(app);
    if (!has_doc(app)) invalidate_viewport(app);
}

static void toggle_pause_session(AppState *app) {
    if (app->active_session_idx < 0) return;
    app->session_running = !app->session_running;
    if (app->session_running) {
        SetTimer(app->hwnd, IDT_SESSION_TICK, 1000, NULL);
    } else {
        KillTimer(app->hwnd, IDT_SESSION_TICK);
        app->unsaved_session_sec = 0;
        storage_save_sessions(app->sessions, app->session_count);
    }
    invalidate_statusbar(app);
    if (!has_doc(app)) invalidate_viewport(app);
}

static void stop_active_session(AppState *app) {
    KillTimer(app->hwnd, IDT_SESSION_TICK);
    app->active_session_idx = -1;
    app->session_running = false;
    app->unsaved_session_sec = 0;
    storage_save_sessions(app->sessions, app->session_count);
    invalidate_statusbar(app);
    if (!has_doc(app)) invalidate_viewport(app);
}

static void create_new_session(AppState *app, bool auto_start) {
    if (app->session_count >= NIRO_MAX_SESSIONS) return;
    ReadingSessionPlan plan;
    const wchar_t *sugg = has_doc(app) ? pdf_engine_path(app->engine) : NULL;
    if (!session_dialog_show(app->hwnd, NULL, sugg, &plan, app->theme, app->ui_font, app->dpi_scale))
        return;
    app->sessions[app->session_count] = plan;
    int32_t idx = app->session_count++;
    storage_save_sessions(app->sessions, app->session_count);
    if (auto_start) activate_session_index(app, idx, !has_doc(app));
    if (!has_doc(app)) invalidate_viewport(app);
}

static void edit_session_index(AppState *app, int32_t idx) {
    if (idx < 0 || idx >= app->session_count) return;
    ReadingSessionPlan updated;
    if (!session_dialog_show(app->hwnd, &app->sessions[idx], NULL, &updated, app->theme, app->ui_font, app->dpi_scale))
        return;
    app->sessions[idx] = updated;
    storage_save_sessions(app->sessions, app->session_count);
    invalidate_statusbar(app);
    if (!has_doc(app)) invalidate_viewport(app);
}

static void delete_session_index(AppState *app, int32_t idx) {
    if (idx < 0 || idx >= app->session_count) return;
    if (app->active_session_idx == idx) stop_active_session(app);
    else if (app->active_session_idx > idx) app->active_session_idx--;
    for (int32_t i = idx; i + 1 < app->session_count; i++) app->sessions[i] = app->sessions[i + 1];
    app->session_count--;
    storage_save_sessions(app->sessions, app->session_count);
    if (!has_doc(app)) invalidate_viewport(app);
}

static void show_quick_sessions_menu(AppState *app) {
    if (app->session_count == 0) {
        create_new_session(app, true);
        return;
    }
    HMENU menu = CreatePopupMenu();
    for (int32_t i = 0; i < app->session_count; i++) {
        wchar_t dur[32], tgt[32], label[200];
        session_format_duration(session_effective_today_sec(&app->sessions[i]), dur, 32);
        session_format_target(app->sessions[i].target_minutes, tgt, 32);
        swprintf(label, 200, L"▶ %s (%s / %s)", app->sessions[i].name, dur, tgt);
        AppendMenuW(menu, MF_STRING, IDM_SESS_START_BASE + i, label);
    }
    AppendMenuW(menu, MF_SEPARATOR, 0, NULL);
    AppendMenuW(menu, MF_STRING, IDM_SESS_NEW, L"+ Nueva sesión...");
    POINT pt = { app->status_sess_rc.left, app->status_sess_rc.top };
    ClientToScreen(app->hwnd, &pt);
    TrackPopupMenu(menu, TPM_LEFTALIGN | TPM_BOTTOMALIGN, pt.x, pt.y, 0, app->hwnd, NULL);
    DestroyMenu(menu);
}

/* --- Scrollable Home Screen (NiroPDF v1.0.3 stacked cards + full reading progress) --- */

typedef struct HomeLayout {
    RECT card_welcome;
    RECT btn_open;
    RECT btn_continue;
    RECT btn_assoc_pdf;
    RECT btn_update;

    RECT card_sessions;
    RECT btn_new_session;
    RECT sess_row[NIRO_MAX_SESSIONS];
    RECT sess_play[NIRO_MAX_SESSIONS];
    RECT sess_edit[NIRO_MAX_SESSIONS];
    RECT sess_del[NIRO_MAX_SESSIONS];

    RECT card_recent;
    RECT btn_clear_hist;
    RECT rec_row[NIRO_MAX_HISTORY];
    RECT rec_del[NIRO_MAX_HISTORY];

    int content_h;
} HomeLayout;

static void compute_home_layout(const AppState *app, RECT vr, HomeLayout *hl) {
    memset(hl, 0, sizeof(*hl));
    int vw = vr.right - vr.left;
    int cw = spx(app, 740);
    if (cw > vw - spx(app, 48)) cw = vw - spx(app, 48);
    if (cw < spx(app, 360)) cw = spx(app, 360);
    int cx = vr.left + (vw - cw) / 2;
    int pad = spx(app, 20);
    int y = vr.top + spx(app, 24) - app->home_scroll_y;
    int y0 = y;

    /* 1. Welcome Card */
    int w_h = spx(app, 128);
    hl->card_welcome = (RECT){ cx, y, cx + cw, y + w_h };
    hl->btn_update = (RECT){ cx + cw - pad - spx(app, 152), y + pad, cx + cw - pad, y + pad + spx(app, 28) };
    hl->btn_assoc_pdf = (RECT){ hl->btn_update.left - spx(app, 8) - spx(app, 108), y + pad, hl->btn_update.left - spx(app, 8), y + pad + spx(app, 28) };
    int by = y + spx(app, 76);
    hl->btn_open = (RECT){ cx + pad, by, cx + pad + spx(app, 158), by + spx(app, 34) };
    if (app->recent_count > 0) {
        hl->btn_continue = (RECT){ cx + pad + spx(app, 170), by, cx + cw - pad, by + spx(app, 34) };
    }
    y += w_h + spx(app, 16);

    /* 2. Reading Sessions Card */
    int s_top = y;
    int s_hdr_h = spx(app, 44);
    int s_row_h = spx(app, 68);
    int s_body_h = (app->session_count == 0) ? spx(app, 50) : (app->session_count * s_row_h + (app->session_count - 1) * spx(app, 8));
    int s_h = s_hdr_h + s_body_h + pad;
    hl->card_sessions = (RECT){ cx, s_top, cx + cw, s_top + s_h };
    hl->btn_new_session = (RECT){ cx + cw - pad - spx(app, 120), s_top + spx(app, 12), cx + cw - pad, s_top + spx(app, 38) };

    int sy = s_top + s_hdr_h + spx(app, 4);
    for (int32_t i = 0; i < app->session_count; i++) {
        RECT r = { cx + pad, sy, cx + cw - pad, sy + s_row_h };
        hl->sess_row[i] = r;
        int bcy = r.top + (s_row_h - spx(app, 28)) / 2;
        hl->sess_del[i]  = (RECT){ r.right - spx(app, 36),  bcy, r.right - spx(app, 8),   bcy + spx(app, 28) };
        hl->sess_edit[i] = (RECT){ r.right - spx(app, 68),  bcy, r.right - spx(app, 40),  bcy + spx(app, 28) };
        hl->sess_play[i] = (RECT){ r.right - spx(app, 140), bcy, r.right - spx(app, 72),  bcy + spx(app, 28) };
        sy += s_row_h + spx(app, 8);
    }
    y += s_h + spx(app, 16);

    /* 3. Recent Documents Card */
    int r_top = y;
    int r_hdr_h = spx(app, 44);
    int r_row_h = spx(app, 62);
    int r_body_h = (app->recent_count == 0) ? spx(app, 50) : (app->recent_count * r_row_h + (app->recent_count - 1) * spx(app, 8));
    int r_h = r_hdr_h + r_body_h + pad;
    hl->card_recent = (RECT){ cx, r_top, cx + cw, r_top + r_h };
    if (app->recent_count > 0) {
        hl->btn_clear_hist = (RECT){ cx + cw - pad - spx(app, 124), r_top + spx(app, 12), cx + cw - pad, r_top + spx(app, 38) };
    }

    int ry = r_top + r_hdr_h + spx(app, 4);
    for (int32_t i = 0; i < app->recent_count; i++) {
        RECT r = { cx + pad, ry, cx + cw - pad, ry + r_row_h };
        hl->rec_row[i] = r;
        hl->rec_del[i] = (RECT){ r.right - spx(app, 34), r.top + spx(app, 10), r.right - spx(app, 10), r.top + spx(app, 34) };
        ry += r_row_h + spx(app, 8);
    }
    y += r_h + spx(app, 28);

    hl->content_h = (y - y0) + spx(app, 24);
}

static void home_hit_test(const AppState *app, int mx, int my, int *out_kind, int *out_idx) {
    *out_kind = HOME_HIT_NONE;
    *out_idx = -1;
    RECT vr; get_viewport_rect(app, &vr);
    POINT screen_pt = { mx, my };
    if (!PtInRect(&vr, screen_pt)) return;

    /* Compute layout in viewport-local coords (0,0,vw,vh) matching backbuffer rendering */
    RECT local_vr = { 0, 0, vr.right - vr.left, vr.bottom - vr.top };
    POINT pt = { mx - vr.left, my - vr.top };
    HomeLayout hl;
    compute_home_layout(app, local_vr, &hl);

    if (PtInRect(&hl.btn_open, pt)) { *out_kind = HOME_HIT_OPEN; return; }
    if (app->recent_count > 0 && PtInRect(&hl.btn_continue, pt)) { *out_kind = HOME_HIT_CONTINUE; return; }
    if (PtInRect(&hl.btn_assoc_pdf, pt)) { *out_kind = HOME_HIT_ASSOC_PDF; return; }
    if (PtInRect(&hl.btn_update, pt)) { *out_kind = HOME_HIT_UPDATE; return; }
    if (PtInRect(&hl.btn_new_session, pt)) { *out_kind = HOME_HIT_NEW_SESSION; return; }
    if (app->recent_count > 0 && PtInRect(&hl.btn_clear_hist, pt)) { *out_kind = HOME_HIT_CLEAR_HIST; return; }

    for (int32_t i = 0; i < app->session_count; i++) {
        if (PtInRect(&hl.sess_del[i], pt))  { *out_kind = HOME_HIT_SESS_DEL;  *out_idx = i; return; }
        if (PtInRect(&hl.sess_edit[i], pt)) { *out_kind = HOME_HIT_SESS_EDIT; *out_idx = i; return; }
        if (PtInRect(&hl.sess_play[i], pt)) { *out_kind = HOME_HIT_SESS_PLAY; *out_idx = i; return; }
    }
    for (int32_t i = 0; i < app->recent_count; i++) {
        if (PtInRect(&hl.rec_del[i], pt)) { *out_kind = HOME_HIT_RECENT_DEL;  *out_idx = i; return; }
        if (PtInRect(&hl.rec_row[i], pt)) { *out_kind = HOME_HIT_RECENT_CARD; *out_idx = i; return; }
    }
}

static void draw_progress_bar(HDC hdc, RECT bar_rc, double frac, COLORREF track_col, COLORREF fill_col) {
    if (frac < 0.0) frac = 0.0;
    if (frac > 1.0) frac = 1.0;
    HBRUSH tb = CreateSolidBrush(track_col);
    FillRect(hdc, &bar_rc, tb);
    DeleteObject(tb);
    int fw = (int)lround((double)(bar_rc.right - bar_rc.left) * frac);
    if (fw > 0) {
        RECT f = { bar_rc.left, bar_rc.top, bar_rc.left + fw, bar_rc.bottom };
        HBRUSH fb = CreateSolidBrush(fill_col);
        FillRect(hdc, &f, fb);
        DeleteObject(fb);
    }
}

static void paint_home_screen(AppState *app, HDC hdc, RECT vr) {
    ThemePalette pal = niro_get_palette(app->theme);
    HBRUSH bg = CreateSolidBrush(pal.viewport_bg);
    FillRect(hdc, &vr, bg);
    DeleteObject(bg);

    HomeLayout hl;
    compute_home_layout(app, vr, &hl);
    if (app->home_content_h != hl.content_h) {
        app->home_content_h = hl.content_h;
        update_scrollbars(app);
    }

    int saved_dc = SaveDC(hdc);
    IntersectClipRect(hdc, vr.left, vr.top, vr.right, vr.bottom);
    SetBkMode(hdc, TRANSPARENT);
    int pad = spx(app, 20);
    HFONT oldf = (HFONT)SelectObject(hdc, app->ui_font);

    /* 1. Welcome Card */
    draw_round_rect(hdc, hl.card_welcome, spx(app, 10), pal.card_bg, pal.border_line);
    SelectObject(hdc, app->title_font);
    RECT trc = { hl.card_welcome.left + pad, hl.card_welcome.top + spx(app, 14), hl.btn_assoc_pdf.left - spx(app, 12), hl.card_welcome.top + spx(app, 48) };
    SetTextColor(hdc, pal.text_primary);
    DrawTextW(hdc, L"NiroPDF", -1, &trc, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

    SelectObject(hdc, app->ui_font);
    RECT sub = { hl.card_welcome.left + pad, hl.card_welcome.top + spx(app, 46), hl.btn_assoc_pdf.left - spx(app, 12), hl.card_welcome.top + spx(app, 68) };
    SetTextColor(hdc, pal.text_secondary);
    wchar_t sub_txt[128];
    swprintf(sub_txt, 128, L"Lector nativo C puro + MuPDF stripped  ·  v%s Native C", NIRO_VERSION_STR);
    DrawTextW(hdc, sub_txt, -1, &sub, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);

    /* Associate .pdf button */
    bool ass_hov = (app->home_hover_kind == HOME_HIT_ASSOC_PDF);
    draw_round_rect(hdc, hl.btn_assoc_pdf, spx(app, 6), ass_hov ? pal.btn_hover : pal.surface_bg, ass_hov ? pal.btn_active_border : pal.border_line);
    SetTextColor(hdc, pal.text_primary);
    DrawTextW(hdc, L"Asociar .pdf", -1, &hl.btn_assoc_pdf, DT_CENTER | DT_VCENTER | DT_SINGLELINE);

    /* Update button */
    bool upd_hov = (app->home_hover_kind == HOME_HIT_UPDATE);
    draw_round_rect(hdc, hl.btn_update, spx(app, 6), upd_hov ? pal.btn_hover : pal.surface_bg, upd_hov ? pal.btn_active_border : pal.border_line);
    SetTextColor(hdc, pal.text_primary);
    DrawTextW(hdc, app->checking_update ? L"Comprobando..." : L"↻ Buscar actualizaciones", -1, &hl.btn_update, DT_CENTER | DT_VCENTER | DT_SINGLELINE);

    /* Primary action buttons */
    bool open_hov = (app->home_hover_kind == HOME_HIT_OPEN);
    draw_round_rect(hdc, hl.btn_open, spx(app, 6), open_hov ? pal.btn_hover : pal.btn_active_bg, pal.btn_active_border);
    SetTextColor(hdc, pal.btn_active_fg);
    SelectObject(hdc, app->ui_font_bold);
    DrawTextW(hdc, L"Abrir PDF (Ctrl+O)", -1, &hl.btn_open, DT_CENTER | DT_VCENTER | DT_SINGLELINE);

    if (app->recent_count > 0) {
        const HistoryEntry *top = &app->recent[0];
        bool chov = (app->home_hover_kind == HOME_HIT_CONTINUE);
        draw_round_rect(hdc, hl.btn_continue, spx(app, 6), chov ? pal.btn_hover : pal.surface_bg, chov ? pal.btn_active_border : pal.border_line);
        SetTextColor(hdc, pal.text_primary);
        const wchar_t *fn = wcsrchr(top->file_path, L'\\');
        fn = fn ? fn + 1 : top->file_path;
        int pct = (top->page_count > 0) ? (int)lround(((double)(top->last_page_index + 1) * 100.0) / (double)top->page_count) : 0;
        if (pct > 100) pct = 100;
        wchar_t label[MAX_PATH + 64];
        swprintf(label, MAX_PATH + 64, L"Continuar: %s  (Pág. %d / %d · %d%%)", fn, top->last_page_index + 1, top->page_count, pct);
        RECT ctxt = { hl.btn_continue.left + spx(app, 12), hl.btn_continue.top, hl.btn_continue.right - spx(app, 12), hl.btn_continue.bottom };
        SelectObject(hdc, app->ui_font);
        DrawTextW(hdc, label, -1, &ctxt, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
    }

    /* 2. Reading Sessions Card */
    draw_round_rect(hdc, hl.card_sessions, spx(app, 10), pal.card_bg, pal.border_line);
    SelectObject(hdc, app->ui_font_bold);
    RECT sh = { hl.card_sessions.left + pad, hl.card_sessions.top + spx(app, 12), hl.btn_new_session.left - spx(app, 10), hl.card_sessions.top + spx(app, 38) };
    SetTextColor(hdc, pal.text_primary);
    DrawTextW(hdc, L"Sesiones de lectura", -1, &sh, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

    bool nshov = (app->home_hover_kind == HOME_HIT_NEW_SESSION);
    draw_round_rect(hdc, hl.btn_new_session, spx(app, 6), nshov ? pal.btn_hover : pal.btn_active_bg, pal.btn_active_border);
    SetTextColor(hdc, pal.btn_active_fg);
    SelectObject(hdc, app->ui_font);
    DrawTextW(hdc, L"+ Nueva sesión", -1, &hl.btn_new_session, DT_CENTER | DT_VCENTER | DT_SINGLELINE);

    if (app->session_count == 0) {
        RECT emp = { hl.card_sessions.left + pad, hl.card_sessions.top + spx(app, 48), hl.card_sessions.right - pad, hl.card_sessions.bottom - pad };
        draw_round_rect(hdc, emp, spx(app, 6), pal.surface_bg, pal.border_line);
        SetTextColor(hdc, pal.text_secondary);
        DrawTextW(hdc, L"Sin sesiones aún — crea un plan diario con + Nueva sesión.", -1, &emp, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    } else {
        for (int32_t i = 0; i < app->session_count; i++) {
            const ReadingSessionPlan *s = &app->sessions[i];
            RECT r = hl.sess_row[i];
            bool act = (i == app->active_session_idx);
            int32_t today_s = session_effective_today_sec(s);
            bool done = (today_s >= s->target_minutes * 60);
            draw_round_rect(hdc, r, spx(app, 8), pal.surface_bg, act ? pal.btn_active_border : pal.border_line);

            int text_right = hl.sess_play[i].left - spx(app, 12);
            /* Title + status badge */
            SelectObject(hdc, app->ui_font_bold);
            const wchar_t *badge = done ? L"✓ Completada" : (act ? (app->session_running ? L"● En curso" : L"⏸ Pausada") : L"");
            int badge_w = badge[0] ? spx(app, 96) : 0;
            RECT snrc = { r.left + spx(app, 12), r.top + spx(app, 8), text_right - badge_w, r.top + spx(app, 26) };
            SetTextColor(hdc, pal.text_primary);
            DrawTextW(hdc, s->name, -1, &snrc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);

            if (badge[0]) {
                RECT brc = { text_right - badge_w + spx(app, 6), r.top + spx(app, 9), text_right, r.top + spx(app, 25) };
                draw_round_rect(hdc, brc, spx(app, 6), pal.btn_active_bg, pal.btn_active_border);
                SelectObject(hdc, app->ui_font);
                SetTextColor(hdc, pal.btn_active_fg);
                DrawTextW(hdc, badge, -1, &brc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
            }

            /* Linked file + daily/total progress */
            SelectObject(hdc, app->ui_font);
            const wchar_t *fn = s->file_path[0] ? wcsrchr(s->file_path, L'\\') : NULL;
            const wchar_t *pdf_lbl = s->file_path[0] ? (fn ? fn + 1 : s->file_path) : L"Cualquier PDF";
            wchar_t dur[32], tgt[32], tot[32], line2[256];
            session_format_duration(today_s, dur, 32);
            session_format_target(s->target_minutes, tgt, 32);
            if (s->total_seconds > 0) {
                session_format_duration(s->total_seconds, tot, 32);
                swprintf(line2, 256, L"%s  ·  Hoy: %s / %s  ·  Acumulado: %s", pdf_lbl, dur, tgt, tot);
            } else {
                swprintf(line2, 256, L"%s  ·  Hoy: %s / %s  ·  Sin tiempo acumulado aún", pdf_lbl, dur, tgt);
            }
            RECT s2rc = { r.left + spx(app, 12), r.top + spx(app, 28), text_right, r.top + spx(app, 48) };
            SetTextColor(hdc, pal.text_secondary);
            DrawTextW(hdc, line2, -1, &s2rc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);

            /* Progress bar */
            RECT pb = { r.left + spx(app, 12), r.bottom - spx(app, 11), text_right, r.bottom - spx(app, 6) };
            double frac = (double)today_s / fmax(1.0, (double)s->target_minutes * 60.0);
            draw_progress_bar(hdc, pb, frac, pal.border_line, pal.btn_active_border);

            /* Action buttons */
            bool ph = (app->home_hover_kind == HOME_HIT_SESS_PLAY && app->home_hover_idx == i);
            bool eh = (app->home_hover_kind == HOME_HIT_SESS_EDIT && app->home_hover_idx == i);
            bool dh = (app->home_hover_kind == HOME_HIT_SESS_DEL  && app->home_hover_idx == i);
            draw_round_rect(hdc, hl.sess_play[i], spx(app, 5), (act && app->session_running) ? pal.btn_active_bg : (ph ? pal.btn_hover : pal.card_bg), (act || ph) ? pal.btn_active_border : pal.border_line);
            SetTextColor(hdc, (act && app->session_running) ? pal.btn_active_fg : pal.text_primary);
            DrawTextW(hdc, (act && app->session_running) ? L"⏸ Pausa" : L"▶ Iniciar", -1, &hl.sess_play[i], DT_CENTER | DT_VCENTER | DT_SINGLELINE);
            draw_round_rect(hdc, hl.sess_edit[i], spx(app, 5), eh ? pal.btn_hover : pal.card_bg, eh ? pal.btn_active_border : pal.border_line);
            SetTextColor(hdc, pal.text_primary);
            DrawTextW(hdc, L"✎", -1, &hl.sess_edit[i], DT_CENTER | DT_VCENTER | DT_SINGLELINE);
            draw_round_rect(hdc, hl.sess_del[i], spx(app, 5), dh ? pal.btn_hover : pal.card_bg, dh ? pal.btn_active_border : pal.border_line);
            DrawTextW(hdc, L"✕", -1, &hl.sess_del[i], DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        }
    }

    /* 3. Recent Documents Card */
    draw_round_rect(hdc, hl.card_recent, spx(app, 10), pal.card_bg, pal.border_line);
    SelectObject(hdc, app->ui_font_bold);
    RECT rh = { hl.card_recent.left + pad, hl.card_recent.top + spx(app, 12), hl.card_recent.right - pad - spx(app, 130), hl.card_recent.top + spx(app, 38) };
    SetTextColor(hdc, pal.text_primary);
    DrawTextW(hdc, L"Documentos recientes", -1, &rh, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

    if (app->recent_count > 0) {
        bool ch = (app->home_hover_kind == HOME_HIT_CLEAR_HIST);
        draw_round_rect(hdc, hl.btn_clear_hist, spx(app, 6), ch ? pal.btn_hover : pal.surface_bg, ch ? pal.btn_active_border : pal.border_line);
        SelectObject(hdc, app->ui_font);
        SetTextColor(hdc, pal.text_secondary);
        DrawTextW(hdc, L"Limpiar historial", -1, &hl.btn_clear_hist, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    }

    if (app->recent_count == 0) {
        RECT emp = { hl.card_recent.left + pad, hl.card_recent.top + spx(app, 48), hl.card_recent.right - pad, hl.card_recent.bottom - pad };
        draw_round_rect(hdc, emp, spx(app, 6), pal.surface_bg, pal.border_line);
        SelectObject(hdc, app->ui_font);
        SetTextColor(hdc, pal.text_secondary);
        DrawTextW(hdc, L"Aún no has abierto ningún documento.", -1, &emp, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    } else {
        for (int32_t i = 0; i < app->recent_count; i++) {
            const HistoryEntry *e = &app->recent[i];
            RECT r = hl.rec_row[i];
            bool rhov = (app->home_hover_kind == HOME_HIT_RECENT_CARD && app->home_hover_idx == i);
            bool dhov = (app->home_hover_kind == HOME_HIT_RECENT_DEL  && app->home_hover_idx == i);
            draw_round_rect(hdc, r, spx(app, 8), rhov ? pal.btn_hover : pal.surface_bg, (rhov || dhov) ? pal.btn_active_border : pal.border_line);

            const wchar_t *sep = wcsrchr(e->file_path, L'\\');
            const wchar_t *fn = sep ? sep + 1 : e->file_path;
            wchar_t dir_only[MAX_PATH * 2] = {0};
            if (sep && sep > e->file_path) {
                size_t dl = (size_t)(sep - e->file_path);
                if (dl >= MAX_PATH * 2) dl = MAX_PATH * 2 - 1;
                wcsncpy_s(dir_only, MAX_PATH * 2, e->file_path, dl);
            }

            /* Progress pill + relative date on top-right before delete button */
            double frac = (e->page_count > 0) ? ((double)(e->last_page_index + 1) / (double)e->page_count) : 0.0;
            if (frac > 1.0) frac = 1.0;
            int pct = (int)lround(frac * 100.0);

            wchar_t pill[64];
            swprintf(pill, 64, L"Pág. %d / %d · %d%%", e->last_page_index + 1, e->page_count, pct);
            SelectObject(hdc, app->ui_font);
            SIZE psz = {0};
            GetTextExtentPoint32W(hdc, pill, (int)wcslen(pill), &psz);
            int pill_w = psz.cx + spx(app, 16);
            RECT pill_rc = { hl.rec_del[i].left - spx(app, 8) - pill_w, r.top + spx(app, 10), hl.rec_del[i].left - spx(app, 8), r.top + spx(app, 30) };
            draw_round_rect(hdc, pill_rc, spx(app, 6), pal.btn_active_bg, pal.btn_active_border);
            SetTextColor(hdc, pal.btn_active_fg);
            DrawTextW(hdc, pill, -1, &pill_rc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);

            /* Filename */
            SelectObject(hdc, app->ui_font_bold);
            RECT nrc = { r.left + spx(app, 12), r.top + spx(app, 8), pill_rc.left - spx(app, 10), r.top + spx(app, 28) };
            SetTextColor(hdc, pal.text_primary);
            DrawTextW(hdc, fn, -1, &nrc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);

            /* Relative date on second line right */
            SelectObject(hdc, app->ui_font);
            wchar_t rel[64] = {0};
            storage_format_relative_utc(e->last_opened_utc, rel, 64);
            int rel_w = rel[0] ? spx(app, 106) : 0;
            if (rel[0]) {
                RECT tr = { hl.rec_del[i].left - spx(app, 8) - rel_w, r.top + spx(app, 30), hl.rec_del[i].left - spx(app, 8), r.top + spx(app, 48) };
                SetTextColor(hdc, pal.text_secondary);
                DrawTextW(hdc, rel, -1, &tr, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
            }

            /* Folder path */
            RECT drc = { r.left + spx(app, 12), r.top + spx(app, 30), hl.rec_del[i].left - spx(app, 14) - rel_w, r.top + spx(app, 48) };
            SetTextColor(hdc, pal.text_secondary);
            DrawTextW(hdc, dir_only[0] ? dir_only : e->file_path, -1, &drc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);

            /* Remove button */
            draw_round_rect(hdc, hl.rec_del[i], spx(app, 5), dhov ? pal.btn_active_bg : pal.card_bg, dhov ? pal.btn_active_border : pal.border_line);
            SetTextColor(hdc, dhov ? pal.btn_active_fg : pal.text_secondary);
            DrawTextW(hdc, L"✕", -1, &hl.rec_del[i], DT_CENTER | DT_VCENTER | DT_SINGLELINE);

            /* Reading progress bar along bottom edge of card */
            RECT pb = { r.left + spx(app, 12), r.bottom - spx(app, 9), r.right - spx(app, 12), r.bottom - spx(app, 5) };
            draw_progress_bar(hdc, pb, frac, pal.border_line, pal.btn_active_border);
        }
    }

    SelectObject(hdc, oldf);
    RestoreDC(hdc, saved_dc);
}

static bool handle_home_click(AppState *app, int mx, int my) {
    int kind = HOME_HIT_NONE, idx = -1;
    home_hit_test(app, mx, my, &kind, &idx);
    switch (kind) {
        case HOME_HIT_OPEN:
            prompt_open_pdf(app);
            return true;
        case HOME_HIT_CONTINUE:
            if (app->recent_count > 0) open_pdf_path(app, app->recent[0].file_path);
            return true;
        case HOME_HIT_ASSOC_PDF: {
            wchar_t msg[512] = {0};
            if (ui_register_pdf_association(msg, 512)) {
                wchar_t full[640];
                swprintf(full, 640,
                    L"%s\n\n¿Deseas abrir la configuración de Aplicaciones predeterminadas de Windows para fijar NiroPDF como lector por defecto?",
                    msg);
                if (MessageBoxW(app->hwnd, full, NIRO_APP_NAME, MB_YESNO | MB_ICONINFORMATION) == IDYES) {
                    ShellExecuteW(app->hwnd, L"open", L"ms-settings:defaultapps", NULL, NULL, SW_SHOWNORMAL);
                }
            } else {
                MessageBoxW(app->hwnd, msg, NIRO_APP_NAME, MB_OK | MB_ICONWARNING);
            }
            return true;
        }
        case HOME_HIT_UPDATE:
            if (!app->checking_update) {
                app->checking_update = true;
                invalidate_viewport(app);
                updater_check_async(app->hwnd);
            }
            return true;
        case HOME_HIT_NEW_SESSION:
            create_new_session(app, false);
            return true;
        case HOME_HIT_SESS_PLAY:
            if (idx == app->active_session_idx) toggle_pause_session(app);
            else activate_session_index(app, idx, true);
            return true;
        case HOME_HIT_SESS_EDIT:
            edit_session_index(app, idx);
            return true;
        case HOME_HIT_SESS_DEL:
            delete_session_index(app, idx);
            return true;
        case HOME_HIT_CLEAR_HIST:
            if (MessageBoxW(app->hwnd, L"¿Seguro que deseas limpiar todo el historial de documentos recientes?", NIRO_APP_NAME, MB_YESNO | MB_ICONQUESTION) == IDYES) {
                storage_clear_history();
                refresh_recent(app);
                app->home_scroll_y = 0;
                invalidate_viewport(app);
            }
            return true;
        case HOME_HIT_RECENT_DEL:
            if (idx >= 0 && idx < app->recent_count) {
                storage_remove_history(app->recent[idx].file_path);
                refresh_recent(app);
                invalidate_viewport(app);
            }
            return true;
        case HOME_HIT_RECENT_CARD:
            if (idx >= 0 && idx < app->recent_count) {
                if (GetFileAttributesW(app->recent[idx].file_path) != INVALID_FILE_ATTRIBUTES)
                    open_pdf_path(app, app->recent[idx].file_path);
                else
                    MessageBoxW(app->hwnd, L"El archivo ya no existe.", NIRO_APP_NAME, MB_OK | MB_ICONINFORMATION);
            }
            return true;
        default:
            return false;
    }
}

static void paint_statusbar(AppState *app, HDC hdc) {
    int sth = status_h(app);
    if (sth <= 0) return;
    RECT rc; GetClientRect(app->hwnd, &rc);
    rc.top = rc.bottom - sth;
    ThemePalette pal = niro_get_palette(app->theme);

    HBRUSH bg = CreateSolidBrush(pal.surface_bg);
    FillRect(hdc, &rc, bg);
    DeleteObject(bg);

    HPEN pen = CreatePen(PS_SOLID, 1, pal.border_line);
    HPEN op = (HPEN)SelectObject(hdc, pen);
    MoveToEx(hdc, rc.left, rc.top, NULL); LineTo(hdc, rc.right, rc.top);
    SelectObject(hdc, op);
    DeleteObject(pen);

    /* Thin reading progress bar along top edge of status bar */
    if (has_doc(app) && app->viewport.page_count > 0) {
        double frac = (double)(app->current_page + 1) / (double)app->viewport.page_count;
        RECT pr = { rc.left, rc.top, rc.right, rc.top + spx(app, 2) };
        draw_progress_bar(hdc, pr, frac, pal.border_line, pal.btn_active_border);
    }

    int left_start = rc.left + spx(app, 8);
    if (has_doc(app)) {
        /* Draw rounded input box around bottom-left page edit */
        RECT er;
        GetWindowRect(app->edit_page, &er);
        MapWindowPoints(HWND_DESKTOP, app->hwnd, (LPPOINT)&er, 2);
        RECT box = { er.left - spx(app, 3), er.top - spx(app, 2), er.right + spx(app, 3), er.bottom + spx(app, 2) };
        ui_draw_input_box(hdc, box, pal, GetFocus() == app->edit_page, spx(app, 5));

        RECT nr;
        GetWindowRect(app->btn_next_page, &nr);
        MapWindowPoints(HWND_DESKTOP, app->hwnd, (LPPOINT)&nr, 2);
        left_start = nr.right + spx(app, 12);

        HPEN spen = CreatePen(PS_SOLID, 1, pal.border_line);
        HPEN sop = (HPEN)SelectObject(hdc, spen);
        MoveToEx(hdc, nr.right + spx(app, 6), rc.top + spx(app, 6), NULL);
        LineTo(hdc, nr.right + spx(app, 6), rc.bottom - spx(app, 6));
        SelectObject(hdc, sop);
        DeleteObject(spen);
    }

    size_t ws_kb = 0, priv_kb = 0;
    niro_get_process_memory_kb(&ws_kb, &priv_kb);

    wchar_t status[320];
    if (app->status_override[0]) {
        swprintf(status, 320, L"%s  |  RAM: %.1f MB (Priv %.1f MB)",
                 app->status_override, (double)ws_kb / 1024.0, (double)priv_kb / 1024.0);
    } else if (has_doc(app)) {
        float dw = 0.0f, dh = 0.0f;
        viewport_get_page_display_size(&app->viewport, app->current_page, &dw, &dh);
        int mm_w = (int)lround((double)dw * 25.4 / 72.0);
        int mm_h = (int)lround((double)dh * 25.4 / 72.0);
        double pct = app->viewport.page_count > 0 ? ((double)(app->current_page + 1) * 100.0) / (double)app->viewport.page_count : 0.0;
        int rot = ((app->rotation_steps % 4) + 4) % 4 * 90;
        if (rot != 0) {
            swprintf(status, 320,
                L"%d × %d mm  |  %.1f%%  |  %.0f%%  |  %d°  |  %s  |  RAM: %.1f MB (Priv %.1f MB)%s",
                mm_w, mm_h, pct, app->zoom * 100.0, rot,
                app->view_mode == VIEW_SINGLE_PAGE ? L"Individual" : L"Continuo",
                (double)ws_kb / 1024.0, (double)priv_kb / 1024.0,
                search_client_is_running(app->search) ? L"  |  Buscando..." : L"");
        } else {
            swprintf(status, 320,
                L"%d × %d mm  |  %.1f%%  |  %.0f%%  |  %s  |  RAM: %.1f MB (Priv %.1f MB)%s",
                mm_w, mm_h, pct, app->zoom * 100.0,
                app->view_mode == VIEW_SINGLE_PAGE ? L"Individual" : L"Continuo",
                (double)ws_kb / 1024.0, (double)priv_kb / 1024.0,
                search_client_is_running(app->search) ? L"  |  Buscando..." : L"");
        }
    } else {
        swprintf(status, 320,
            L"Listo — Pulsa Ctrl+O o arrastra un PDF  |  RAM: %.1f MB (Priv %.1f MB)",
            (double)ws_kb / 1024.0, (double)priv_kb / 1024.0);
    }

    SetBkMode(hdc, TRANSPARENT);
    HFONT oldf = (HFONT)SelectObject(hdc, app->ui_font);

    /* Right-side session timer / quick-start controls */
    int right_edge = rc.right - spx(app, 8);
    memset(&app->status_sess_rc, 0, sizeof(RECT));
    memset(&app->status_pause_rc, 0, sizeof(RECT));
    memset(&app->status_stop_rc, 0, sizeof(RECT));
    int left_limit = rc.right;

    if (app->active_session_idx >= 0 && app->active_session_idx < app->session_count) {
        ReadingSessionPlan *s = &app->sessions[app->active_session_idx];
        wchar_t dur[32], tgt[32], ttxt[160];
        int32_t today_s = session_effective_today_sec(s);
        session_format_duration(today_s, dur, 32);
        session_format_target(s->target_minutes, tgt, 32);
        bool done = (today_s >= s->target_minutes * 60);
        swprintf(ttxt, 160, L"%s %s  %s / %s", done ? L"✓" : (app->session_running ? L"●" : L"⏸"), s->name, dur, tgt);

        SIZE sz = {0};
        GetTextExtentPoint32W(hdc, ttxt, (int)wcslen(ttxt), &sz);
        int bw = spx(app, 24);
        int pill_top = rc.top + spx(app, 4);
        int pill_bot = rc.bottom - spx(app, 4);
        app->status_stop_rc  = (RECT){ right_edge - bw, pill_top, right_edge, pill_bot };
        right_edge -= (bw + spx(app, 3));
        app->status_pause_rc = (RECT){ right_edge - bw, pill_top, right_edge, pill_bot };
        right_edge -= (bw + spx(app, 5));
        app->status_sess_rc  = (RECT){ right_edge - sz.cx - spx(app, 14), pill_top, right_edge, pill_bot };
        left_limit = app->status_sess_rc.left - spx(app, 10);

        draw_round_rect(hdc, app->status_sess_rc, spx(app, 6), pal.btn_active_bg, pal.btn_active_border);
        SetTextColor(hdc, pal.btn_active_fg);
        DrawTextW(hdc, ttxt, -1, &app->status_sess_rc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        draw_round_rect(hdc, app->status_pause_rc, spx(app, 5), pal.card_bg, pal.border_line);
        SetTextColor(hdc, pal.text_primary);
        DrawTextW(hdc, app->session_running ? L"⏸" : L"▶", -1, &app->status_pause_rc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        draw_round_rect(hdc, app->status_stop_rc, spx(app, 5), pal.card_bg, pal.border_line);
        DrawTextW(hdc, L"■", -1, &app->status_stop_rc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    } else {
        int bw = spx(app, 86);
        app->status_sess_rc = (RECT){ right_edge - bw, rc.top + spx(app, 4), right_edge, rc.bottom - spx(app, 4) };
        left_limit = app->status_sess_rc.left - spx(app, 10);
        draw_round_rect(hdc, app->status_sess_rc, spx(app, 6), pal.card_bg, pal.border_line);
        SetTextColor(hdc, pal.text_primary);
        DrawTextW(hdc, L"⏱ Sesiones", -1, &app->status_sess_rc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    }

    RECT tr = { left_start, rc.top + spx(app, 2), left_limit, rc.bottom };
    SetTextColor(hdc, pal.text_secondary);
    DrawTextW(hdc, status, -1, &tr, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
    SelectObject(hdc, oldf);
}

static void draw_owner_button(AppState *app, const DRAWITEMSTRUCT *dis) {
    ThemePalette pal = niro_get_palette(app->theme);
    int id = (int)dis->CtlID;
    bool disabled = (dis->itemState & ODS_DISABLED) != 0;
    bool pressed  = (dis->itemState & ODS_SELECTED) != 0;
    bool hovered  = ui_is_button_hovered(dis->hwndItem);

    bool active =
        (id == IDC_BTN_SIDEBAR && has_doc(app) && sidebar_is_visible(app->sidebar)) ||
        (id == IDC_BTN_FIT_WIDTH && has_doc(app) && app->zoom_mode == ZOOM_FIT_WIDTH) ||
        (id == IDC_BTN_FIT_PAGE && has_doc(app) && app->zoom_mode == ZOOM_FIT_PAGE) ||
        (id == IDC_BTN_VIEW_MODE && has_doc(app) && app->view_mode == VIEW_CONTINUOUS) ||
        (id == IDC_BTN_SEARCH && app->search_bar_visible) ||
        (id == IDC_BTN_MATCH_CASE && app->search_match_case);

    wchar_t text[64] = {0};
    GetWindowTextW(dis->hwndItem, text, 64);
    ui_draw_styled_button(dis->hDC, dis->rcItem, text, app->ui_font, pal, pal.surface_bg,
                          hovered, pressed, active, disabled, false, spx(app, 6));
}

static HWND make_btn(HWND parent, const wchar_t *text, int id) {
    HWND b = CreateWindowW(L"BUTTON", text, WS_CHILD | WS_VISIBLE | BS_OWNERDRAW, 0, 0, 10, 10, parent, (HMENU)(INT_PTR)id, NULL, NULL);
    ui_subclass_hover_button(b);
    return b;
}

static LRESULT CALLBACK SearchOverlayProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    AppState *app = g_app;
    if (!app) return DefWindowProcW(hwnd, msg, wParam, lParam);

    switch (msg) {
        case WM_ERASEBKGND:
            return 1;

        case WM_PAINT: {
            PAINTSTRUCT ps;
            HDC hdc = BeginPaint(hwnd, &ps);
            RECT rc; GetClientRect(hwnd, &rc);
            ThemePalette pal = niro_get_palette(app->theme);

            HBRUSH bg = CreateSolidBrush(pal.card_bg);
            FillRect(hdc, &rc, bg);
            DeleteObject(bg);

            /* Outer rounded card border matching SetWindowRgn */
            HPEN bpen = CreatePen(PS_SOLID, 1, pal.border_line);
            HPEN op = (HPEN)SelectObject(hdc, bpen);
            SelectObject(hdc, GetStockObject(NULL_BRUSH));
            int r = spx(app, 12);
            RoundRect(hdc, 0, 0, rc.right, rc.bottom, r, r);
            SelectObject(hdc, op);
            DeleteObject(bpen);

            /* Rounded input box behind edit_search */
            RECT er;
            GetWindowRect(app->edit_search, &er);
            MapWindowPoints(HWND_DESKTOP, hwnd, (LPPOINT)&er, 2);
            RECT ibox = { spx(app, 8), spx(app, 7), er.right + spx(app, 6), rc.bottom - spx(app, 7) };
            ui_draw_input_box(hdc, ibox, pal, GetFocus() == app->edit_search, spx(app, 8));

            /* Vector magnifying glass icon inside left side of input box */
            HPEN ipen = CreatePen(PS_SOLID, 1, pal.text_secondary);
            HPEN oip = (HPEN)SelectObject(hdc, ipen);
            SelectObject(hdc, GetStockObject(NULL_BRUSH));
            int cx = spx(app, 19);
            int cy = rc.bottom / 2 - spx(app, 1);
            int rad = spx(app, 4);
            Ellipse(hdc, cx - rad, cy - rad, cx + rad + 1, cy + rad + 1);
            MoveToEx(hdc, cx + rad - 1, cy + rad - 1, NULL);
            LineTo(hdc, cx + rad + spx(app, 4), cy + rad + spx(app, 4));
            SelectObject(hdc, oip);
            DeleteObject(ipen);

            EndPaint(hwnd, &ps);
            return 0;
        }

        case WM_DRAWITEM: {
            const DRAWITEMSTRUCT *dis = (const DRAWITEMSTRUCT *)lParam;
            ThemePalette pal = niro_get_palette(app->theme);
            int id = (int)dis->CtlID;
            bool disabled = (dis->itemState & ODS_DISABLED) != 0;
            bool pressed  = (dis->itemState & ODS_SELECTED) != 0;
            bool hovered  = ui_is_button_hovered(dis->hwndItem);
            bool active   = (id == IDC_BTN_MATCH_CASE && app->search_match_case);
            wchar_t txt[16] = {0};
            GetWindowTextW(dis->hwndItem, txt, 16);
            ui_draw_styled_button(dis->hDC, dis->rcItem, txt, app->ui_font, pal, pal.card_bg,
                                  hovered, pressed, active, disabled, false, spx(app, 6));
            return TRUE;
        }

        case WM_CTLCOLOREDIT: {
            ThemePalette pal = niro_get_palette(app->theme);
            SetTextColor((HDC)wParam, pal.text_primary);
            SetBkColor((HDC)wParam, pal.input_bg);
            return (LRESULT)app->edit_bg_brush;
        }

        case WM_CTLCOLORSTATIC: {
            ThemePalette pal = niro_get_palette(app->theme);
            SetTextColor((HDC)wParam, pal.text_secondary);
            SetBkColor((HDC)wParam, pal.card_bg);
            return (LRESULT)app->card_bg_brush;
        }

        case WM_COMMAND: {
            int id = LOWORD(wParam);
            int code = HIWORD(wParam);
            if (id == IDC_EDIT_SEARCH) {
                if (code == EN_CHANGE) {
                    wchar_t q[256] = {0};
                    GetWindowTextW(app->edit_search, q, 256);
                    if (!q[0]) {
                        KillTimer(app->hwnd, IDT_SEARCH_DEBOUNCE);
                        app->search_debounce_pending = false;
                        search_client_clear(app->search);
                        app->active_match = -1;
                        app->jumped_to_first_match = false;
                        SetWindowTextW(app->lbl_match, L"");
                        invalidate_viewport(app);
                        invalidate_statusbar(app);
                    } else {
                        app->search_debounce_pending = true;
                        SetTimer(app->hwnd, IDT_SEARCH_DEBOUNCE, 260, NULL);
                    }
                    return 0;
                }
                if (code == EN_SETFOCUS || code == EN_KILLFOCUS) {
                    InvalidateRect(hwnd, NULL, FALSE);
                    return 0;
                }
            }
            return SendMessageW(app->hwnd, WM_COMMAND, wParam, lParam);
        }
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

static void show_page_context_menu(AppState *app, int screen_x, int screen_y) {
    if (!has_doc(app)) return;
    HMENU menu = CreatePopupMenu();
    if (app->sel.char_count > 0) {
        AppendMenuW(menu, MF_STRING, IDM_COPY_TEXT, L"Copiar texto seleccionado\tCtrl+C");
        AppendMenuW(menu, MF_SEPARATOR, 0, NULL);
    }
    wchar_t mark_lbl[128];
    swprintf(mark_lbl, 128, L"Marcar página %d como inicio de apéndice...\tCtrl+Shift+A", app->current_page + 1);
    AppendMenuW(menu, MF_STRING, IDM_AP_MARK, mark_lbl);
    if (app->appendix_count == 1) {
        wchar_t lbl[160];
        swprintf(lbl, 160, L"Abrir apéndice: %s (Pág. %d)", app->appendices[0].name, app->appendices[0].start_page_index + 1);
        AppendMenuW(menu, MF_STRING, IDM_AP_OPEN_BASE, lbl);
        AppendMenuW(menu, MF_STRING, IDM_AP_DEL_BASE, L"Eliminar apéndice");
    } else if (app->appendix_count > 1) {
        HMENU open_sub = CreatePopupMenu();
        HMENU del_sub  = CreatePopupMenu();
        for (int32_t i = 0; i < app->appendix_count; i++) {
            wchar_t lbl[160];
            swprintf(lbl, 160, L"%s (Pág. %d)", app->appendices[i].name, app->appendices[i].start_page_index + 1);
            AppendMenuW(open_sub, MF_STRING, IDM_AP_OPEN_BASE + i, lbl);
            AppendMenuW(del_sub, MF_STRING, IDM_AP_DEL_BASE + i, lbl);
        }
        AppendMenuW(menu, MF_POPUP, (UINT_PTR)open_sub, L"Abrir apéndice (ventana flotante)");
        AppendMenuW(menu, MF_POPUP, (UINT_PTR)del_sub, L"Eliminar apéndice");
    }
    AppendMenuW(menu, MF_SEPARATOR, 0, NULL);
    AppendMenuW(menu, MF_STRING | (app->view_mode == VIEW_SINGLE_PAGE ? MF_CHECKED : 0), IDM_MODE_SINGLE, L"Vista Individual (NiroPDF)\tCtrl+M");
    AppendMenuW(menu, MF_STRING | (app->view_mode == VIEW_CONTINUOUS ? MF_CHECKED : 0), IDM_MODE_CONT, L"Vista Continua Deslizante\tCtrl+M");
    AppendMenuW(menu, MF_SEPARATOR, 0, NULL);
    AppendMenuW(menu, MF_STRING | (app->zoom_mode == ZOOM_FIT_WIDTH ? MF_CHECKED : 0), IDM_FIT_WIDTH, L"Ajustar al ancho\tCtrl+2");
    AppendMenuW(menu, MF_STRING | (app->zoom_mode == ZOOM_FIT_PAGE ? MF_CHECKED : 0), IDM_FIT_PAGE, L"Ajustar página\tCtrl+0");
    AppendMenuW(menu, MF_SEPARATOR, 0, NULL);
    AppendMenuW(menu, MF_STRING, IDM_ROT_LEFT, L"Rotar izquierda\tCtrl+L");
    AppendMenuW(menu, MF_STRING, IDM_ROT_RIGHT, L"Rotar derecha\tCtrl+R");

    TrackPopupMenu(menu, TPM_RIGHTBUTTON, screen_x, screen_y, 0, app->hwnd, NULL);
    DestroyMenu(menu);
}

static LRESULT CALLBACK MainWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    AppState *app = g_app;
    if (!app) return DefWindowProcW(hwnd, msg, wParam, lParam);

    switch (msg) {
        case WM_CREATE: {
            app->hwnd = hwnd;
            HMODULE user32 = GetModuleHandleW(L"user32.dll");
            UINT dpi = 96;
            if (user32) {
                typedef UINT(WINAPI *GetDpiFn)(HWND);
                GetDpiFn fn = (GetDpiFn)GetProcAddress(user32, "GetDpiForWindow");
                if (fn) dpi = fn(hwnd);
            }
            app->dpi_scale = (double)dpi / 96.0;

            AppSettings settings;
            storage_load_settings(&settings);
            app->theme = settings.theme;
            app->default_view_mode = settings.view_mode; /* Defaults to VIEW_SINGLE_PAGE */
            app->view_mode = app->default_view_mode;
            app->zoom = 1.0;
            app->zoom_mode = ZOOM_FIT_WIDTH;
            app->active_match = -1;
            app->last_displayed_page = -1;
            app->sel.page_index = -1;

            app->ui_font = CreateFontW(-spx(app, 12), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
            app->ui_font_bold = CreateFontW(-spx(app, 12), 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
                DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
            app->title_font = CreateFontW(-spx(app, 26), 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
                DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
            app->edit_bg_brush = CreateSolidBrush(niro_get_palette(app->theme).input_bg);
            app->card_bg_brush = CreateSolidBrush(niro_get_palette(app->theme).card_bg);
            app->hover_tab_zone = -2;

            app->btn_sidebar    = make_btn(hwnd, L"☰ Panel", IDC_BTN_SIDEBAR);
            app->btn_open       = make_btn(hwnd, L"Abrir", IDC_BTN_OPEN);
            app->btn_prev_page  = make_btn(hwnd, L"◄", IDC_BTN_PREV_PAGE);
            app->edit_page      = CreateWindowExW(0, L"EDIT", L"", WS_CHILD | ES_NUMBER | ES_CENTER, 0, 0, 10, 10, hwnd, (HMENU)IDC_EDIT_PAGE, NULL, NULL);
            app->lbl_total      = CreateWindowW(L"STATIC", L"/ 0", WS_CHILD | SS_LEFT, 0, 0, 10, 10, hwnd, (HMENU)IDC_STATIC_TOTAL, NULL, NULL);
            app->btn_next_page  = make_btn(hwnd, L"►", IDC_BTN_NEXT_PAGE);
            app->btn_zoom_out   = make_btn(hwnd, L"−", IDC_BTN_ZOOM_OUT);
            app->btn_zoom_reset = make_btn(hwnd, L"100%", IDC_BTN_ZOOM_RESET);
            app->btn_zoom_in    = make_btn(hwnd, L"+", IDC_BTN_ZOOM_IN);
            app->btn_fit_width  = make_btn(hwnd, L"Ancho", IDC_BTN_FIT_WIDTH);
            app->btn_fit_page   = make_btn(hwnd, L"Página", IDC_BTN_FIT_PAGE);
            app->btn_rot_left   = make_btn(hwnd, L"⟲", IDC_BTN_ROT_LEFT);
            app->btn_rot_right  = make_btn(hwnd, L"⟳", IDC_BTN_ROT_RIGHT);
            app->btn_view_mode  = make_btn(hwnd, L"Individual", IDC_BTN_VIEW_MODE);
            app->btn_search     = make_btn(hwnd, L"Buscar", IDC_BTN_SEARCH);
            app->btn_theme      = make_btn(hwnd, L"Claro", IDC_BTN_THEME);
            app->btn_fullscreen = make_btn(hwnd, L"F11", IDC_BTN_FULLSCREEN);

            /* Floating top-right Search Overlay card */
            WNDCLASSEXW ovwc; memset(&ovwc, 0, sizeof(ovwc));
            ovwc.cbSize = sizeof(ovwc);
            ovwc.lpfnWndProc = SearchOverlayProc;
            ovwc.hInstance = GetModuleHandleW(NULL);
            ovwc.hCursor = LoadCursorW(NULL, IDC_ARROW);
            ovwc.lpszClassName = L"NiroSearchOverlay";
            RegisterClassExW(&ovwc);

            app->search_overlay = CreateWindowExW(
                0, L"NiroSearchOverlay", L"",
                WS_CHILD | WS_CLIPCHILDREN,
                0, 0, 10, 10, hwnd, NULL, GetModuleHandleW(NULL), NULL);
            app->edit_search      = CreateWindowExW(0, L"EDIT", L"", WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL, 0, 0, 10, 10, app->search_overlay, (HMENU)IDC_EDIT_SEARCH, NULL, NULL);
            app->lbl_match        = CreateWindowW(L"STATIC", L"", WS_CHILD | WS_VISIBLE | SS_RIGHT, 0, 0, 10, 10, app->search_overlay, (HMENU)IDC_STATIC_MATCH, NULL, NULL);
            app->btn_prev_match   = make_btn(app->search_overlay, L"▲", IDC_BTN_PREV_MATCH);
            app->btn_next_match   = make_btn(app->search_overlay, L"▼", IDC_BTN_NEXT_MATCH);
            app->btn_match_case   = make_btn(app->search_overlay, L"Aa", IDC_BTN_MATCH_CASE);
            app->btn_close_search = make_btn(app->search_overlay, L"✕", IDC_BTN_CLOSE_SCH);

            SendMessageW(app->edit_page, WM_SETFONT, (WPARAM)app->ui_font, TRUE);
            SendMessageW(app->lbl_total, WM_SETFONT, (WPARAM)app->ui_font, TRUE);
            SendMessageW(app->edit_search, WM_SETFONT, (WPARAM)app->ui_font, TRUE);
            SendMessageW(app->lbl_match, WM_SETFONT, (WPARAM)app->ui_font, TRUE);
            SendMessageW(app->edit_search, EM_SETCUEBANNER, FALSE, (LPARAM)L"Buscar en el documento...");

            /* Native tooltips with keyboard shortcuts */
            app->tooltip = ui_create_tooltip(hwnd);
            if (app->tooltip) {
                ui_add_tooltip(app->tooltip, app->btn_sidebar,    L"Panel lateral: índice y miniaturas (F12 / Ctrl+B)");
                ui_add_tooltip(app->tooltip, app->btn_open,       L"Abrir archivo PDF (Ctrl+O)");
                ui_add_tooltip(app->tooltip, app->btn_zoom_out,   L"Alejar zoom (Ctrl+-)");
                ui_add_tooltip(app->tooltip, app->btn_zoom_reset, L"Restablecer zoom 100% (Ctrl+1)");
                ui_add_tooltip(app->tooltip, app->btn_zoom_in,    L"Acercar zoom (Ctrl++)");
                ui_add_tooltip(app->tooltip, app->btn_fit_width,  L"Ajustar al ancho (Ctrl+2)");
                ui_add_tooltip(app->tooltip, app->btn_fit_page,   L"Ajustar página completa (Ctrl+0)");
                ui_add_tooltip(app->tooltip, app->btn_rot_left,   L"Rotar izquierda (Ctrl+L)");
                ui_add_tooltip(app->tooltip, app->btn_rot_right,  L"Rotar derecha (Ctrl+R)");
                ui_add_tooltip(app->tooltip, app->btn_view_mode,  L"Alternar vista Individual / Continua (Ctrl+M)");
                ui_add_tooltip(app->tooltip, app->btn_search,     L"Buscar en el documento (Ctrl+F)");
                ui_add_tooltip(app->tooltip, app->btn_theme,      L"Cambiar tema: Claro / Sepia / Oscuro (Ctrl+T)");
                ui_add_tooltip(app->tooltip, app->btn_fullscreen, L"Pantalla completa (F11)");
                ui_add_tooltip(app->tooltip, app->btn_prev_page,  L"Página anterior");
                ui_add_tooltip(app->tooltip, app->edit_page,      L"Ir a página (pulsa Enter)");
                ui_add_tooltip(app->tooltip, app->btn_next_page,  L"Página siguiente");
            }
            app->search_tooltip = ui_create_tooltip(app->search_overlay);
            if (app->search_tooltip) {
                ui_add_tooltip(app->search_tooltip, app->btn_prev_match,   L"Coincidencia anterior (Shift+F3)");
                ui_add_tooltip(app->search_tooltip, app->btn_next_match,   L"Siguiente coincidencia (F3)");
                ui_add_tooltip(app->search_tooltip, app->btn_match_case,   L"Distinguir mayúsculas y minúsculas");
                ui_add_tooltip(app->search_tooltip, app->btn_close_search, L"Cerrar búsqueda (Esc)");
            }

            app->engine = pdf_engine_create(NIRO_MUPDF_STORE_BYTES);
            app->search = search_client_create(hwnd);
            tabs_init(&app->tabs);
            app->sidebar = sidebar_create(hwnd, app->ui_font);
            sidebar_apply_theme(app->sidebar, app->theme);
            apply_dwm_titlebar_theme(hwnd, app->theme);

            refresh_recent(app);
            app->session_count = storage_load_sessions(app->sessions, NIRO_MAX_SESSIONS);
            app->active_session_idx = -1;
            DragAcceptFiles(hwnd, TRUE);
            SetTimer(hwnd, IDT_STATUS_MEM, 500, NULL);
            SetTimer(hwnd, IDT_THUMB_RENDER, 30, NULL);

            layout_controls(app);
            update_controls_state(app);
            return 0;
        }

        case WM_DRAWITEM:
            draw_owner_button(app, (const DRAWITEMSTRUCT *)lParam);
            return TRUE;

        case WM_CTLCOLORSTATIC: {
            HDC hdc = (HDC)wParam;
            ThemePalette pal = niro_get_palette(app->theme);
            SetTextColor(hdc, pal.text_secondary);
            SetBkColor(hdc, pal.surface_bg);
            static HBRUSH s_br = NULL;
            static COLORREF s_col = 0;
            if (!s_br || s_col != pal.surface_bg) {
                if (s_br) DeleteObject(s_br);
                s_col = pal.surface_bg;
                s_br = CreateSolidBrush(s_col);
            }
            return (LRESULT)s_br;
        }

        case WM_CTLCOLOREDIT: {
            HDC hdc = (HDC)wParam;
            ThemePalette pal = niro_get_palette(app->theme);
            SetTextColor(hdc, pal.text_primary);
            SetBkColor(hdc, pal.input_bg);
            return (LRESULT)app->edit_bg_brush;
        }

        case WM_SIZE:
            layout_controls(app);
            compute_effective_zoom(app);
            update_scrollbars(app);
            sync_page_box_and_title(app);
            invalidate_chrome(app);
            invalidate_viewport(app);
            invalidate_statusbar(app);
            return 0;

        case WM_ERASEBKGND:
            return 1;

        case WM_PAINT: {
            PAINTSTRUCT ps;
            HDC hdc = BeginPaint(hwnd, &ps);
            RECT rc; GetClientRect(hwnd, &rc);
            int w = rc.right - rc.left;
            ThemePalette pal = niro_get_palette(app->theme);

            if (!app->is_fullscreen) {
                paint_tabbar(app, hdc, w);

                int tbh = tabbar_h(app);
                int th = toolbar_h(app);
                RECT bar_rc = { 0, tbh, w, tbh + th };
                HBRUSH br = CreateSolidBrush(pal.surface_bg);
                FillRect(hdc, &bar_rc, br);
                DeleteObject(br);

                HPEN pen = CreatePen(PS_SOLID, 1, pal.border_line);
                HPEN op = (HPEN)SelectObject(hdc, pen);
                MoveToEx(hdc, 0, tbh + th - 1, NULL); LineTo(hdc, w, tbh + th - 1);
                /* Subtle vertical separators between toolbar groups */
                for (int si = 0; si < 4; si++) {
                    int sx = app->tb_sep_x[si];
                    MoveToEx(hdc, sx, tbh + spx(app, 9), NULL);
                    LineTo(hdc, sx, tbh + th - spx(app, 9));
                }
                SelectObject(hdc, op);
                DeleteObject(pen);

                /* Active document filename aligned right in toolbar */
                DocumentTab *tab = tabs_active(&app->tabs);
                if (tab && app->tb_title_x < w - spx(app, 80)) {
                    RECT tr = { app->tb_title_x, tbh, w - spx(app, 12), tbh + th };
                    SetBkMode(hdc, TRANSPARENT);
                    SetTextColor(hdc, pal.text_secondary);
                    HFONT of = (HFONT)SelectObject(hdc, app->ui_font);
                    DrawTextW(hdc, tab->file_name, -1, &tr, DT_RIGHT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
                    SelectObject(hdc, of);
                }
            }

            RECT vr; get_viewport_rect(app, &vr);
            int vw = vr.right - vr.left;
            int vh = vr.bottom - vr.top;

            if (!app->is_fullscreen && has_doc(app) && sidebar_is_visible(app->sidebar)) {
                int sw = sidebar_width(app->sidebar);
                RECT split = { sw, vr.top, sw + spx(app, SPLITTER_W), vr.bottom };
                HBRUSH sbr = CreateSolidBrush(pal.border_line);
                FillRect(hdc, &split, sbr);
                DeleteObject(sbr);
            }

            bool use_bb = ensure_viewport_backbuffer(app, hdc, vw, vh);
            HDC target_dc = use_bb ? app->vp_dc : hdc;
            int target_y  = use_bb ? 0 : vr.top;
            RECT home_rc  = use_bb ? (RECT){ 0, 0, vw, vh } : vr;

            if (!has_doc(app)) {
                paint_home_screen(app, target_dc, home_rc);
            } else {
                int32_t m_count = 0;
                const SearchMatch *matches = search_client_lock_matches(app->search, &m_count);

                POINT old_org = {0};
                if (!use_bb && vr.left > 0) SetViewportOrgEx(hdc, vr.left, 0, &old_org);

                if (app->view_mode == VIEW_SINGLE_PAGE) {
                    pdf_engine_paint_single_page(
                        app->engine, target_dc, target_y, vw, vh, &app->viewport,
                        app->current_page, app->scroll_x, app->scroll_y,
                        current_px_per_pt(app), app->theme,
                        matches, m_count, app->active_match, &app->sel);
                } else {
                    pdf_engine_paint_viewport(
                        app->engine, target_dc, target_y, vw, vh, &app->viewport,
                        app->scroll_x, app->scroll_y,
                        current_px_per_pt(app), app->theme,
                        app->is_thumb_tracking,
                        matches, m_count, app->active_match, &app->sel);
                }

                if (!use_bb && vr.left > 0) SetViewportOrgEx(hdc, old_org.x, old_org.y, NULL);
                search_client_unlock_matches(app->search);
            }

            if (use_bb) {
                /* Single atomic BitBlt eliminates visible top-to-bottom tearing */
                BitBlt(hdc, vr.left, vr.top, vw, vh, app->vp_dc, 0, 0, SRCCOPY);
                SetTimer(hwnd, IDT_FREE_BACKBUF, 1200, NULL);
            }

            paint_statusbar(app, hdc);
            EndPaint(hwnd, &ps);
            return 0;
        }

        case WM_LBUTTONDOWN: {
            int mx = (short)LOWORD(lParam);
            int my = (short)HIWORD(lParam);
            POINT pt = { mx, my };
            if (!app->is_fullscreen) {
                if (PtInRect(&app->status_pause_rc, pt)) { toggle_pause_session(app); return 0; }
                if (PtInRect(&app->status_stop_rc, pt))  { stop_active_session(app); return 0; }
                if (PtInRect(&app->status_sess_rc, pt))  { show_quick_sessions_menu(app); return 0; }
                if (hit_test_tabbar(app, mx, my, false)) return 0;
            }

            if (!app->is_fullscreen && has_doc(app) && sidebar_is_visible(app->sidebar)) {
                int sw = sidebar_width(app->sidebar);
                int spw = spx(app, SPLITTER_W);
                if (mx >= sw && mx <= sw + spw && my >= top_chrome_h(app)) {
                    app->is_dragging_splitter = true;
                    SetCapture(hwnd);
                    return 0;
                }
            }

            if (!has_doc(app)) {
                handle_home_click(app, mx, my);
                return 0;
            }

            RECT vr; get_viewport_rect(app, &vr);
            if (mx >= vr.left && mx < vr.right && my >= vr.top && my < vr.bottom) {
                SetFocus(hwnd);
                int vx = mx - vr.left;
                int vy = my - vr.top;
                app->mouse_down_pt.x = vx;
                app->mouse_down_pt.y = vy;

                int32_t pidx = -1;
                float px = 0, py = 0;
                if (pdf_engine_viewport_to_page_pt(
                        app->engine, &app->viewport, app->view_mode, app->current_page,
                        vr.right - vr.left, vr.bottom - vr.top,
                        app->scroll_x, app->scroll_y, current_px_per_pt(app),
                        vx, vy, &pidx, &px, &py))
                {
                    PdfLinkTarget lnk;
                    app->has_pending_link = pdf_engine_hit_test_link(app->engine, pidx, px, py, &lnk);
                    if (app->has_pending_link) app->pending_link = lnk;

                    int32_t cidx = pdf_engine_hit_test_char(app->engine, pidx, px, py, 12.0f);
                    clear_selection(app);
                    if (cidx >= 0) {
                        app->is_selecting_text = true;
                        app->sel_anchor_char = cidx;
                        app->sel_page_index = pidx;
                        SetCapture(hwnd);
                    }
                    invalidate_viewport(app);
                } else {
                    clear_selection(app);
                    invalidate_viewport(app);
                }
            }
            return 0;
        }

        case WM_LBUTTONDBLCLK: {
            if (!has_doc(app)) return 0;
            RECT vr; get_viewport_rect(app, &vr);
            int mx = (short)LOWORD(lParam);
            int my = (short)HIWORD(lParam);
            if (mx >= vr.left && mx < vr.right && my >= vr.top && my < vr.bottom) {
                int32_t pidx = -1;
                float px = 0, py = 0;
                if (pdf_engine_viewport_to_page_pt(
                        app->engine, &app->viewport, app->view_mode, app->current_page,
                        vr.right - vr.left, vr.bottom - vr.top,
                        app->scroll_x, app->scroll_y, current_px_per_pt(app),
                        mx - vr.left, my - vr.top, &pidx, &px, &py))
                {
                    int32_t cidx = pdf_engine_hit_test_char(app->engine, pidx, px, py, 10.0f);
                    int32_t ws = 0, wc = 0;
                    if (cidx >= 0 && pdf_engine_get_word_bounds(app->engine, pidx, cidx, &ws, &wc) && wc > 0) {
                        app->sel.page_index = pidx;
                        app->sel.start_char = ws;
                        app->sel.char_count = wc;
                        app->is_selecting_text = false;
                        app->has_pending_link = false;
                        invalidate_viewport(app);
                    }
                }
            }
            return 0;
        }

        case WM_MBUTTONDOWN: {
            int mx = (short)LOWORD(lParam);
            int my = (short)HIWORD(lParam);
            if (!app->is_fullscreen) hit_test_tabbar(app, mx, my, true);
            return 0;
        }

        case WM_MOUSELEAVE:
            app->tracking_mouse = false;
            if (app->hover_tab_zone != -2) {
                app->hover_tab_zone = -2;
                if (!app->is_fullscreen) {
                    RECT tr = { 0, 0, 4096, tabbar_h(app) };
                    InvalidateRect(hwnd, &tr, FALSE);
                }
            }
            if (app->home_hover_kind != HOME_HIT_NONE) {
                app->home_hover_kind = HOME_HIT_NONE;
                app->home_hover_idx = -1;
                if (!has_doc(app)) invalidate_viewport(app);
            }
            return 0;

        case WM_MOUSEMOVE: {
            int mx = (short)LOWORD(lParam);
            int my = (short)HIWORD(lParam);

            if (!app->tracking_mouse) {
                TRACKMOUSEEVENT tme;
                memset(&tme, 0, sizeof(tme));
                tme.cbSize = sizeof(tme);
                tme.dwFlags = TME_LEAVE;
                tme.hwndTrack = hwnd;
                TrackMouseEvent(&tme);
                app->tracking_mouse = true;
            }

            if (app->is_dragging_splitter) {
                sidebar_set_width(app->sidebar, mx);
                layout_controls(app);
                compute_effective_zoom(app);
                update_scrollbars(app);
                InvalidateRect(app->hwnd, NULL, FALSE);
                return 0;
            }

            if (!app->is_fullscreen) {
                int z = tabbar_zone_at(app, mx, my);
                if (z != app->hover_tab_zone) {
                    app->hover_tab_zone = z;
                    RECT rc; GetClientRect(hwnd, &rc);
                    RECT tr = { 0, 0, rc.right, tabbar_h(app) };
                    InvalidateRect(hwnd, &tr, FALSE);
                }
                if (z != -2) {
                    SetCursor(LoadCursorW(NULL, IDC_HAND));
                    return 0;
                }
            }

            if (!has_doc(app)) {
                int hk = HOME_HIT_NONE, hi = -1;
                home_hit_test(app, mx, my, &hk, &hi);
                if (hk != app->home_hover_kind || hi != app->home_hover_idx) {
                    app->home_hover_kind = hk;
                    app->home_hover_idx = hi;
                    invalidate_viewport(app);
                }
                SetCursor(LoadCursorW(NULL, hk != HOME_HIT_NONE ? IDC_HAND : IDC_ARROW));
                return 0;
            }

            if (!app->is_fullscreen && sidebar_is_visible(app->sidebar)) {
                int sw = sidebar_width(app->sidebar);
                if (mx >= sw && mx <= sw + spx(app, SPLITTER_W) && my >= top_chrome_h(app)) {
                    SetCursor(LoadCursorW(NULL, IDC_SIZEWE));
                    return 0;
                }
            }

            RECT vr; get_viewport_rect(app, &vr);
            if (app->is_selecting_text && (wParam & MK_LBUTTON)) {
                int vx = mx - vr.left;
                int vy = my - vr.top;
                int dx = vx - app->mouse_down_pt.x;
                int dy = vy - app->mouse_down_pt.y;
                if (dx * dx + dy * dy < 9) return 0;
                app->has_pending_link = false;

                int32_t pidx = -1;
                float px = 0, py = 0;
                if (pdf_engine_viewport_to_page_pt(
                        app->engine, &app->viewport, app->view_mode, app->current_page,
                        vr.right - vr.left, vr.bottom - vr.top,
                        app->scroll_x, app->scroll_y, current_px_per_pt(app),
                        vx, vy, &pidx, &px, &py) && pidx == app->sel_page_index)
                {
                    int32_t cidx = pdf_engine_hit_test_char(app->engine, pidx, px, py, 20.0f);
                    if (cidx >= 0) {
                        int32_t s = app->sel_anchor_char < cidx ? app->sel_anchor_char : cidx;
                        int32_t e = app->sel_anchor_char > cidx ? app->sel_anchor_char : cidx;
                        if (s != app->sel.start_char || (e - s + 1) != app->sel.char_count) {
                            app->sel.page_index = pidx;
                            app->sel.start_char = s;
                            app->sel.char_count = e - s + 1;
                            invalidate_viewport(app);
                        }
                    }
                }
                return 0;
            }

            /* Throttled hover hit-test (40 ms) */
            ULONGLONG now = GetTickCount64();
            if (now - app->last_hover_tick < 40) return 0;
            app->last_hover_tick = now;

            if (mx >= vr.left && mx < vr.right && my >= vr.top && my < vr.bottom) {
                int32_t pidx = -1;
                float px = 0, py = 0;
                if (pdf_engine_viewport_to_page_pt(
                        app->engine, &app->viewport, app->view_mode, app->current_page,
                        vr.right - vr.left, vr.bottom - vr.top,
                        app->scroll_x, app->scroll_y, current_px_per_pt(app),
                        mx - vr.left, my - vr.top, &pidx, &px, &py))
                {
                    PdfLinkTarget lnk;
                    if (pdf_engine_hit_test_link(app->engine, pidx, px, py, &lnk)) {
                        SetCursor(LoadCursorW(NULL, IDC_HAND));
                        if (lnk.is_internal)
                            swprintf(app->status_override, 256, L"Enlace interno → Página %d", lnk.target_page + 1);
                        else {
                            wchar_t *uw = niro_utf8_to_wide(lnk.uri);
                            swprintf(app->status_override, 256, L"Enlace externo → %s", uw ? uw : L"");
                            free(uw);
                        }
                        invalidate_statusbar(app);
                        return 0;
                    }
                    int32_t cidx = pdf_engine_hit_test_char(app->engine, pidx, px, py, 6.0f);
                    SetCursor(LoadCursorW(NULL, cidx >= 0 ? IDC_IBEAM : IDC_ARROW));
                    if (app->status_override[0]) {
                        app->status_override[0] = L'\0';
                        invalidate_statusbar(app);
                    }
                    return 0;
                }
            }
            SetCursor(LoadCursorW(NULL, IDC_ARROW));
            return 0;
        }

        case WM_LBUTTONUP: {
            if (app->is_dragging_splitter) {
                app->is_dragging_splitter = false;
                ReleaseCapture();
                return 0;
            }
            if (app->is_selecting_text) {
                app->is_selecting_text = false;
                ReleaseCapture();
            }
            if (app->has_pending_link) {
                RECT vr; get_viewport_rect(app, &vr);
                int vx = (short)LOWORD(lParam) - vr.left;
                int vy = (short)HIWORD(lParam) - vr.top;
                int dx = vx - app->mouse_down_pt.x;
                int dy = vy - app->mouse_down_pt.y;
                PdfLinkTarget lnk = app->pending_link;
                app->has_pending_link = false;
                if (dx * dx + dy * dy <= 16) {
                    if (lnk.is_internal) {
                        go_to_page(app, lnk.target_page, false, true);
                    } else if (lnk.uri[0]) {
                        wchar_t *uw = niro_utf8_to_wide(lnk.uri);
                        if (uw) {
                            ShellExecuteW(hwnd, L"open", uw, NULL, NULL, SW_SHOWNORMAL);
                            free(uw);
                        }
                    }
                }
            }
            return 0;
        }

        case WM_RBUTTONUP: {
            int mx = (short)LOWORD(lParam);
            int my = (short)HIWORD(lParam);
            RECT vr; get_viewport_rect(app, &vr);
            if (has_doc(app) && mx >= vr.left && mx < vr.right && my >= vr.top && my < vr.bottom) {
                POINT pt = { mx, my };
                ClientToScreen(hwnd, &pt);
                show_page_context_menu(app, pt.x, pt.y);
                return 0;
            }
            break;
        }

        case WM_XBUTTONDOWN: {
            if (has_doc(app)) {
                WORD btn = GET_XBUTTON_WPARAM(wParam);
                if (btn == XBUTTON1) { navigate_jump_history(app, true); return TRUE; }
                if (btn == XBUTTON2) { navigate_jump_history(app, false); return TRUE; }
            }
            break;
        }

        case WM_VSCROLL: {
            if (!has_doc(app)) {
                int vw = 0, vh = 0; get_viewport_size(app, &vw, &vh);
                SCROLLINFO si; memset(&si, 0, sizeof(si)); si.cbSize = sizeof(si); si.fMask = SIF_ALL;
                GetScrollInfo(hwnd, SB_VERT, &si);
                switch (LOWORD(wParam)) {
                    case SB_LINEUP:   app->home_scroll_y -= spx(app, 48); break;
                    case SB_LINEDOWN: app->home_scroll_y += spx(app, 48); break;
                    case SB_PAGEUP:   app->home_scroll_y -= (int)((double)vh * 0.85); break;
                    case SB_PAGEDOWN: app->home_scroll_y += (int)((double)vh * 0.85); break;
                    case SB_THUMBTRACK:
                    case SB_THUMBPOSITION: app->home_scroll_y = si.nTrackPos; break;
                    default: return 0;
                }
                update_scrollbars(app);
                invalidate_viewport(app);
                return 0;
            }
            int vw = 0, vh = 0; get_viewport_size(app, &vw, &vh);
            double ppp = current_px_per_pt(app);
            double total_h = (app->view_mode == VIEW_SINGLE_PAGE)
                ? 0.0 : viewport_total_height_px(&app->viewport, ppp);
            if (app->view_mode == VIEW_SINGLE_PAGE) {
                pdf_engine_single_page_layout(&app->viewport, app->current_page, vw, vh, ppp, 24.0, 0, 0,
                                              NULL, NULL, NULL, NULL, NULL, &total_h);
            }
            const double MAX_SI = 100000000.0;

            SCROLLINFO si; memset(&si, 0, sizeof(si)); si.cbSize = sizeof(si); si.fMask = SIF_ALL;
            GetScrollInfo(hwnd, SB_VERT, &si);

            double new_y = app->scroll_y;
            switch (LOWORD(wParam)) {
                case SB_LINEUP:   new_y -= 60.0 * app->dpi_scale; break;
                case SB_LINEDOWN: new_y += 60.0 * app->dpi_scale; break;
                case SB_PAGEUP:   new_y -= (double)vh * 0.9; break;
                case SB_PAGEDOWN: new_y += (double)vh * 0.9; break;
                case SB_TOP:      new_y = 0.0; break;
                case SB_BOTTOM:   new_y = total_h; break;
                case SB_THUMBTRACK:
                    new_y = (total_h > MAX_SI) ? ((double)si.nTrackPos * (total_h / MAX_SI)) : (double)si.nTrackPos;
                    if (app->view_mode == VIEW_CONTINUOUS) {
                        app->is_thumb_tracking = true;
                        KillTimer(hwnd, IDT_DEFERRED_PAINT);
                        SetTimer(hwnd, IDT_DEFERRED_PAINT, 45, NULL);
                    }
                    break;
                case SB_THUMBPOSITION:
                case SB_ENDSCROLL:
                    if (app->is_thumb_tracking) {
                        app->is_thumb_tracking = false;
                        KillTimer(hwnd, IDT_DEFERRED_PAINT);
                        invalidate_viewport(app);
                    }
                    break;
                default: return 0;
            }
            app->scroll_y = new_y;
            update_scrollbars(app);
            sync_page_box_and_title(app);
            invalidate_viewport(app);
            invalidate_statusbar(app);
            return 0;
        }

        case WM_HSCROLL: {
            if (!has_doc(app)) return 0;
            int vw = 0, vh = 0; get_viewport_size(app, &vw, &vh);
            SCROLLINFO si; memset(&si, 0, sizeof(si)); si.cbSize = sizeof(si); si.fMask = SIF_ALL;
            GetScrollInfo(hwnd, SB_HORZ, &si);
            double new_x = app->scroll_x;
            switch (LOWORD(wParam)) {
                case SB_LINELEFT:      new_x -= 48.0 * app->dpi_scale; break;
                case SB_LINERIGHT:     new_x += 48.0 * app->dpi_scale; break;
                case SB_PAGELEFT:      new_x -= (double)vw * 0.8; break;
                case SB_PAGERIGHT:     new_x += (double)vw * 0.8; break;
                case SB_THUMBTRACK:
                case SB_THUMBPOSITION: new_x = (double)si.nTrackPos; break;
                default: return 0;
            }
            app->scroll_x = new_x;
            update_scrollbars(app);
            invalidate_viewport(app);
            return 0;
        }

        case WM_MOUSEWHEEL: {
            short delta = GET_WHEEL_DELTA_WPARAM(wParam);
            if (!has_doc(app)) {
                app->home_scroll_y -= (int)lround((double)delta * 0.7 * app->dpi_scale);
                update_scrollbars(app);
                invalidate_viewport(app);
                return 0;
            }
            if (GET_KEYSTATE_WPARAM(wParam) & MK_CONTROL) {
                set_manual_zoom(app, app->zoom * (delta > 0 ? 1.15 : (1.0 / 1.15)));
                return 0;
            }

            if (app->view_mode == VIEW_SINGLE_PAGE) {
                int vw = 0, vh = 0; get_viewport_size(app, &vw, &vh);
                double th = 0.0;
                pdf_engine_single_page_layout(&app->viewport, app->current_page, vw, vh, current_px_per_pt(app), 24.0, 0, 0,
                                              NULL, NULL, NULL, NULL, NULL, &th);
                double max_y = fmax(0.0, th - (double)vh);
                if (delta < 0 && app->scroll_y >= max_y - 1.0) {
                    if (app->current_page < app->viewport.page_count - 1)
                        go_to_page(app, app->current_page + 1, false, false);
                    return 0;
                }
                if (delta > 0 && app->scroll_y <= 1.0) {
                    if (app->current_page > 0)
                        go_to_page(app, app->current_page - 1, true, false);
                    return 0;
                }
            }

            app->scroll_y -= (double)delta * 0.9 * app->dpi_scale;
            update_scrollbars(app);
            sync_page_box_and_title(app);
            invalidate_viewport(app);
            invalidate_statusbar(app);
            return 0;
        }

        case WM_TIMER:
            if (wParam == IDT_DEFERRED_PAINT) {
                KillTimer(hwnd, IDT_DEFERRED_PAINT);
                app->is_thumb_tracking = false;
                invalidate_viewport(app);
            } else if (wParam == IDT_STATUS_MEM) {
                invalidate_statusbar(app);
            } else if (wParam == IDT_THUMB_RENDER) {
                sidebar_on_thumb_timer(app->sidebar, app->engine, app->theme);
            } else if (wParam == IDT_SAVE_HISTORY) {
                KillTimer(hwnd, IDT_SAVE_HISTORY);
                save_current_history(app);
            } else if (wParam == IDT_SESSION_TICK) {
                if (app->active_session_idx >= 0 && app->active_session_idx < app->session_count && app->session_running) {
                    session_add_second(&app->sessions[app->active_session_idx]);
                    app->unsaved_session_sec++;
                    if (app->unsaved_session_sec >= 30) {
                        app->unsaved_session_sec = 0;
                        storage_save_sessions(app->sessions, app->session_count);
                    }
                    invalidate_statusbar(app);
                    if (!has_doc(app)) invalidate_viewport(app);
                } else {
                    KillTimer(hwnd, IDT_SESSION_TICK);
                }
            } else if (wParam == IDT_SEARCH_DEBOUNCE) {
                KillTimer(hwnd, IDT_SEARCH_DEBOUNCE);
                app->search_debounce_pending = false;
                if (app->search_bar_visible && has_doc(app)) {
                    execute_search(app);
                }
            } else if (wParam == IDT_FREE_BACKBUF) {
                KillTimer(hwnd, IDT_FREE_BACKBUF);
                free_viewport_backbuffer(app);
                EmptyWorkingSet(GetCurrentProcess());
            }
            return 0;

        case WM_COMMAND: {
            int id = LOWORD(wParam);
            int code = HIWORD(wParam);
            if (id == IDC_EDIT_PAGE && (code == EN_SETFOCUS || code == EN_KILLFOCUS)) {
                invalidate_statusbar(app);
                return 0;
            }
            switch (id) {
                case IDC_BTN_SIDEBAR:
                    if (has_doc(app)) {
                        sidebar_set_visible(app->sidebar, !sidebar_is_visible(app->sidebar), app->engine, app->viewport.page_count, app->current_page);
                        layout_controls(app);
                        compute_effective_zoom(app);
                        update_scrollbars(app);
                        update_controls_state(app);
                        InvalidateRect(hwnd, NULL, FALSE);
                    }
                    break;
                case IDC_BTN_OPEN:       prompt_open_pdf(app); break;
                case IDC_BTN_PREV_PAGE:  go_to_page(app, app->current_page - 1, false, false); break;
                case IDC_BTN_NEXT_PAGE:  go_to_page(app, app->current_page + 1, false, false); break;
                case IDC_BTN_ZOOM_OUT:   set_manual_zoom(app, app->zoom / 1.15); break;
                case IDC_BTN_ZOOM_RESET: set_manual_zoom(app, 1.0); break;
                case IDC_BTN_ZOOM_IN:    set_manual_zoom(app, app->zoom * 1.15); break;
                case IDC_BTN_FIT_WIDTH:
                case IDM_FIT_WIDTH:      set_zoom_mode(app, ZOOM_FIT_WIDTH); break;
                case IDC_BTN_FIT_PAGE:
                case IDM_FIT_PAGE:       set_zoom_mode(app, ZOOM_FIT_PAGE); break;
                case IDC_BTN_ROT_LEFT:
                case IDM_ROT_LEFT:       rotate_by(app, -1); break;
                case IDC_BTN_ROT_RIGHT:
                case IDM_ROT_RIGHT:      rotate_by(app, 1); break;
                case IDC_BTN_VIEW_MODE:  set_view_mode(app, app->view_mode == VIEW_SINGLE_PAGE ? VIEW_CONTINUOUS : VIEW_SINGLE_PAGE); break;
                case IDM_MODE_SINGLE:    set_view_mode(app, VIEW_SINGLE_PAGE); break;
                case IDM_MODE_CONT:      set_view_mode(app, VIEW_CONTINUOUS); break;
                case IDC_BTN_SEARCH:     toggle_search_bar(app, !app->search_bar_visible); break;
                case IDC_BTN_CLOSE_SCH:  toggle_search_bar(app, false); break;
                case IDC_BTN_PREV_MATCH: jump_to_match(app, app->active_match - 1); break;
                case IDC_BTN_NEXT_MATCH: jump_to_match(app, app->active_match + 1); break;
                case IDC_BTN_MATCH_CASE:
                    app->search_match_case = !app->search_match_case;
                    InvalidateRect(app->btn_match_case, NULL, FALSE);
                    if (app->search_bar_visible) execute_search(app);
                    break;
                case IDC_BTN_THEME:      cycle_theme(app); break;
                case IDC_BTN_FULLSCREEN: toggle_fullscreen(app); break;
                case IDM_COPY_TEXT:      copy_selected_text(app); break;
                case IDM_AP_MARK:        mark_current_page_as_appendix(app); break;
                case IDM_SESS_NEW:       create_new_session(app, true); break;
                default:
                    if (id >= IDM_AP_OPEN_BASE && id < IDM_AP_OPEN_BASE + NIRO_MAX_APPENDICES)
                        open_appendix_index(app, id - IDM_AP_OPEN_BASE);
                    else if (id >= IDM_AP_DEL_BASE && id < IDM_AP_DEL_BASE + NIRO_MAX_APPENDICES)
                        remove_appendix_index(app, id - IDM_AP_DEL_BASE);
                    else if (id >= IDM_SESS_START_BASE && id < IDM_SESS_START_BASE + NIRO_MAX_SESSIONS)
                        activate_session_index(app, id - IDM_SESS_START_BASE, true);
                    break;
            }
            return 0;
        }

        case WM_DROPFILES: {
            HDROP drop = (HDROP)wParam;
            UINT count = DragQueryFileW(drop, 0xFFFFFFFF, NULL, 0);
            for (UINT i = 0; i < count; i++) {
                wchar_t path[MAX_PATH * 2];
                if (DragQueryFileW(drop, i, path, MAX_PATH * 2) > 0) {
                    size_t len = wcslen(path);
                    if (len > 4 && _wcsicmp(path + len - 4, L".pdf") == 0)
                        open_pdf_path(app, path);
                }
            }
            DragFinish(drop);
            return 0;
        }

        case WM_APP_SIDEBAR_GOTO:
            go_to_page(app, (int32_t)wParam, false, true);
            return 0;

        case WM_APP_SEARCH_PROGRESS:
            update_search_label(app);
            if (!app->jumped_to_first_match && search_client_match_count(app->search) > 0) {
                app->jumped_to_first_match = true;
                jump_to_match(app, 0);
            }
            return 0;

        case WM_APP_SEARCH_DONE:
            update_search_label(app);
            if (!app->jumped_to_first_match && search_client_match_count(app->search) > 0) {
                app->jumped_to_first_match = true;
                jump_to_match(app, 0);
            }
            invalidate_statusbar(app);
            invalidate_viewport(app);
            return 0;

        case WM_APP_UPDATE_RESULT: {
            UpdateCheckResult *res = (UpdateCheckResult *)lParam;
            app->checking_update = false;
            if (!has_doc(app)) invalidate_viewport(app);
            if (res) {
                if (!res->ok) {
                    MessageBoxW(hwnd, res->error_msg[0] ? res->error_msg : L"No se pudo comprobar actualizaciones.", NIRO_APP_NAME, MB_OK | MB_ICONWARNING);
                } else if (res->has_update) {
                    wchar_t msgbuf[512];
                    swprintf(msgbuf, 512,
                        L"Hay una nueva versión disponible: %s\n(Actual: v%s Native C)\n\n¿Deseas abrir la página de descargas?",
                        res->latest_tag, NIRO_VERSION_STR);
                    if (MessageBoxW(hwnd, msgbuf, NIRO_APP_NAME, MB_YESNO | MB_ICONINFORMATION) == IDYES) {
                        ShellExecuteW(hwnd, L"open", res->release_url, NULL, NULL, SW_SHOWNORMAL);
                    }
                } else {
                    wchar_t msgbuf[256];
                    swprintf(msgbuf, 256, L"Ya tienes la última versión disponible (v%s Native C).", NIRO_VERSION_STR);
                    MessageBoxW(hwnd, msgbuf, NIRO_APP_NAME, MB_OK | MB_ICONINFORMATION);
                }
                free(res);
            }
            return 0;
        }

        case WM_COPYDATA: {
            const COPYDATASTRUCT *cds = (const COPYDATASTRUCT *)lParam;
            if (cds && cds->dwData == NIRO_COPYDATA_OPEN_PDF && cds->lpData && cds->cbData >= sizeof(wchar_t)) {
                wchar_t incoming[MAX_PATH * 2] = {0};
                size_t copy_bytes = cds->cbData;
                size_t max_bytes = sizeof(incoming) - sizeof(wchar_t);
                if (copy_bytes > max_bytes) copy_bytes = max_bytes;
                memcpy(incoming, cds->lpData, copy_bytes);
                incoming[MAX_PATH * 2 - 1] = L'\0';
                if (IsIconic(hwnd)) ShowWindow(hwnd, SW_RESTORE);
                SetForegroundWindow(hwnd);
                if (incoming[0] && GetFileAttributesW(incoming) != INVALID_FILE_ATTRIBUTES) {
                    open_pdf_path(app, incoming);
                }
                return TRUE;
            }
            return FALSE;
        }

        case WM_DESTROY:
            KillTimer(hwnd, IDT_DEFERRED_PAINT);
            KillTimer(hwnd, IDT_STATUS_MEM);
            KillTimer(hwnd, IDT_THUMB_RENDER);
            KillTimer(hwnd, IDT_SAVE_HISTORY);
            KillTimer(hwnd, IDT_SESSION_TICK);
            KillTimer(hwnd, IDT_SEARCH_DEBOUNCE);
            KillTimer(hwnd, IDT_FREE_BACKBUF);
            storage_save_sessions(app->sessions, app->session_count);
            save_active_tab_state(app);
            save_open_tabs_session(app);
            free_viewport_backbuffer(app);
            if (app->appendix_win) { appendix_win_close(app->appendix_win); app->appendix_win = NULL; }
            search_client_destroy(app->search);
            app->search = NULL;
            sidebar_destroy(app->sidebar);
            app->sidebar = NULL;
            pdf_engine_destroy(app->engine);
            app->engine = NULL;
            viewport_free(&app->viewport);
            tabs_free(&app->tabs);
            if (app->edit_bg_brush) DeleteObject(app->edit_bg_brush);
            if (app->card_bg_brush) DeleteObject(app->card_bg_brush);
            if (app->ui_font) DeleteObject(app->ui_font);
            if (app->ui_font_bold) DeleteObject(app->ui_font_bold);
            if (app->title_font) DeleteObject(app->title_font);
            PostQuitMessage(0);
            return 0;
    }

    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

/* --- Reproducible benchmark (--bench <pdf> <query> [out_file]) --- */

static int run_benchmark(const wchar_t *pdf_path, const wchar_t *query_w, const wchar_t *out_path) {
    HANDLE h_file = INVALID_HANDLE_VALUE;
    if (out_path && *out_path) {
        h_file = CreateFileW(out_path, GENERIC_WRITE, FILE_SHARE_READ, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    }
    AttachConsole(ATTACH_PARENT_PROCESS);
    HANDLE h_out = GetStdHandle(STD_OUTPUT_HANDLE);
    char line[512];
    DWORD wr = 0;

#define BENCH_LOG(...) do { \
    int _n = snprintf(line, sizeof(line), __VA_ARGS__); \
    if (_n > 0) { \
        if (h_file != INVALID_HANDLE_VALUE) WriteFile(h_file, line, (DWORD)_n, &wr, NULL); \
        else if (h_out && h_out != INVALID_HANDLE_VALUE) WriteFile(h_out, line, (DWORD)_n, &wr, NULL); \
    } \
} while (0)

    size_t ws0 = 0, priv0 = 0;
    niro_get_process_memory_kb(&ws0, &priv0);

    PdfEngineState *eng = pdf_engine_create(NIRO_MUPDF_STORE_BYTES);
    if (!eng) { BENCH_LOG("ERROR: pdf_engine_create failed\n"); return 1; }

    double t0 = niro_now_ms();
    int32_t page_count = 0;
    float p0w = 0, p0h = 0;
    wchar_t err[256] = {0};
    if (!pdf_engine_open(eng, pdf_path, &page_count, &p0w, &p0h, err, 256)) {
        BENCH_LOG("ERROR: open failed\n");
        pdf_engine_destroy(eng);
        return 1;
    }
    ViewportLayout vp;
    viewport_init(&vp, page_count, p0w, p0h);
    double open_ms = niro_now_ms() - t0;

    double ol_start = niro_now_ms();
    PdfOutlineNode *ol = pdf_engine_load_outline(eng);
    double ol_ms = niro_now_ms() - ol_start;
    int ol_nodes = 0;
    if (ol) {
        PdfOutlineNode *stack[256];
        int top = 0;
        stack[top++] = ol;
        while (top > 0) {
            PdfOutlineNode *n = stack[--top];
            while (n) {
                ol_nodes++;
                if (n->first_child && top < 256) stack[top++] = n->first_child;
                n = n->next_sibling;
            }
        }
        pdf_engine_free_outline(ol);
    }

    size_t mu_open_live = 0, mu_open_peak = 0;
    pdf_engine_get_mupdf_mem(eng, &mu_open_live, &mu_open_peak);
    float p2027_w = 0, p2027_h = 0;
    if (page_count > 2026) pdf_engine_get_page_size(eng, 2026, &p2027_w, &p2027_h);

    size_t ws_open = 0, priv_open = 0;
    niro_get_process_memory_kb(&ws_open, &priv_open);

    HDC screen_dc = GetDC(NULL);
    int view_w = 1024, view_h = 768;
    HDC mem_dc = CreateCompatibleDC(screen_dc);
    HBITMAP mem_bmp = CreateCompatibleBitmap(screen_dc, view_w, view_h);
    SelectObject(mem_dc, mem_bmp);

    double ppp = 96.0 / 72.0;
    int32_t deep_page = page_count > 2500 ? 2500 : page_count - 1;

    double sp1_start = niro_now_ms();
    pdf_engine_paint_single_page(eng, mem_dc, 0, view_w, view_h, &vp, 0, 0, 0, ppp, THEME_LIGHT, NULL, 0, -1, NULL);
    double sp1_ms = niro_now_ms() - sp1_start;

    size_t ws_p0 = 0, priv_p0 = 0;
    niro_get_process_memory_kb(&ws_p0, &priv_p0);

    double sp_deep_l_start = niro_now_ms();
    pdf_engine_paint_single_page(eng, mem_dc, 0, view_w, view_h, &vp, deep_page, 0, 0, ppp, THEME_LIGHT, NULL, 0, -1, NULL);
    double sp_deep_l_ms = niro_now_ms() - sp_deep_l_start;

    double sp_deep_s_start = niro_now_ms();
    pdf_engine_paint_single_page(eng, mem_dc, 0, view_w, view_h, &vp, deep_page, 0, 0, ppp, THEME_SEPIA, NULL, 0, -1, NULL);
    double sp_deep_s_ms = niro_now_ms() - sp_deep_s_start;

    double sp_deep_d_start = niro_now_ms();
    pdf_engine_paint_single_page(eng, mem_dc, 0, view_w, view_h, &vp, deep_page, 0, 0, ppp, THEME_DARK, NULL, 0, -1, NULL);
    double sp_deep_d_ms = niro_now_ms() - sp_deep_d_start;

    double deep_y = viewport_get_page_y_px(&vp, deep_page, ppp);
    double ct_deep_l_start = niro_now_ms();
    pdf_engine_paint_viewport(eng, mem_dc, 0, view_w, view_h, &vp, 0, deep_y, ppp, THEME_LIGHT, false, NULL, 0, -1, NULL);
    double ct_deep_l_ms = niro_now_ms() - ct_deep_l_start;

    pdf_engine_trim_memory(eng);
    size_t mu_idle_live = 0, mu_idle_peak = 0;
    pdf_engine_get_mupdf_mem(eng, &mu_idle_live, &mu_idle_peak);
    size_t ws_idle = 0, priv_idle = 0;
    niro_get_process_memory_kb(&ws_idle, &priv_idle);

    SearchClient *sc = search_client_create(NULL);
    search_client_start(sc, eng, query_w, 0, false);

    size_t peak_ui_ws = ws_idle, peak_ui_priv = priv_idle;
    while (search_client_is_running(sc)) {
        size_t wu = 0, pu = 0;
        niro_get_process_memory_kb(&wu, &pu);
        if (wu > peak_ui_ws) peak_ui_ws = wu;
        if (pu > peak_ui_priv) peak_ui_priv = pu;
        Sleep(15);
    }
    search_client_wait(sc);

    int32_t matches = search_client_match_count(sc);
    double first_ms = search_client_first_match_ms(sc);
    double total_ms = search_client_total_ms(sc);

    Sleep(200);
    pdf_engine_trim_memory(eng);
    size_t mu_after_live = 0, mu_after_peak = 0;
    pdf_engine_get_mupdf_mem(eng, &mu_after_live, &mu_after_peak);
    size_t ws_after = 0, priv_after = 0;
    niro_get_process_memory_kb(&ws_after, &priv_after);

    BENCH_LOG("=== NIROPDF v2.0.0 NATIVE C BENCHMARK ===\n");
    BENCH_LOG("Pages:                  %d (p.1: %.0fx%.0f pt | p.2027: %.0fx%.0f pt)\n", page_count, p0w, p0h, p2027_w, p2027_h);
    BENCH_LOG("Open time:              %.2f ms\n", open_ms);
    BENCH_LOG("Outline load:           %.2f ms (%d nodes)\n", ol_ms, ol_nodes);
    BENCH_LOG("Single p.1 (Light):     %.2f ms\n", sp1_ms);
    BENCH_LOG("Single p.%d (Light):   %.2f ms\n", deep_page + 1, sp_deep_l_ms);
    BENCH_LOG("Single p.%d (Sepia):   %.2f ms\n", deep_page + 1, sp_deep_s_ms);
    BENCH_LOG("Single p.%d (Dark):    %.2f ms\n", deep_page + 1, sp_deep_d_ms);
    BENCH_LOG("Continuous p.%d (L):   %.2f ms\n", deep_page + 1, ct_deep_l_ms);
    BENCH_LOG("MuPDF heap after open:  Live %.2f MB | Peak %.2f MB\n", mu_open_live / 1024.0, mu_open_peak / 1024.0);
    BENCH_LOG("MuPDF heap after trim:  Live %.2f MB | Peak %.2f MB\n", mu_idle_live / 1024.0, mu_idle_peak / 1024.0);
    BENCH_LOG("MuPDF heap post-search: Live %.2f MB | Peak %.2f MB\n", mu_after_live / 1024.0, mu_after_peak / 1024.0);
    BENCH_LOG("Startup RAM:            WS %.2f MB | Private %.2f MB\n", ws0 / 1024.0, priv0 / 1024.0);
    BENCH_LOG("After Open+Outline RAM: WS %.2f MB | Private %.2f MB\n", ws_open / 1024.0, priv_open / 1024.0);
    BENCH_LOG("After Render p.1:       WS %.2f MB | Private %.2f MB\n", ws_p0 / 1024.0, priv_p0 / 1024.0);
    BENCH_LOG("Idle RAM (trimmed):     WS %.2f MB | Private %.2f MB\n", ws_idle / 1024.0, priv_idle / 1024.0);
    BENCH_LOG("Search matches:         %d\n", matches);
    BENCH_LOG("Search 1st match:       %.2f ms\n", first_ms);
    BENCH_LOG("Search total time:      %.2f ms\n", total_ms);
    BENCH_LOG("TOTAL Peak (search):    WS %.2f MB | Private %.2f MB\n", peak_ui_ws / 1024.0, peak_ui_priv / 1024.0);
    BENCH_LOG("TOTAL After Search:     WS %.2f MB | Private %.2f MB\n", ws_after / 1024.0, priv_after / 1024.0);
    BENCH_LOG("Matches array RAM:      %.2f KB (%d x 20 bytes)\n", (matches * 20.0) / 1024.0, matches);
    BENCH_LOG("Viewport array RAM:     %.2f KB (%d x 12 bytes)\n", (page_count * 12.0) / 1024.0, page_count);

    search_client_destroy(sc);
    DeleteObject(mem_bmp);
    DeleteDC(mem_dc);
    ReleaseDC(NULL, screen_dc);
    viewport_free(&vp);
    pdf_engine_destroy(eng);
    if (h_file != INVALID_HANDLE_VALUE) CloseHandle(h_file);
#undef BENCH_LOG
    return 0;
}

int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE hPrevInstance, LPWSTR lpCmdLine, int nCmdShow) {
    (void)hPrevInstance;
    (void)lpCmdLine;

    int argc = 0;
    wchar_t **argv = CommandLineToArgvW(GetCommandLineW(), &argc);

    if (argv && argc >= 4 && wcscmp(argv[1], L"--bench") == 0) {
        const wchar_t *out_file = argc >= 5 ? argv[4] : NULL;
        int code = run_benchmark(argv[2], argv[3], out_file);
        LocalFree(argv);
        return code;
    }

    enable_dpi_awareness();

    /* Single-instance forwarding: open new PDFs as a tab in the existing window */
    HWND existing = FindWindowW(L"NiroPdfNativeWnd", NULL);
    if (existing) {
        if (argv && argc >= 2 && GetFileAttributesW(argv[1]) != INVALID_FILE_ATTRIBUTES) {
            wchar_t full_path[MAX_PATH * 2] = {0};
            if (GetFullPathNameW(argv[1], MAX_PATH * 2, full_path, NULL) == 0) {
                wcsncpy_s(full_path, MAX_PATH * 2, argv[1], _TRUNCATE);
            }
            COPYDATASTRUCT cds;
            cds.dwData = NIRO_COPYDATA_OPEN_PDF;
            cds.cbData = (DWORD)((wcslen(full_path) + 1) * sizeof(wchar_t));
            cds.lpData = full_path;
            SendMessageW(existing, WM_COPYDATA, 0, (LPARAM)&cds);
        } else {
            if (IsIconic(existing)) ShowWindow(existing, SW_RESTORE);
            SetForegroundWindow(existing);
        }
        if (argv) LocalFree(argv);
        return 0;
    }

    AppState app;
    memset(&app, 0, sizeof(app));
    g_app = &app;

    WNDCLASSEXW wc;
    memset(&wc, 0, sizeof(wc));
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW | CS_DBLCLKS;
    wc.lpfnWndProc = MainWndProc;
    wc.hInstance = hInstance;
    wc.hIcon = LoadIconW(hInstance, MAKEINTRESOURCEW(1));
    wc.hIconSm = (HICON)LoadImageW(hInstance, MAKEINTRESOURCEW(1), IMAGE_ICON, GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), 0);
    wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
    wc.hbrBackground = NULL;
    wc.lpszClassName = L"NiroPdfNativeWnd";
    RegisterClassExW(&wc);

    RECT wa = { 0, 0, 1280, 760 };
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0);
    int wa_w = wa.right - wa.left;
    int wa_h = wa.bottom - wa.top;
    int init_w = (int)((double)wa_w * 0.88);
    int init_h = (int)((double)wa_h * 0.88);
    if (init_w > 1120) init_w = 1120;
    if (init_h > 740) init_h = 740;
    int init_x = wa.left + (wa_w - init_w) / 2;
    int init_y = wa.top + (wa_h - init_h) / 2;

    HWND hwnd = CreateWindowExW(
        0,
        L"NiroPdfNativeWnd",
        NIRO_APP_NAME,
        WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
        init_x, init_y, init_w, init_h,
        NULL, NULL, hInstance, NULL);

    if (!hwnd) {
        if (argv) LocalFree(argv);
        return 1;
    }

    ShowWindow(hwnd, nCmdShow);
    UpdateWindow(hwnd);

    /* Restore previous open tabs session (only active tab loads into RAM!) */
    OpenTabsSession ots;
    if (storage_load_open_tabs(&ots)) {
        int32_t mapped_active = -1;
        for (int32_t i = 0; i < ots.count; i++) {
            if (GetFileAttributesW(ots.paths[i]) != INVALID_FILE_ATTRIBUTES) {
                int32_t added = tabs_add(&app.tabs, ots.paths[i], 1, app.default_view_mode);
                if (added >= 0) {
                    HistoryEntry saved;
                    if (storage_get_history_entry(ots.paths[i], &saved)) {
                        DocumentTab *t = &app.tabs.items[added];
                        t->current_page = saved.last_page_index;
                        t->zoom_mode = saved.zoom_mode;
                        t->zoom = saved.zoom;
                        t->rotation_steps = saved.rotation_steps;
                    }
                    if (i == ots.active_index) mapped_active = added;
                }
            }
        }
        app.tabs.active_index = -1;
        if (argv && argc >= 2 && GetFileAttributesW(argv[1]) != INVALID_FILE_ATTRIBUTES) {
            open_pdf_path(&app, argv[1]);
        } else if (mapped_active >= 0) {
            switch_to_tab(&app, mapped_active);
        } else {
            InvalidateRect(hwnd, NULL, FALSE);
        }
    } else if (argv && argc >= 2 && GetFileAttributesW(argv[1]) != INVALID_FILE_ATTRIBUTES) {
        open_pdf_path(&app, argv[1]);
    }
    if (argv) LocalFree(argv);

    MSG msg;
    while (GetMessageW(&msg, NULL, 0, 0) > 0) {
        if (msg.message == WM_KEYDOWN || msg.message == WM_SYSKEYDOWN) {
            bool ctrl  = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
            bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
            bool alt   = (GetKeyState(VK_MENU) & 0x8000) != 0;
            HWND focus = GetFocus();

            if (msg.wParam == VK_F11) { toggle_fullscreen(&app); continue; }
            if (msg.wParam == VK_F12 && has_doc(&app)) { SendMessageW(hwnd, WM_COMMAND, IDC_BTN_SIDEBAR, 0); continue; }
            if (msg.wParam == VK_F3 && has_doc(&app) && search_client_match_count(app.search) > 0) {
                jump_to_match(&app, app.active_match + (shift ? -1 : 1));
                continue;
            }
            if (alt && msg.wParam == VK_LEFT && has_doc(&app))  { navigate_jump_history(&app, true); continue; }
            if (alt && msg.wParam == VK_RIGHT && has_doc(&app)) { navigate_jump_history(&app, false); continue; }

            if (ctrl && shift && msg.wParam == 'A' && has_doc(&app)) {
                mark_current_page_as_appendix(&app);
                continue;
            }
            if (ctrl && !alt) {
                if (msg.wParam == 'O') { prompt_open_pdf(&app); continue; }
                if (msg.wParam == 'W' && app.tabs.active_index >= 0) { close_tab(&app, app.tabs.active_index); continue; }
                if (msg.wParam == 'B' && has_doc(&app)) { SendMessageW(hwnd, WM_COMMAND, IDC_BTN_SIDEBAR, 0); continue; }
                if (msg.wParam == 'F' && has_doc(&app)) { toggle_search_bar(&app, true); continue; }
                if (msg.wParam == 'T') { cycle_theme(&app); continue; }
                if (msg.wParam == 'M' && has_doc(&app)) { SendMessageW(hwnd, WM_COMMAND, IDC_BTN_VIEW_MODE, 0); continue; }
                if (msg.wParam == 'L' && has_doc(&app)) { rotate_by(&app, -1); continue; }
                if (msg.wParam == 'R' && has_doc(&app)) { rotate_by(&app, 1); continue; }
                if ((msg.wParam == '0' || msg.wParam == VK_NUMPAD0) && has_doc(&app)) { set_zoom_mode(&app, ZOOM_FIT_PAGE); continue; }
                if ((msg.wParam == '1' || msg.wParam == VK_NUMPAD1) && has_doc(&app)) { set_manual_zoom(&app, 1.0); continue; }
                if ((msg.wParam == '2' || msg.wParam == VK_NUMPAD2) && has_doc(&app)) { set_zoom_mode(&app, ZOOM_FIT_WIDTH); continue; }
                if ((msg.wParam == VK_OEM_PLUS || msg.wParam == VK_ADD) && has_doc(&app)) { set_manual_zoom(&app, app.zoom * 1.15); continue; }
                if ((msg.wParam == VK_OEM_MINUS || msg.wParam == VK_SUBTRACT) && has_doc(&app)) { set_manual_zoom(&app, app.zoom / 1.15); continue; }
                if (msg.wParam == 'C' && has_doc(&app) && app.sel.char_count > 0 && focus != app.edit_page && focus != app.edit_search) {
                    copy_selected_text(&app);
                    continue;
                }
                if (msg.wParam == VK_TAB && app.tabs.count > 0) {
                    int32_t d = shift ? -1 : 1;
                    int32_t next = (app.tabs.active_index < 0) ? (d > 0 ? 0 : app.tabs.count - 1)
                        : ((app.tabs.active_index + d) % app.tabs.count + app.tabs.count) % app.tabs.count;
                    switch_to_tab(&app, next);
                    continue;
                }
            }

            if (msg.wParam == VK_ESCAPE) {
                if (app.search_bar_visible) { toggle_search_bar(&app, false); continue; }
                if (app.sel.char_count > 0) { clear_selection(&app); invalidate_viewport(&app); continue; }
                if (app.is_fullscreen) { toggle_fullscreen(&app); continue; }
            }

            if (msg.wParam == VK_RETURN && focus == app.edit_page) {
                wchar_t buf[32] = {0};
                GetWindowTextW(app.edit_page, buf, 32);
                int p = _wtoi(buf);
                if (p >= 1) go_to_page(&app, p - 1, false, true);
                SetFocus(hwnd);
                continue;
            }
            if (msg.wParam == VK_RETURN && focus == app.edit_search) {
                if (app.search_debounce_pending) {
                    KillTimer(hwnd, IDT_SEARCH_DEBOUNCE);
                    app.search_debounce_pending = false;
                    execute_search(&app);
                } else if (search_client_match_count(app.search) > 0 && !search_client_is_running(app.search)) {
                    jump_to_match(&app, app.active_match + (shift ? -1 : 1));
                } else {
                    execute_search(&app);
                }
                continue;
            }

            if (has_doc(&app) && focus != app.edit_page && focus != app.edit_search) {
                if (app.view_mode == VIEW_SINGLE_PAGE) {
                    if (msg.wParam == VK_NEXT || msg.wParam == VK_RIGHT || (msg.wParam == VK_SPACE && !shift)) {
                        go_to_page(&app, app.current_page + 1, false, false);
                        continue;
                    }
                    if (msg.wParam == VK_PRIOR || msg.wParam == VK_LEFT || (msg.wParam == VK_SPACE && shift)) {
                        go_to_page(&app, app.current_page - 1, false, false);
                        continue;
                    }
                    if (msg.wParam == VK_HOME) { go_to_page(&app, 0, false, true); continue; }
                    if (msg.wParam == VK_END)  { go_to_page(&app, app.viewport.page_count - 1, false, true); continue; }
                } else {
                    if (msg.wParam == VK_NEXT || (msg.wParam == VK_SPACE && !shift)) { SendMessageW(hwnd, WM_VSCROLL, SB_PAGEDOWN, 0); continue; }
                    if (msg.wParam == VK_PRIOR || (msg.wParam == VK_SPACE && shift)) { SendMessageW(hwnd, WM_VSCROLL, SB_PAGEUP, 0); continue; }
                    if (msg.wParam == VK_HOME) { SendMessageW(hwnd, WM_VSCROLL, SB_TOP, 0); continue; }
                    if (msg.wParam == VK_END)  { SendMessageW(hwnd, WM_VSCROLL, SB_BOTTOM, 0); continue; }
                }
            }
        }
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    return (int)msg.wParam;
}
