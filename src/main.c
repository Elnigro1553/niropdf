#include "common.h"
#include "viewport.h"
#include "pdf_engine.h"
#include "search_ipc.h"
#include "storage.h"
#include "tabs.h"
#include "sidebar.h"
#include <commdlg.h>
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
#define IDM_ROT_RIGHT      2007

/* Timers */
#define IDT_DEFERRED_PAINT 3001
#define IDT_STATUS_MEM     3002
#define IDT_THUMB_RENDER   3003
#define IDT_SAVE_HISTORY   3004

/* Chrome dimensions (logical DIPs) */
#define TABBAR_H    30
#define TOOLBAR_H   38
#define SEARCHBAR_H 34
#define STATUSBAR_H 24
#define SPLITTER_W   5

typedef struct AppState {
    HWND hwnd;
    HFONT ui_font;
    HFONT ui_font_bold;
    HFONT title_font;
    HBRUSH edit_bg_brush;

    /* Toolbar controls */
    HWND btn_sidebar, btn_open;
    HWND btn_prev_page, edit_page, lbl_total, btn_next_page;
    HWND btn_zoom_out, btn_zoom_reset, btn_zoom_in;
    HWND btn_fit_width, btn_fit_page;
    HWND btn_rot_left, btn_rot_right;
    HWND btn_view_mode, btn_search, btn_theme, btn_fullscreen;

    /* Search bar controls */
    HWND edit_search, btn_prev_match, btn_next_match, btn_match_case, lbl_match, btn_close_search;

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
    HMODULE dwm = LoadLibraryW(L"dwmapi.dll");
    if (!dwm) return;
    typedef HRESULT(WINAPI *DwmSetAttrFn)(HWND, DWORD, LPCVOID, DWORD);
    DwmSetAttrFn fn = (DwmSetAttrFn)GetProcAddress(dwm, "DwmSetWindowAttribute");
    if (fn) {
        ThemePalette pal = niro_get_palette(theme);
        BOOL dark = (theme == THEME_DARK) ? TRUE : FALSE;
        COLORREF caption = pal.surface_bg;
        COLORREF text = pal.text_primary;
        fn(hwnd, 20 /* DWMWA_USE_IMMERSIVE_DARK_MODE */, &dark, sizeof(dark));
        fn(hwnd, 35 /* DWMWA_CAPTION_COLOR */, &caption, sizeof(caption));
        fn(hwnd, 36 /* DWMWA_TEXT_COLOR */, &text, sizeof(text));
    }
    FreeLibrary(dwm);
}

static int spx(const AppState *app, int logical) {
    return (int)lround((double)logical * app->dpi_scale);
}

static bool has_doc(const AppState *app) {
    return app->tabs.active_index >= 0 && pdf_engine_is_open(app->engine);
}

static int tabbar_h(const AppState *app) { return app->is_fullscreen ? 0 : spx(app, TABBAR_H); }
static int toolbar_h(const AppState *app) { return app->is_fullscreen ? 0 : spx(app, TOOLBAR_H); }
static int searchbar_h(const AppState *app) { return (!app->is_fullscreen && app->search_bar_visible) ? spx(app, SEARCHBAR_H) : 0; }
static int status_h(const AppState *app) { return app->is_fullscreen ? 0 : spx(app, STATUSBAR_H); }
static int top_chrome_h(const AppState *app) { return tabbar_h(app) + toolbar_h(app) + searchbar_h(app); }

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
        SCROLLINFO si; memset(&si, 0, sizeof(si)); si.cbSize = sizeof(si);
        si.fMask = SIF_RANGE | SIF_PAGE | SIF_POS;
        SetScrollInfo(app->hwnd, SB_VERT, &si, TRUE);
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
    int w = rc.right - rc.left;
    int tbh = tabbar_h(app);
    int th = toolbar_h(app);
    int sh = searchbar_h(app);
    int sth = status_h(app);
    int pad = spx(app, 6);
    int bh = spx(app, 26);
    int by = tbh + (th - bh) / 2;
    int show_tb = app->is_fullscreen ? SW_HIDE : SW_SHOW;

    int x = pad;
    MoveWindow(app->btn_sidebar, x, by, spx(app, 52), bh, TRUE); x += spx(app, 56);
    MoveWindow(app->btn_open, x, by, spx(app, 52), bh, TRUE); x += spx(app, 60);
    MoveWindow(app->btn_prev_page, x, by, spx(app, 26), bh, TRUE); x += spx(app, 29);
    MoveWindow(app->edit_page, x, by + 1, spx(app, 48), bh - 2, TRUE); x += spx(app, 52);
    MoveWindow(app->lbl_total, x, by + spx(app, 4), spx(app, 52), bh - 4, TRUE); x += spx(app, 54);
    MoveWindow(app->btn_next_page, x, by, spx(app, 26), bh, TRUE); x += spx(app, 36);

    MoveWindow(app->btn_zoom_out, x, by, spx(app, 26), bh, TRUE); x += spx(app, 28);
    MoveWindow(app->btn_zoom_reset, x, by, spx(app, 46), bh, TRUE); x += spx(app, 48);
    MoveWindow(app->btn_zoom_in, x, by, spx(app, 26), bh, TRUE); x += spx(app, 32);

    MoveWindow(app->btn_fit_width, x, by, spx(app, 54), bh, TRUE); x += spx(app, 57);
    MoveWindow(app->btn_fit_page, x, by, spx(app, 54), bh, TRUE); x += spx(app, 62);

    MoveWindow(app->btn_rot_left, x, by, spx(app, 26), bh, TRUE); x += spx(app, 28);
    MoveWindow(app->btn_rot_right, x, by, spx(app, 26), bh, TRUE);

    int rx = w - pad;
    rx -= spx(app, 42); MoveWindow(app->btn_fullscreen, rx, by, spx(app, 42), bh, TRUE); rx -= spx(app, 4);
    rx -= spx(app, 62); MoveWindow(app->btn_theme, rx, by, spx(app, 62), bh, TRUE); rx -= spx(app, 4);
    rx -= spx(app, 58); MoveWindow(app->btn_search, rx, by, spx(app, 58), bh, TRUE); rx -= spx(app, 4);
    rx -= spx(app, 78); MoveWindow(app->btn_view_mode, rx, by, spx(app, 78), bh, TRUE);

    HWND tb_ctrls[] = {
        app->btn_sidebar, app->btn_open, app->btn_prev_page, app->edit_page, app->lbl_total, app->btn_next_page,
        app->btn_zoom_out, app->btn_zoom_reset, app->btn_zoom_in, app->btn_fit_width, app->btn_fit_page,
        app->btn_rot_left, app->btn_rot_right, app->btn_view_mode, app->btn_search, app->btn_theme, app->btn_fullscreen
    };
    for (size_t i = 0; i < sizeof(tb_ctrls) / sizeof(tb_ctrls[0]); i++) {
        ShowWindow(tb_ctrls[i], show_tb);
    }

    int show_sch = (!app->is_fullscreen && app->search_bar_visible) ? SW_SHOW : SW_HIDE;
    int sy = tbh + th + (sh - bh) / 2;
    int sx = pad;
    MoveWindow(app->edit_search, sx, sy + 1, spx(app, 220), bh - 2, TRUE); sx += spx(app, 226);
    MoveWindow(app->btn_prev_match, sx, sy, spx(app, 28), bh, TRUE); sx += spx(app, 31);
    MoveWindow(app->btn_next_match, sx, sy, spx(app, 28), bh, TRUE); sx += spx(app, 32);
    MoveWindow(app->btn_match_case, sx, sy, spx(app, 32), bh, TRUE); sx += spx(app, 38);
    MoveWindow(app->lbl_match, sx, sy + spx(app, 4), spx(app, 150), bh - 4, TRUE); sx += spx(app, 156);
    MoveWindow(app->btn_close_search, sx, sy, spx(app, 26), bh, TRUE);

    HWND sch_ctrls[] = {
        app->edit_search, app->btn_prev_match, app->btn_next_match,
        app->btn_match_case, app->lbl_match, app->btn_close_search
    };
    for (size_t i = 0; i < sizeof(sch_ctrls) / sizeof(sch_ctrls[0]); i++) {
        ShowWindow(sch_ctrls[i], show_sch);
    }

    int top_y = top_chrome_h(app);
    int content_h = (rc.bottom - rc.top) - top_y - sth;
    if (content_h < 1) content_h = 1;
    if (!app->is_fullscreen && has_doc(app) && sidebar_is_visible(app->sidebar)) {
        sidebar_layout(app->sidebar, 0, top_y, sidebar_width(app->sidebar), content_h, app->dpi_scale);
    }
}

static void toggle_search_bar(AppState *app, bool show) {
    if (show && !has_doc(app)) return;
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
    compute_effective_zoom(app);
    update_scrollbars(app);
    invalidate_chrome(app);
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
            swprintf(buf, 64, L"%d / %d+ (p.%d)", app->active_match + 1, total, done);
        else
            swprintf(buf, 64, L"Buscando... p.%d", done);
    } else if (total == 0) {
        wcscpy_s(buf, 64, L"0 / 0");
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
    search_client_start(app->search, pdf_engine_path(app->engine), q, app->current_page, app->search_match_case);
    update_search_label(app);
}

static void switch_to_tab(AppState *app, int32_t new_idx) {
    if (new_idx == app->tabs.active_index && (new_idx == -1 || pdf_engine_is_open(app->engine)))
        return;

    save_active_tab_state(app);
    clear_selection(app);
    search_client_clear(app->search);
    app->active_match = -1;
    app->jumped_to_first_match = false;
    if (app->search_bar_visible) {
        app->search_bar_visible = false;
        SetWindowTextW(app->lbl_match, L"");
    }
    app->status_override[0] = L'\0';

    /* Full hibernation of outgoing document => 0 RAM for inactive tabs */
    pdf_engine_close(app->engine);
    sidebar_clear_document(app->sidebar);
    viewport_free(&app->viewport);
    pdf_engine_trim_memory(app->engine);

    app->tabs.active_index = new_idx;

    if (new_idx < 0 || new_idx >= app->tabs.count) {
        app->tabs.active_index = -1;
        sidebar_set_visible(app->sidebar, false, NULL, 0, 0);
        refresh_recent(app);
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
    if (!pdf_engine_open(app->engine, tab->file_path, &pc, &p0w, &p0h, err, 256)) {
        MessageBoxW(app->hwnd, err[0] ? err : L"No se pudo reabrir el archivo PDF.", NIRO_APP_NAME, MB_OK | MB_ICONWARNING);
        tabs_remove(&app->tabs, new_idx);
        switch_to_tab(app, app->tabs.count > 0 ? app->tabs.active_index : -1);
        return;
    }

    tab->page_count = pc;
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
        pdf_engine_close(app->engine);
        sidebar_clear_document(app->sidebar);
        viewport_free(&app->viewport);
        search_client_clear(app->search);
    }
    tabs_remove(&app->tabs, idx);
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
    app->edit_bg_brush = CreateSolidBrush(niro_get_palette(app->theme).input_bg);

    apply_dwm_titlebar_theme(app->hwnd, app->theme);
    sidebar_apply_theme(app->sidebar, app->theme);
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
    HBRUSH br = CreateSolidBrush(fill);
    HPEN pen = CreatePen(PS_SOLID, 1, border);
    HGDIOBJ ob = SelectObject(hdc, br);
    HGDIOBJ op = SelectObject(hdc, pen);
    RoundRect(hdc, rc.left, rc.top, rc.right, rc.bottom, r, r);
    SelectObject(hdc, ob);
    SelectObject(hdc, op);
    DeleteObject(br);
    DeleteObject(pen);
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
    draw_round_rect(hdc, hrc, spx(app, 6), home_act ? pal.card_bg : pal.surface_bg, home_act ? pal.btn_active_border : pal.border_line);
    SetTextColor(hdc, home_act ? pal.btn_active_fg : pal.text_secondary);
    DrawTextW(hdc, L"Inicio", -1, &hrc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    x += hw + spx(app, 4);

    /* Document tabs */
    int tw = spx(app, 180);
    for (int32_t i = 0; i < app->tabs.count && x < w - spx(app, 40); i++) {
        bool act = (i == app->tabs.active_index);
        RECT trc = { x, ty, x + tw, tbh };
        draw_round_rect(hdc, trc, spx(app, 6), act ? pal.card_bg : pal.surface_bg, act ? pal.btn_active_border : pal.border_line);
        RECT txt_rc = { x + spx(app, 8), ty, x + tw - spx(app, 24), tbh };
        SetTextColor(hdc, act ? pal.text_primary : pal.text_secondary);
        DrawTextW(hdc, app->tabs.items[i].file_name, -1, &txt_rc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
        RECT xrc = { x + tw - spx(app, 22), ty, x + tw - spx(app, 4), tbh };
        SetTextColor(hdc, pal.text_secondary);
        DrawTextW(hdc, L"×", -1, &xrc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        x += tw + spx(app, 4);
    }

    /* + button */
    RECT prc = { x, ty + spx(app, 1), x + spx(app, 26), tbh - spx(app, 3) };
    draw_round_rect(hdc, prc, spx(app, 6), pal.card_bg, pal.border_line);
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
    int tbh = tabbar_h(app);
    if (my < 0 || my >= tbh) return false;
    RECT rc; GetClientRect(app->hwnd, &rc);
    int w = rc.right - rc.left;
    int x = spx(app, 6);
    int hw = spx(app, 64);
    if (mx >= x && mx < x + hw) {
        if (!middle_click) switch_to_tab(app, -1);
        return true;
    }
    x += hw + spx(app, 4);

    int tw = spx(app, 180);
    for (int32_t i = 0; i < app->tabs.count && x < w - spx(app, 40); i++) {
        if (mx >= x && mx < x + tw) {
            if (middle_click || mx >= x + tw - spx(app, 22)) {
                close_tab(app, i);
            } else {
                switch_to_tab(app, i);
            }
            return true;
        }
        x += tw + spx(app, 4);
    }
    if (mx >= x && mx < x + spx(app, 26) && !middle_click) {
        prompt_open_pdf(app);
        return true;
    }
    return false;
}

static void paint_home_screen(AppState *app, HDC hdc, RECT vr) {
    ThemePalette pal = niro_get_palette(app->theme);
    HBRUSH bg = CreateSolidBrush(pal.viewport_bg);
    FillRect(hdc, &vr, bg);
    DeleteObject(bg);

    int cw = spx(app, 680);
    int vw = vr.right - vr.left;
    if (cw > vw - spx(app, 48)) cw = vw - spx(app, 48);
    int cx = vr.left + (vw - cw) / 2;
    int y = vr.top + spx(app, 36);

    SetBkMode(hdc, TRANSPARENT);
    HFONT oldf = (HFONT)SelectObject(hdc, app->title_font);
    RECT trc = { cx, y, cx + cw, y + spx(app, 38) };
    SetTextColor(hdc, pal.text_primary);
    DrawTextW(hdc, L"NiroPDF", -1, &trc, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    y += spx(app, 38);

    SelectObject(hdc, app->ui_font);
    RECT sub = { cx, y, cx + cw, y + spx(app, 22) };
    SetTextColor(hdc, pal.text_secondary);
    DrawTextW(hdc, L"Lector nativo C puro + Win32 GDI + MuPDF stripped (store 2 MB)", -1, &sub, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    y += spx(app, 34);

    /* Primary action buttons */
    RECT open_rc = { cx, y, cx + spx(app, 160), y + spx(app, 34) };
    draw_round_rect(hdc, open_rc, spx(app, 6), pal.btn_active_bg, pal.btn_active_border);
    SetTextColor(hdc, pal.btn_active_fg);
    SelectObject(hdc, app->ui_font_bold);
    DrawTextW(hdc, L"Abrir PDF (Ctrl+O)", -1, &open_rc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);

    if (app->recent_count > 0) {
        RECT cont_rc = { cx + spx(app, 172), y, cx + cw, y + spx(app, 34) };
        draw_round_rect(hdc, cont_rc, spx(app, 6), pal.card_bg, pal.border_line);
        SetTextColor(hdc, pal.text_primary);
        const wchar_t *fn = wcsrchr(app->recent[0].file_path, L'\\');
        fn = fn ? fn + 1 : app->recent[0].file_path;
        wchar_t label[MAX_PATH + 32];
        swprintf(label, MAX_PATH + 32, L"Continuar: %s", fn);
        RECT ctxt = { cont_rc.left + spx(app, 12), cont_rc.top, cont_rc.right - spx(app, 12), cont_rc.bottom };
        DrawTextW(hdc, label, -1, &ctxt, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
    }
    y += spx(app, 54);

    SelectObject(hdc, app->ui_font_bold);
    RECT rh = { cx, y, cx + cw, y + spx(app, 22) };
    SetTextColor(hdc, pal.text_primary);
    DrawTextW(hdc, L"Documentos recientes", -1, &rh, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    y += spx(app, 28);

    SelectObject(hdc, app->ui_font);
    int row_h = spx(app, 42);
    for (int32_t i = 0; i < app->recent_count && i < 8 && y + row_h < vr.bottom - spx(app, 16); i++) {
        RECT crc = { cx, y, cx + cw, y + row_h - spx(app, 4) };
        draw_round_rect(hdc, crc, spx(app, 6), pal.card_bg, pal.border_line);
        const wchar_t *fn = wcsrchr(app->recent[i].file_path, L'\\');
        fn = fn ? fn + 1 : app->recent[i].file_path;
        RECT nrc = { crc.left + spx(app, 12), crc.top + spx(app, 4), crc.right - spx(app, 120), crc.top + spx(app, 20) };
        SetTextColor(hdc, pal.text_primary);
        DrawTextW(hdc, fn, -1, &nrc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);

        RECT prc = { crc.left + spx(app, 12), crc.top + spx(app, 20), crc.right - spx(app, 12), crc.bottom - spx(app, 3) };
        SetTextColor(hdc, pal.text_secondary);
        DrawTextW(hdc, app->recent[i].file_path, -1, &prc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);

        wchar_t pg[32];
        swprintf(pg, 32, L"Pág %d / %d", app->recent[i].last_page_index + 1, app->recent[i].page_count);
        RECT pgrc = { crc.right - spx(app, 110), crc.top, crc.right - spx(app, 12), crc.bottom };
        DrawTextW(hdc, pg, -1, &pgrc, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
        y += row_h;
    }

    SelectObject(hdc, oldf);
}

static bool handle_home_click(AppState *app, int mx, int my) {
    RECT vr; get_viewport_rect(app, &vr);
    int cw = spx(app, 680);
    int vw = vr.right - vr.left;
    if (cw > vw - spx(app, 48)) cw = vw - spx(app, 48);
    int cx = vr.left + (vw - cw) / 2;
    int y = vr.top + spx(app, 36) + spx(app, 38) + spx(app, 34);

    if (my >= y && my < y + spx(app, 34)) {
        if (mx >= cx && mx < cx + spx(app, 160)) {
            prompt_open_pdf(app);
            return true;
        }
        if (app->recent_count > 0 && mx >= cx + spx(app, 172) && mx < cx + cw) {
            open_pdf_path(app, app->recent[0].file_path);
            return true;
        }
    }
    y += spx(app, 54) + spx(app, 28);
    int row_h = spx(app, 42);
    for (int32_t i = 0; i < app->recent_count && i < 8 && y + row_h < vr.bottom - spx(app, 16); i++) {
        if (mx >= cx && mx < cx + cw && my >= y && my < y + row_h - spx(app, 4)) {
            if (GetFileAttributesW(app->recent[i].file_path) != INVALID_FILE_ATTRIBUTES) {
                open_pdf_path(app, app->recent[i].file_path);
            } else {
                MessageBoxW(app->hwnd, L"El archivo ya no existe.", NIRO_APP_NAME, MB_OK | MB_ICONINFORMATION);
            }
            return true;
        }
        y += row_h;
    }
    return false;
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

    size_t ws_kb = 0, priv_kb = 0;
    niro_get_process_memory_kb(&ws_kb, &priv_kb);

    wchar_t status[320];
    if (app->status_override[0]) {
        swprintf(status, 320, L"  %s  |  RAM: %.1f MB (Priv %.1f MB)",
                 app->status_override, (double)ws_kb / 1024.0, (double)priv_kb / 1024.0);
    } else if (has_doc(app)) {
        int rot = ((app->rotation_steps % 4) + 4) % 4 * 90;
        swprintf(status, 320,
            L"  Pág %d / %d  |  %s  |  %.0f%%  |  %d°  |  %s  |  RAM: %.1f MB (Priv %.1f MB)  |  %s",
            app->current_page + 1,
            app->viewport.page_count,
            app->view_mode == VIEW_SINGLE_PAGE ? L"Individual" : L"Continuo",
            app->zoom * 100.0,
            rot,
            niro_theme_name(app->theme),
            (double)ws_kb / 1024.0,
            (double)priv_kb / 1024.0,
            search_client_is_running(app->search) ? L"Buscando..." : pdf_engine_path(app->engine));
    } else {
        swprintf(status, 320,
            L"  Listo — Pulsa Ctrl+O o arrastra un PDF  |  RAM: %.1f MB (Priv %.1f MB)",
            (double)ws_kb / 1024.0, (double)priv_kb / 1024.0);
    }

    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, pal.text_secondary);
    HFONT oldf = (HFONT)SelectObject(hdc, app->ui_font);
    DrawTextW(hdc, status, -1, &rc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
    SelectObject(hdc, oldf);
}

static void draw_owner_button(AppState *app, const DRAWITEMSTRUCT *dis) {
    ThemePalette pal = niro_get_palette(app->theme);
    /* Paint parent surface background first so rounded corners have zero white fringe */
    HBRUSH bg_br = CreateSolidBrush(pal.surface_bg);
    FillRect(dis->hDC, &dis->rcItem, bg_br);
    DeleteObject(bg_br);

    int id = (int)dis->CtlID;
    bool disabled = (dis->itemState & ODS_DISABLED) != 0;
    bool pressed  = (dis->itemState & ODS_SELECTED) != 0;

    bool active =
        (id == IDC_BTN_SIDEBAR && has_doc(app) && sidebar_is_visible(app->sidebar)) ||
        (id == IDC_BTN_FIT_WIDTH && has_doc(app) && app->zoom_mode == ZOOM_FIT_WIDTH) ||
        (id == IDC_BTN_FIT_PAGE && has_doc(app) && app->zoom_mode == ZOOM_FIT_PAGE) ||
        (id == IDC_BTN_VIEW_MODE && has_doc(app) && app->view_mode == VIEW_CONTINUOUS) ||
        (id == IDC_BTN_SEARCH && app->search_bar_visible) ||
        (id == IDC_BTN_MATCH_CASE && app->search_match_case);

    COLORREF fill = active ? pal.btn_active_bg : (pressed ? pal.btn_hover : pal.surface_bg);
    COLORREF bdr  = active ? pal.btn_active_border : (pressed ? pal.border_line : pal.surface_bg);
    COLORREF fg   = disabled ? pal.border_line : (active ? pal.btn_active_fg : pal.text_primary);

    draw_round_rect(dis->hDC, dis->rcItem, spx(app, 6), fill, bdr);

    wchar_t text[64] = {0};
    GetWindowTextW(dis->hwndItem, text, 64);
    SetBkMode(dis->hDC, TRANSPARENT);
    SetTextColor(dis->hDC, fg);
    HFONT oldf = (HFONT)SelectObject(dis->hDC, app->ui_font);
    RECT tr = dis->rcItem;
    DrawTextW(dis->hDC, text, -1, &tr, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    SelectObject(dis->hDC, oldf);
}

static HWND make_btn(HWND parent, const wchar_t *text, int id) {
    return CreateWindowW(L"BUTTON", text, WS_CHILD | WS_VISIBLE | BS_OWNERDRAW, 0, 0, 10, 10, parent, (HMENU)(INT_PTR)id, NULL, NULL);
}

static void show_page_context_menu(AppState *app, int screen_x, int screen_y) {
    if (!has_doc(app)) return;
    HMENU menu = CreatePopupMenu();
    if (app->sel.char_count > 0) {
        AppendMenuW(menu, MF_STRING, IDM_COPY_TEXT, L"Copiar texto seleccionado\tCtrl+C");
        AppendMenuW(menu, MF_SEPARATOR, 0, NULL);
    }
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

            app->btn_sidebar    = make_btn(hwnd, L"Panel", IDC_BTN_SIDEBAR);
            app->btn_open       = make_btn(hwnd, L"Abrir", IDC_BTN_OPEN);
            app->btn_prev_page  = make_btn(hwnd, L"◄", IDC_BTN_PREV_PAGE);
            app->edit_page      = CreateWindowExW(0, L"EDIT", L"", WS_CHILD | WS_VISIBLE | ES_NUMBER | ES_CENTER, 0, 0, 10, 10, hwnd, (HMENU)IDC_EDIT_PAGE, NULL, NULL);
            app->lbl_total      = CreateWindowW(L"STATIC", L"/ 0", WS_CHILD | WS_VISIBLE | SS_LEFT, 0, 0, 10, 10, hwnd, (HMENU)IDC_STATIC_TOTAL, NULL, NULL);
            app->btn_next_page  = make_btn(hwnd, L"►", IDC_BTN_NEXT_PAGE);
            app->btn_zoom_out   = make_btn(hwnd, L"-", IDC_BTN_ZOOM_OUT);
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

            app->edit_search      = CreateWindowExW(0, L"EDIT", L"", WS_CHILD | ES_AUTOHSCROLL, 0, 0, 10, 10, hwnd, (HMENU)IDC_EDIT_SEARCH, NULL, NULL);
            app->btn_prev_match   = make_btn(hwnd, L"▲", IDC_BTN_PREV_MATCH);
            app->btn_next_match   = make_btn(hwnd, L"▼", IDC_BTN_NEXT_MATCH);
            app->btn_match_case   = make_btn(hwnd, L"Aa", IDC_BTN_MATCH_CASE);
            app->lbl_match        = CreateWindowW(L"STATIC", L"", WS_CHILD | SS_LEFT, 0, 0, 10, 10, hwnd, (HMENU)IDC_STATIC_MATCH, NULL, NULL);
            app->btn_close_search = make_btn(hwnd, L"✕", IDC_BTN_CLOSE_SCH);

            SendMessageW(app->edit_page, WM_SETFONT, (WPARAM)app->ui_font, TRUE);
            SendMessageW(app->lbl_total, WM_SETFONT, (WPARAM)app->ui_font, TRUE);
            SendMessageW(app->edit_search, WM_SETFONT, (WPARAM)app->ui_font, TRUE);
            SendMessageW(app->lbl_match, WM_SETFONT, (WPARAM)app->ui_font, TRUE);

            app->engine = pdf_engine_create(NIRO_MUPDF_STORE_BYTES);
            app->search = search_client_create(hwnd);
            tabs_init(&app->tabs);
            app->sidebar = sidebar_create(hwnd, app->ui_font);
            sidebar_apply_theme(app->sidebar, app->theme);
            apply_dwm_titlebar_theme(hwnd, app->theme);

            refresh_recent(app);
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
                int sh = searchbar_h(app);
                RECT bar_rc = { 0, tbh, w, tbh + th + sh };
                HBRUSH br = CreateSolidBrush(pal.surface_bg);
                FillRect(hdc, &bar_rc, br);
                DeleteObject(br);

                HPEN pen = CreatePen(PS_SOLID, 1, pal.border_line);
                HPEN op = (HPEN)SelectObject(hdc, pen);
                MoveToEx(hdc, 0, tbh + th - 1, NULL); LineTo(hdc, w, tbh + th - 1);
                if (sh > 0) {
                    MoveToEx(hdc, 0, tbh + th + sh - 1, NULL); LineTo(hdc, w, tbh + th + sh - 1);
                }
                /* Crisp 1px flat borders around borderless edit controls */
                HWND edits[2] = { app->edit_page, app->search_bar_visible ? app->edit_search : NULL };
                for (int ei = 0; ei < 2; ei++) {
                    if (!edits[ei]) continue;
                    RECT er;
                    GetWindowRect(edits[ei], &er);
                    MapWindowPoints(HWND_DESKTOP, hwnd, (LPPOINT)&er, 2);
                    InflateRect(&er, 1, 1);
                    HBRUSH ebr = CreateSolidBrush(pal.input_bg);
                    HGDIOBJ ob = SelectObject(hdc, ebr);
                    Rectangle(hdc, er.left, er.top, er.right, er.bottom);
                    SelectObject(hdc, ob);
                    DeleteObject(ebr);
                }
                SelectObject(hdc, op);
                DeleteObject(pen);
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

            if (!has_doc(app)) {
                paint_home_screen(app, hdc, vr);
            } else {
                int32_t m_count = 0;
                const SearchMatch *matches = search_client_lock_matches(app->search, &m_count);

                /* Offset viewport horizontally if sidebar is open using SetViewportOrgEx */
                POINT old_org = {0};
                if (vr.left > 0) SetViewportOrgEx(hdc, vr.left, 0, &old_org);

                if (app->view_mode == VIEW_SINGLE_PAGE) {
                    pdf_engine_paint_single_page(
                        app->engine, hdc, vr.top, vw, vh, &app->viewport,
                        app->current_page, app->scroll_x, app->scroll_y,
                        current_px_per_pt(app), app->theme,
                        matches, m_count, app->active_match, &app->sel);
                } else {
                    pdf_engine_paint_viewport(
                        app->engine, hdc, vr.top, vw, vh, &app->viewport,
                        app->scroll_x, app->scroll_y,
                        current_px_per_pt(app), app->theme,
                        app->is_thumb_tracking,
                        matches, m_count, app->active_match, &app->sel);
                }

                if (vr.left > 0) SetViewportOrgEx(hdc, old_org.x, old_org.y, NULL);
                search_client_unlock_matches(app->search);
            }

            paint_statusbar(app, hdc);
            EndPaint(hwnd, &ps);
            return 0;
        }

        case WM_LBUTTONDOWN: {
            int mx = (short)LOWORD(lParam);
            int my = (short)HIWORD(lParam);
            if (!app->is_fullscreen && hit_test_tabbar(app, mx, my, false)) return 0;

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

        case WM_MOUSEMOVE: {
            int mx = (short)LOWORD(lParam);
            int my = (short)HIWORD(lParam);

            if (app->is_dragging_splitter) {
                sidebar_set_width(app->sidebar, mx);
                layout_controls(app);
                compute_effective_zoom(app);
                update_scrollbars(app);
                InvalidateRect(app->hwnd, NULL, FALSE);
                return 0;
            }

            if (!has_doc(app)) {
                SetCursor(LoadCursorW(NULL, IDC_ARROW));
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
            if (!has_doc(app)) return 0;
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
            if (!has_doc(app)) return 0;
            short delta = GET_WHEEL_DELTA_WPARAM(wParam);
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
            }
            return 0;

        case WM_COMMAND: {
            int id = LOWORD(wParam);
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

        case WM_DESTROY:
            KillTimer(hwnd, IDT_DEFERRED_PAINT);
            KillTimer(hwnd, IDT_STATUS_MEM);
            KillTimer(hwnd, IDT_THUMB_RENDER);
            KillTimer(hwnd, IDT_SAVE_HISTORY);
            save_active_tab_state(app);
            search_client_destroy(app->search);
            app->search = NULL;
            sidebar_destroy(app->sidebar);
            app->sidebar = NULL;
            pdf_engine_destroy(app->engine);
            app->engine = NULL;
            viewport_free(&app->viewport);
            tabs_free(&app->tabs);
            if (app->edit_bg_brush) DeleteObject(app->edit_bg_brush);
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
    search_client_start(sc, pdf_path, query_w, 0, false);

    size_t peak_ui_ws = ws_idle, peak_ui_priv = priv_idle;
    size_t peak_comb_ws = ws_idle, peak_comb_priv = priv_idle;
    while (search_client_is_running(sc)) {
        size_t wu = 0, pu = 0, wkw = 0, wkp = 0;
        niro_get_process_memory_kb(&wu, &pu);
        search_client_peak_worker_mem_kb(sc, &wkw, &wkp);
        if (wu > peak_ui_ws) peak_ui_ws = wu;
        if (pu > peak_ui_priv) peak_ui_priv = pu;
        if (wu + wkw > peak_comb_ws) peak_comb_ws = wu + wkw;
        if (pu + wkp > peak_comb_priv) peak_comb_priv = pu + wkp;
        Sleep(20);
    }
    search_client_wait(sc);

    int32_t matches = search_client_match_count(sc);
    double first_ms = search_client_first_match_ms(sc);
    double total_ms = search_client_total_ms(sc);
    size_t wkr_ws = 0, wkr_priv = 0;
    search_client_peak_worker_mem_kb(sc, &wkr_ws, &wkr_priv);

    Sleep(300);
    pdf_engine_trim_memory(eng);
    size_t ws_after = 0, priv_after = 0;
    niro_get_process_memory_kb(&ws_after, &priv_after);

    BENCH_LOG("=== NIROPDF C NATIVE HITO 2.1 BENCHMARK (Private Heap + pdf_clear_xref + 64px bands) ===\n");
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
    BENCH_LOG("Startup RAM:            WS %.2f MB | Private %.2f MB\n", ws0 / 1024.0, priv0 / 1024.0);
    BENCH_LOG("After Open+Outline RAM: WS %.2f MB | Private %.2f MB\n", ws_open / 1024.0, priv_open / 1024.0);
    BENCH_LOG("After Render p.1:       WS %.2f MB | Private %.2f MB\n", ws_p0 / 1024.0, priv_p0 / 1024.0);
    BENCH_LOG("Idle RAM (trimmed):     WS %.2f MB | Private %.2f MB\n", ws_idle / 1024.0, priv_idle / 1024.0);
    BENCH_LOG("Search matches:         %d\n", matches);
    BENCH_LOG("Search 1st match:       %.2f ms\n", first_ms);
    BENCH_LOG("Search total time:      %.2f ms\n", total_ms);
    BENCH_LOG("UI Peak (search):       WS %.2f MB | Private %.2f MB\n", peak_ui_ws / 1024.0, peak_ui_priv / 1024.0);
    BENCH_LOG("Worker Peak:            WS %.2f MB | Private %.2f MB\n", wkr_ws / 1024.0, wkr_priv / 1024.0);
    BENCH_LOG("Combined Peak (UI+Wkr): WS %.2f MB | Private %.2f MB\n", peak_comb_ws / 1024.0, peak_comb_priv / 1024.0);
    BENCH_LOG("UI After Search:        WS %.2f MB | Private %.2f MB\n", ws_after / 1024.0, priv_after / 1024.0);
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

    if (argv && argc >= 2 && wcscmp(argv[1], L"--search-worker") == 0) {
        int code = run_search_worker(argc, argv);
        LocalFree(argv);
        return code;
    }

    if (argv && argc >= 4 && wcscmp(argv[1], L"--bench") == 0) {
        const wchar_t *out_file = argc >= 5 ? argv[4] : NULL;
        int code = run_benchmark(argv[2], argv[3], out_file);
        LocalFree(argv);
        return code;
    }

    enable_dpi_awareness();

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

    HWND hwnd = CreateWindowExW(
        0,
        L"NiroPdfNativeWnd",
        NIRO_APP_NAME,
        WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
        CW_USEDEFAULT, CW_USEDEFAULT, 1120, 760,
        NULL, NULL, hInstance, NULL);

    if (!hwnd) {
        if (argv) LocalFree(argv);
        return 1;
    }

    ShowWindow(hwnd, nCmdShow);
    UpdateWindow(hwnd);

    if (argv && argc >= 2 && GetFileAttributesW(argv[1]) != INVALID_FILE_ATTRIBUTES) {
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
                if (search_client_match_count(app.search) > 0 && !search_client_is_running(app.search))
                    jump_to_match(&app, app.active_match + (shift ? -1 : 1));
                else
                    execute_search(&app);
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
