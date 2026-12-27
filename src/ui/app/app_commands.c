#include "app_internal.h"

/* --- DPI & DWM Helpers --- */

void app_enable_dpi_awareness(void) {
    HMODULE user32 = GetModuleHandleW(L"user32.dll");
    if (!user32) return;
    typedef BOOL(WINAPI *SetDpiCtxFn)(DPI_AWARENESS_CONTEXT);
    SetDpiCtxFn fn = (SetDpiCtxFn)GetProcAddress(user32, "SetProcessDpiAwarenessContext");
    if (fn) fn(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
}

void app_apply_dwm_titlebar_theme(HWND hwnd, ReadingTheme theme) {
    ui_apply_dwm_titlebar(hwnd, theme);
    ui_apply_dark_scrollbars(hwnd, theme);
}

int app_spx(const AppState *app, int logical) {
    return (int)lround((double)logical * app->dpi_scale);
}

bool app_has_doc(const AppState *app) {
    return app->tabs.active_index >= 0 && pdf_engine_is_open(app->engine);
}

int app_tabbar_h(const AppState *app) { return app->is_fullscreen ? 0 : app_spx(app, TABBAR_H); }
int app_toolbar_h(const AppState *app) { return app->is_fullscreen ? 0 : app_spx(app, TOOLBAR_H); }
int app_status_h(const AppState *app) { return app->is_fullscreen ? 0 : app_spx(app, STATUSBAR_H); }
int app_top_chrome_h(const AppState *app) { return app_tabbar_h(app) + app_toolbar_h(app); }

int app_sidebar_total_x(const AppState *app) {
    if (app->is_fullscreen || !app_has_doc(app) || !sidebar_is_visible(app->sidebar))
        return 0;
    return sidebar_width(app->sidebar) + app_spx(app, SPLITTER_W);
}

double app_current_px_per_pt(const AppState *app) {
    return (96.0 / 72.0) * app->zoom * app->dpi_scale;
}

void app_get_viewport_rect(const AppState *app, RECT *out) {
    RECT rc; GetClientRect(app->hwnd, &rc);
    out->left = app_sidebar_total_x(app);
    out->top = app_top_chrome_h(app);
    out->right = rc.right;
    out->bottom = rc.bottom - app_status_h(app);
    if (out->right < out->left + 1) out->right = out->left + 1;
    if (out->bottom < out->top + 1) out->bottom = out->top + 1;
}

void app_get_viewport_size(const AppState *app, int *out_w, int *out_h) {
    RECT vr; app_get_viewport_rect(app, &vr);
    *out_w = vr.right - vr.left;
    *out_h = vr.bottom - vr.top;
}

void app_invalidate_viewport(AppState *app) {
    RECT vr; app_get_viewport_rect(app, &vr);
    InvalidateRect(app->hwnd, &vr, FALSE);
}

void app_invalidate_statusbar(AppState *app) {
    if (app->is_fullscreen) return;
    RECT rc; GetClientRect(app->hwnd, &rc);
    rc.top = rc.bottom - app_status_h(app);
    InvalidateRect(app->hwnd, &rc, FALSE);
}

void app_invalidate_chrome(AppState *app) {
    if (app->is_fullscreen) return;
    RECT rc; GetClientRect(app->hwnd, &rc);
    rc.bottom = app_top_chrome_h(app);
    InvalidateRect(app->hwnd, &rc, FALSE);
}

void app_refresh_recent(AppState *app) {
    app->recent_count = storage_load_history(app->recent, NIRO_MAX_HISTORY);
}

void app_save_current_history(AppState *app) {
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

void app_schedule_history_save(AppState *app) {
    KillTimer(app->hwnd, IDT_SAVE_HISTORY);
    SetTimer(app->hwnd, IDT_SAVE_HISTORY, 600, NULL);
}

void app_save_active_tab_state(AppState *app) {
    DocumentTab *tab = tabs_active(&app->tabs);
    if (!tab) return;
    tab->current_page = app->current_page;
    tab->zoom = app->zoom;
    tab->zoom_mode = app->zoom_mode;
    tab->view_mode = app->view_mode;
    tab->rotation_steps = app->rotation_steps;
    tab->scroll_x = app->scroll_x;
    tab->scroll_y = app->scroll_y;
    app_save_current_history(app);
}

void app_compute_effective_zoom(AppState *app) {
    if (app->zoom_mode == ZOOM_MANUAL || !app_has_doc(app) || app->viewport.page_count <= 0)
        return;
    int vw = 0, vh = 0;
    app_get_viewport_size(app, &vw, &vh);
    double margin = (app->view_mode == VIEW_SINGLE_PAGE) ? 48.0 : 28.0 * app->dpi_scale;
    double avail_w = fmax(100.0, (double)vw - margin);
    double avail_h = fmax(100.0, (double)vh - margin);

    float dw = 612.0f, dh = 792.0f;
    if (app->view_mode == VIEW_SINGLE_PAGE) {
        viewport_get_page_display_size(&app->viewport, app->current_page, &dw, &dh);
    } else if (app->view_mode == VIEW_TWO_PAGE) {
        int32_t lidx = -1, ridx = -1;
        pdf_engine_two_page_spread(app->current_page, app->viewport.page_count, &lidx, &ridx);
        float lw = 0.0f, lh = 0.0f, rw = 0.0f, rh = 0.0f;
        if (lidx >= 0) viewport_get_page_display_size(&app->viewport, lidx, &lw, &lh);
        if (ridx >= 0) viewport_get_page_display_size(&app->viewport, ridx, &rw, &rh);
        dw = lw + (ridx >= 0 ? (rw + 12.0f) : 0.0f);
        dh = lh > rh ? lh : rh;
        if (dw < 1.0f) dw = 612.0f;
        if (dh < 1.0f) dh = 792.0f;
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

void app_update_scrollbars(AppState *app) {
    if (!app_has_doc(app)) {
        int vw = 0, vh = 0;
        app_get_viewport_size(app, &vw, &vh);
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
    app_get_viewport_size(app, &vw, &vh);
    double ppp = app_current_px_per_pt(app);
    double total_w = 0.0, total_h = 0.0;

    if (app->view_mode == VIEW_SINGLE_PAGE) {
        pdf_engine_single_page_layout(&app->viewport, app->current_page, vw, vh, ppp, 24.0, 0.0, 0.0,
                                      NULL, NULL, NULL, NULL, &total_w, &total_h);
    } else if (app->view_mode == VIEW_TWO_PAGE) {
        pdf_engine_two_page_layout(&app->viewport, app->current_page, vw, vh, ppp, 24.0, 12.0, 0.0, 0.0,
                                   NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL, &total_w, &total_h);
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

void app_sync_page_box_and_title(AppState *app) {
    if (!app_has_doc(app)) {
        SetWindowTextW(app->edit_page, L"");
        SetWindowTextW(app->lbl_total, L"/ 0");
        SetWindowTextW(app->hwnd, NIRO_APP_NAME);
        return;
    }
    if (app->view_mode == VIEW_CONTINUOUS) {
        double ppp = app_current_px_per_pt(app);
        app->current_page = viewport_page_at_y_pts(&app->viewport, (float)((app->scroll_y + 20.0) / ppp));
    }
    if (app->current_page != app->last_displayed_page) {
        app->last_displayed_page = app->current_page;
        wchar_t buf[32];
        swprintf(buf, 32, L"%d", app->current_page + 1);
        SetWindowTextW(app->edit_page, buf);
        wchar_t plbl[64] = {0};
        DocumentTab *tab = tabs_active(&app->tabs);
        if (pdf_engine_format_page_label(app->engine, app->current_page, plbl, 64)) {
            wchar_t title[320];
            swprintf_s(title, 320, L"%s [%s] — %s", tab ? tab->file_name : L"", plbl, NIRO_APP_NAME);
            SetWindowTextW(app->hwnd, title);
        } else if (tab) {
            wchar_t title[320];
            swprintf_s(title, 320, L"%s — %s", tab->file_name, NIRO_APP_NAME);
            SetWindowTextW(app->hwnd, title);
        }
        sidebar_sync_page(app->sidebar, app->current_page);
    }
    wchar_t zbuf[24];
    swprintf(zbuf, 24, L"%.0f%%", app->zoom * 100.0);
    SetWindowTextW(app->btn_zoom_reset, zbuf);
}

void app_update_controls_state(AppState *app) {
    bool doc = app_has_doc(app);
    HWND doc_btns[] = {
        app->btn_sidebar, app->btn_prev_page, app->edit_page, app->btn_next_page,
        app->btn_zoom_out, app->btn_zoom_reset, app->btn_zoom_in,
        app->btn_fit_width, app->btn_fit_page, app->btn_rot_left, app->btn_rot_right,
        app->btn_view_mode, app->btn_search
    };
    for (size_t i = 0; i < sizeof(doc_btns) / sizeof(doc_btns[0]); i++) {
        EnableWindow(doc_btns[i], doc);
    }
    SetWindowTextW(app->btn_sidebar, i18n_tr(STR_TB_PANEL));
    SetWindowTextW(app->btn_open, i18n_tr(STR_TB_OPEN));
    SetWindowTextW(app->btn_fit_width, i18n_tr(STR_TB_FIT_WIDTH));
    SetWindowTextW(app->btn_fit_page, i18n_tr(STR_TB_FIT_PAGE));
    SetWindowTextW(app->btn_search, i18n_tr(STR_TB_SEARCH));
    SetWindowTextW(app->btn_view_mode,
        app->view_mode == VIEW_SINGLE_PAGE ? i18n_tr(STR_TB_SINGLE) :
        (app->view_mode == VIEW_TWO_PAGE ? i18n_tr(STR_TB_TWO_PAGE) : i18n_tr(STR_TB_CONTINUOUS)));
    SetWindowTextW(app->btn_theme, i18n_theme_name(app->theme));
    SetWindowTextW(app->btn_fullscreen, app->is_fullscreen ? i18n_tr(STR_TB_EXIT_FS) : L"F11");

    for (size_t i = 0; i < sizeof(doc_btns) / sizeof(doc_btns[0]); i++) InvalidateRect(doc_btns[i], NULL, FALSE);
    InvalidateRect(app->btn_open, NULL, FALSE);
    InvalidateRect(app->btn_theme, NULL, FALSE);
    InvalidateRect(app->btn_fullscreen, NULL, FALSE);
}

void app_rebuild_main_tooltips(AppState *app) {
    if (app->tooltip) { DestroyWindow(app->tooltip); app->tooltip = NULL; }
    app->tooltip = ui_create_tooltip(app->hwnd);
    if (!app->tooltip) return;
    ui_add_tooltip(app->tooltip, app->btn_sidebar,    i18n_tr(STR_TIP_PANEL));
    ui_add_tooltip(app->tooltip, app->btn_open,       i18n_tr(STR_TIP_OPEN));
    ui_add_tooltip(app->tooltip, app->btn_zoom_out,   i18n_tr(STR_TIP_ZOOM_OUT));
    ui_add_tooltip(app->tooltip, app->btn_zoom_reset, i18n_tr(STR_TIP_ZOOM_RESET));
    ui_add_tooltip(app->tooltip, app->btn_zoom_in,    i18n_tr(STR_TIP_ZOOM_IN));
    ui_add_tooltip(app->tooltip, app->btn_fit_width,  i18n_tr(STR_TIP_FIT_WIDTH));
    ui_add_tooltip(app->tooltip, app->btn_fit_page,   i18n_tr(STR_TIP_FIT_PAGE));
    ui_add_tooltip(app->tooltip, app->btn_rot_left,   i18n_tr(STR_TIP_ROT_LEFT));
    ui_add_tooltip(app->tooltip, app->btn_rot_right,  i18n_tr(STR_TIP_ROT_RIGHT));
    ui_add_tooltip(app->tooltip, app->btn_view_mode,  i18n_tr(STR_TIP_VIEW_MODE));
    ui_add_tooltip(app->tooltip, app->btn_search,     i18n_tr(STR_TIP_SEARCH));
    ui_add_tooltip(app->tooltip, app->btn_theme,      i18n_tr(STR_TIP_THEME));
    ui_add_tooltip(app->tooltip, app->btn_fullscreen, i18n_tr(STR_TIP_FULLSCREEN));
    ui_add_tooltip(app->tooltip, app->btn_prev_page,  i18n_tr(STR_TIP_PREV_PAGE));
    ui_add_tooltip(app->tooltip, app->edit_page,      i18n_tr(STR_TIP_EDIT_PAGE));
    ui_add_tooltip(app->tooltip, app->btn_next_page,  i18n_tr(STR_TIP_NEXT_PAGE));
}

void app_save_settings(const AppState *app) {
    AppSettings s = { app->theme, app->default_view_mode, i18n_get_setting(),
                      app->auto_crop, app->smart_dark_mode, app->auto_check_updates };
    storage_save_settings(&s);
}

void app_apply_settings(AppState *app, const AppSettings *next) {
    if (!app || !next) return;
    bool lang_changed = (next->language != i18n_get_setting());
    bool theme_changed = (next->theme != app->theme);
    bool view_changed = (next->view_mode != app->view_mode || next->view_mode != app->default_view_mode);
    bool crop_changed = (next->auto_crop != app->auto_crop);
    bool dark_changed = (next->smart_dark_mode != app->smart_dark_mode);

    app->auto_check_updates = next->auto_check_updates;
    if (lang_changed) {
        i18n_set_language(next->language);
        app_rebuild_main_tooltips(app);
        search_overlay_refresh_lang(app->search_ov);
        sidebar_refresh_lang(app->sidebar);
    }
    if (theme_changed) {
        app->theme = next->theme;
        if (app->edit_bg_brush) DeleteObject(app->edit_bg_brush);
        app->edit_bg_brush = CreateSolidBrush(niro_get_palette(app->theme).input_bg);
        app_apply_dwm_titlebar_theme(app->hwnd, app->theme);
        sidebar_apply_theme(app->sidebar, app->theme);
        search_overlay_apply_theme(app->search_ov, app->theme);
        if (appendix_win_is_open(app->appendix_win))
            appendix_win_refresh_theme(app->appendix_win, app->theme);
    }
    if (dark_changed) {
        app->smart_dark_mode = next->smart_dark_mode;
        pdf_engine_set_smart_dark_mode(app->engine, app->smart_dark_mode);
    }
    if (crop_changed) {
        app->auto_crop = next->auto_crop;
        pdf_engine_set_auto_crop(app->engine, app->auto_crop);
    }
    if (view_changed) {
        app_set_view_mode(app, next->view_mode);
    }
    app_save_settings(app);
    if (app_has_doc(app) && (crop_changed || dark_changed || theme_changed)) {
        if (crop_changed) {
            app->auto_crop = !app->auto_crop; /* toggle back once to reuse rebuild helper */
            app_toggle_auto_crop(app);
        } else {
            sidebar_invalidate_thumbs(app->sidebar);
            app_invalidate_viewport(app);
        }
    }
    app_update_controls_state(app);
    InvalidateRect(app->hwnd, NULL, FALSE);
}

void app_toggle_language(AppState *app) {
    AppLanguage next = i18n_is_en() ? LANG_ES : LANG_EN;
    i18n_set_language(next);
    app_save_settings(app);
    app_update_controls_state(app);
    app_rebuild_main_tooltips(app);
    search_overlay_refresh_lang(app->search_ov);
    sidebar_refresh_lang(app->sidebar);
    InvalidateRect(app->hwnd, NULL, FALSE);
}

void app_do_print_active(AppState *app) {
    if (!app_has_doc(app)) return;
    DocumentTab *tab = tabs_active(&app->tabs);
    const wchar_t *title = tab ? tab->file_name : NIRO_APP_NAME;
    if (print_pdf_document(app->hwnd, app->engine, title, app->current_page, app->rotation_steps)) {
        wcscpy_s(app->status_override, 256, i18n_tr(STR_STATUS_PRINTED));
        app_invalidate_statusbar(app);
    }
}

void app_clear_selection(AppState *app) {
    app->sel.page_index = -1;
    app->sel.start_char = -1;
    app->sel.char_count = 0;
    app->is_selecting_text = false;
}

void app_go_to_page(AppState *app, int32_t page_index, bool scroll_to_bottom, bool record_jump) {
    if (!app_has_doc(app)) return;
    int32_t clamped = page_index;
    if (clamped < 0) clamped = 0;
    if (clamped >= app->viewport.page_count) clamped = app->viewport.page_count - 1;

    DocumentTab *tab = tabs_active(&app->tabs);
    if (tab && (record_jump || abs(clamped - app->current_page) > 1)) {
        tab_push_back(tab, app->current_page);
    }

    if (clamped != app->current_page) {
        app_clear_selection(app);
        pdf_engine_clear_interaction_cache(app->engine);
    }

    app->current_page = clamped;
    /* Fetch actual dimensions of target page(s) BEFORE computing FitWidth/FitPage zoom */
    if (app->view_mode == VIEW_SINGLE_PAGE) {
        float rw = 0.0f, rh = 0.0f;
        if (pdf_engine_get_page_size(app->engine, clamped, &rw, &rh)) {
            viewport_update_page_size(&app->viewport, clamped, rw, rh);
        }
    } else if (app->view_mode == VIEW_TWO_PAGE) {
        int32_t lidx = -1, ridx = -1;
        pdf_engine_two_page_spread(clamped, app->viewport.page_count, &lidx, &ridx);
        float rw = 0.0f, rh = 0.0f;
        if (lidx >= 0 && pdf_engine_get_page_size(app->engine, lidx, &rw, &rh))
            viewport_update_page_size(&app->viewport, lidx, rw, rh);
        if (ridx >= 0 && pdf_engine_get_page_size(app->engine, ridx, &rw, &rh))
            viewport_update_page_size(&app->viewport, ridx, rw, rh);
    }
    app_compute_effective_zoom(app);

    if (app->view_mode == VIEW_SINGLE_PAGE || app->view_mode == VIEW_TWO_PAGE) {
        app->scroll_x = 0.0;
        if (scroll_to_bottom) {
            int vw = 0, vh = 0; app_get_viewport_size(app, &vw, &vh);
            double th = 0.0;
            if (app->view_mode == VIEW_TWO_PAGE) {
                pdf_engine_two_page_layout(&app->viewport, clamped, vw, vh, app_current_px_per_pt(app), 24.0, 12.0, 0, 0,
                                           NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL, &th);
            } else {
                pdf_engine_single_page_layout(&app->viewport, clamped, vw, vh, app_current_px_per_pt(app), 24.0, 0, 0,
                                              NULL, NULL, NULL, NULL, NULL, &th);
            }
            app->scroll_y = fmax(0.0, th - (double)vh);
        } else {
            app->scroll_y = 0.0;
        }
    } else {
        app->scroll_y = viewport_get_page_y_px(&app->viewport, clamped, app_current_px_per_pt(app)) - 8.0 * app->dpi_scale;
    }

    app_update_scrollbars(app);
    app_sync_page_box_and_title(app);
    app_invalidate_viewport(app);
    app_invalidate_statusbar(app);
    app_schedule_history_save(app);
}

void app_navigate_jump_history(AppState *app, bool back) {
    DocumentTab *tab = tabs_active(&app->tabs);
    if (!tab || !app_has_doc(app)) return;
    tab->current_page = app->current_page;
    int32_t dest = 0;
    bool ok = back ? tab_navigate_back(tab, &dest) : tab_navigate_forward(tab, &dest);
    if (ok) {
        app_go_to_page(app, dest, false, false);
    }
}

void app_layout_controls(AppState *app) {
    RECT rc; GetClientRect(app->hwnd, &rc);
    int tbh = app_tabbar_h(app);
    int th = app_toolbar_h(app);
    int sth = app_status_h(app);
    int pad = app_spx(app, 8);
    int bh = app_spx(app, 28);
    int by = tbh + (th - bh) / 2;
    int show_tb = app->is_fullscreen ? SW_HIDE : SW_SHOW;

    /* Top toolbar — matching NiroPDF v1.0.3 grouping */
    int x = pad;
    MoveWindow(app->btn_sidebar, x, by, app_spx(app, 64), bh, TRUE); x += app_spx(app, 68);
    MoveWindow(app->btn_open,    x, by, app_spx(app, 52), bh, TRUE); x += app_spx(app, 58);

    app->tb_sep_x[0] = x; x += app_spx(app, 7);
    MoveWindow(app->btn_zoom_out,   x, by, app_spx(app, 26), bh, TRUE); x += app_spx(app, 28);
    MoveWindow(app->btn_zoom_reset, x, by, app_spx(app, 48), bh, TRUE); x += app_spx(app, 50);
    MoveWindow(app->btn_zoom_in,    x, by, app_spx(app, 26), bh, TRUE); x += app_spx(app, 32);
    MoveWindow(app->btn_fit_width,  x, by, app_spx(app, 54), bh, TRUE); x += app_spx(app, 58);
    MoveWindow(app->btn_fit_page,   x, by, app_spx(app, 54), bh, TRUE); x += app_spx(app, 60);

    app->tb_sep_x[1] = x; x += app_spx(app, 7);
    MoveWindow(app->btn_rot_left,  x, by, app_spx(app, 28), bh, TRUE); x += app_spx(app, 30);
    MoveWindow(app->btn_rot_right, x, by, app_spx(app, 28), bh, TRUE); x += app_spx(app, 34);

    app->tb_sep_x[2] = x; x += app_spx(app, 7);
    MoveWindow(app->btn_view_mode, x, by, app_spx(app, 78), bh, TRUE); x += app_spx(app, 82);
    MoveWindow(app->btn_search,    x, by, app_spx(app, 62), bh, TRUE); x += app_spx(app, 68);

    app->tb_sep_x[3] = x; x += app_spx(app, 7);
    MoveWindow(app->btn_theme,      x, by, app_spx(app, 64), bh, TRUE); x += app_spx(app, 68);
    MoveWindow(app->btn_fullscreen, x, by, app_spx(app, 42), bh, TRUE); x += app_spx(app, 50);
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
    int show_pg = (!app->is_fullscreen && app_has_doc(app)) ? SW_SHOW : SW_HIDE;
    int sbh = app_spx(app, 22);
    int sby = (rc.bottom - rc.top) - sth + (sth - sbh) / 2 + 1;
    int px = app_spx(app, 8);
    MoveWindow(app->btn_prev_page, px, sby, app_spx(app, 24), sbh, TRUE); px += app_spx(app, 28);
    MoveWindow(app->edit_page,     px, sby + app_spx(app, 3), app_spx(app, 46), sbh - app_spx(app, 6), TRUE); px += app_spx(app, 52);
    MoveWindow(app->lbl_total,     px, sby + app_spx(app, 3), app_spx(app, 50), sbh - app_spx(app, 4), TRUE); px += app_spx(app, 52);
    MoveWindow(app->btn_next_page, px, sby, app_spx(app, 24), sbh, TRUE);
    ShowWindow(app->btn_prev_page, show_pg);
    ShowWindow(app->edit_page,     show_pg);
    ShowWindow(app->lbl_total,     show_pg);
    ShowWindow(app->btn_next_page, show_pg);

    /* Sidebar */
    int top_y = app_top_chrome_h(app);
    int content_h = (rc.bottom - rc.top) - top_y - sth;
    if (content_h < 1) content_h = 1;
    if (!app->is_fullscreen && app_has_doc(app) && sidebar_is_visible(app->sidebar)) {
        sidebar_layout(app->sidebar, 0, top_y, sidebar_width(app->sidebar), content_h, app->dpi_scale);
    }

    /* Floating top-right Search Overlay card */
    if (app->search_ov) {
        RECT vr; app_get_viewport_rect(app, &vr);
        search_overlay_layout(app->search_ov, vr, !app->is_fullscreen && app->search_bar_visible && app_has_doc(app));
    }
}

void app_toggle_search_bar(AppState *app, bool show) {
    if (show && !app_has_doc(app)) return;
    KillTimer(app->hwnd, IDT_SEARCH_DEBOUNCE);
    app->search_debounce_pending = false;
    app->search_bar_visible = show;
    app_layout_controls(app);
    if (show) {
        search_overlay_focus_edit(app->search_ov);
    } else {
        search_client_clear(app->search);
        app->active_match = -1;
        app->jumped_to_first_match = false;
        search_overlay_set_status(app->search_ov, L"");
        sidebar_refresh_results(app->sidebar, -1);
        SetFocus(app->hwnd);
    }
    InvalidateRect(app->btn_search, NULL, FALSE);
    app_invalidate_viewport(app);
    app_invalidate_statusbar(app);
}

void app_update_search_label(AppState *app) {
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
        HWND ed = search_overlay_get_edit(app->search_ov);
        if (ed) GetWindowTextW(ed, q, 16);
        wcscpy_s(buf, 64, q[0] ? L"0 / 0" : L"");
    } else {
        swprintf(buf, 64, L"%d / %d", app->active_match + 1, total);
    }
    search_overlay_set_status(app->search_ov, buf);
}

void app_jump_to_match(AppState *app, int32_t index) {
    int32_t count = 0;
    const SearchMatch *matches = search_client_lock_matches(app->search, &count);
    if (count > 0 && matches) {
        if (index < 0) index = count - 1;
        if (index >= count) index = 0;
        SearchMatch m = matches[index];
        search_client_unlock_matches(app->search);

        app->active_match = index;
        if (m.page_index != app->current_page) {
            app_go_to_page(app, m.page_index, false, false);
        }
        int vw = 0, vh = 0; app_get_viewport_size(app, &vw, &vh);
        double ppp = app_current_px_per_pt(app);
        if (app->view_mode == VIEW_CONTINUOUS) {
            double page_y = viewport_get_page_y_px(&app->viewport, m.page_index, ppp);
            app->scroll_y = page_y + (double)m.y0 * ppp - (double)vh * 0.35;
        } else if (app->view_mode == VIEW_TWO_PAGE) {
            double th = 0.0;
            int32_t lidx = -1, ridx = -1;
            int lx = 0, ly = 0, lw = 0, lh = 0, rx = 0, ry = 0, rw = 0, rh = 0;
            pdf_engine_two_page_layout(&app->viewport, m.page_index, vw, vh, ppp, 24.0, 12.0, 0, 0,
                                       &lidx, &ridx, &lx, &ly, &lw, &lh, &rx, &ry, &rw, &rh, NULL, &th);
            if (th > (double)vh) {
                int base_y = (m.page_index == ridx) ? ry : ly;
                app->scroll_y = (double)base_y + (double)m.y0 * ppp - (double)vh * 0.35;
            }
        } else {
            double th = 0.0;
            pdf_engine_single_page_layout(&app->viewport, m.page_index, vw, vh, ppp, 24.0, 0, 0,
                                          NULL, NULL, NULL, NULL, NULL, &th);
            if (th > (double)vh) {
                app->scroll_y = 24.0 + (double)m.y0 * ppp - (double)vh * 0.35;
            }
        }
        app_update_scrollbars(app);
        app_sync_page_box_and_title(app);
        app_update_search_label(app);
        sidebar_refresh_results(app->sidebar, app->active_match);
        app_invalidate_viewport(app);
        app_invalidate_statusbar(app);
    } else {
        search_client_unlock_matches(app->search);
    }
}

void app_execute_search(AppState *app) {
    if (!app_has_doc(app)) return;
    wchar_t q[256] = {0};
    HWND ed = search_overlay_get_edit(app->search_ov);
    if (ed) GetWindowTextW(ed, q, 256);
    if (!q[0]) {
        search_client_clear(app->search);
        app->active_match = -1;
        search_overlay_set_status(app->search_ov, L"");
        sidebar_refresh_results(app->sidebar, -1);
        app_invalidate_viewport(app);
        return;
    }
    app->active_match = 0;
    app->jumped_to_first_match = false;
    search_client_start_ex(app->search, app->engine, q, app->current_page, app->search_match_case, app->search_whole_word);
    app_update_search_label(app);
    sidebar_refresh_results(app->sidebar, 0);
}

void app_free_viewport_backbuffer(AppState *app) {
    if (!app) return;
    if (app->vp_dc) { DeleteDC(app->vp_dc); app->vp_dc = NULL; }
    if (app->vp_bmp) { DeleteObject(app->vp_bmp); app->vp_bmp = NULL; }
    app->vp_bw = 0;
    app->vp_bh = 0;
}

bool app_ensure_viewport_backbuffer(AppState *app, HDC hdc_ref, int w, int h) {
    if (!app || !hdc_ref || w < 1 || h < 1) return false;
    if (app->vp_dc && app->vp_bmp && app->vp_bw == w && app->vp_bh == h)
        return true;
    app_free_viewport_backbuffer(app);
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

void app_save_open_tabs_session(const AppState *app) {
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

void app_load_notes_for_active_doc(AppState *app, const wchar_t *file_path);

void app_switch_to_tab(AppState *app, int32_t new_idx) {
    if (new_idx == app->tabs.active_index && (new_idx == -1 || pdf_engine_is_open(app->engine)))
        return;

    app_save_active_tab_state(app);
    app_clear_selection(app);
    search_client_clear(app->search);
    app_free_viewport_backbuffer(app);
    app->active_match = -1;
    app->jumped_to_first_match = false;
    if (app->search_bar_visible) {
        app->search_bar_visible = false;
        search_overlay_set_status(app->search_ov, L"");
    }
    app->status_override[0] = L'\0';

    /* Full hibernation of outgoing document => 0 RAM for inactive tabs */
    if (app->appendix_win) { appendix_win_close(app->appendix_win); app->appendix_win = NULL; }
    app->appendix_count = 0;
    free(app->notes); app->notes = NULL; app->note_count = 0;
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
        app_refresh_recent(app);
        app_save_open_tabs_session(app);
        app_layout_controls(app);
        app_update_controls_state(app);
        app_update_scrollbars(app);
        app_sync_page_box_and_title(app);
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
                app_switch_to_tab(app, app->tabs.count > 0 ? app->tabs.active_index : -1);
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
        app_switch_to_tab(app, app->tabs.count > 0 ? app->tabs.active_index : -1);
        return;
    }

    tab->page_count = pc;
    app->appendix_count = storage_load_appendices(tab->file_path, app->appendices, NIRO_MAX_APPENDICES);
    app_load_notes_for_active_doc(app, tab->file_path);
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
    app_layout_controls(app);
    {
        float rw = 0.0f, rh = 0.0f;
        if (pdf_engine_get_page_size(app->engine, app->current_page, &rw, &rh)) {
            viewport_update_page_size(&app->viewport, app->current_page, rw, rh);
        }
    }
    app_compute_effective_zoom(app);
    app_update_scrollbars(app);
    app_sync_page_box_and_title(app);
    app_update_controls_state(app);
    if (pdf_engine_has_xfa(app->engine)) {
        wcscpy_s(app->status_override, 256, i18n_tr(STR_STATUS_XFA_DETECTED));
    } else if (pdf_engine_has_sig(app->engine)) {
        wcscpy_s(app->status_override, 256, i18n_tr(STR_STATUS_SIG_DETECTED));
    } else {
        app->status_override[0] = L'\0';
    }
    app_save_current_history(app);
    app_save_open_tabs_session(app);
    InvalidateRect(app->hwnd, NULL, FALSE);
}

void app_open_pdf_path(AppState *app, const wchar_t *path_w) {
    int32_t existing = tabs_find_by_path(&app->tabs, path_w);
    if (existing >= 0) {
        app_switch_to_tab(app, existing);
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

    app_switch_to_tab(app, idx);
}

void app_close_tab(AppState *app, int32_t idx) {
    if (idx < 0 || idx >= app->tabs.count) return;
    bool was_active = (idx == app->tabs.active_index);
    if (was_active) {
        app_save_active_tab_state(app);
        search_client_clear(app->search);
        if (app->appendix_win) { appendix_win_close(app->appendix_win); app->appendix_win = NULL; }
        app->appendix_count = 0;
        free(app->notes); app->notes = NULL; app->note_count = 0;
        pdf_engine_close(app->engine);
        sidebar_clear_document(app->sidebar);
        viewport_free(&app->viewport);
    }
    tabs_remove(&app->tabs, idx);
    app_save_open_tabs_session(app);
    if (was_active) {
        int32_t next = app->tabs.count > 0 ? app->tabs.active_index : -1;
        app->tabs.active_index = -2; /* force reload */
        app_switch_to_tab(app, next);
    } else {
        app_invalidate_chrome(app);
    }
}

void app_prompt_open_pdf(AppState *app) {
    wchar_t file_buf[MAX_PATH * 2] = {0};
    OPENFILENAMEW ofn; memset(&ofn, 0, sizeof(ofn));
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = app->hwnd;
    ofn.lpstrFilter = L"Documentos PDF (*.pdf)\0*.pdf\0Todos los archivos (*.*)\0*.*\0";
    ofn.lpstrFile = file_buf;
    ofn.nMaxFile = MAX_PATH * 2;
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST;
    if (GetOpenFileNameW(&ofn)) {
        app_open_pdf_path(app, file_buf);
    }
}

void app_set_view_mode(AppState *app, ViewMode mode) {
    app->view_mode = mode;
    app->default_view_mode = mode;
    app_save_settings(app);

    DocumentTab *tab = tabs_active(&app->tabs);
    if (tab) tab->view_mode = mode;

    if (app_has_doc(app)) {
        if (mode == VIEW_TWO_PAGE) {
            int32_t lidx = -1, ridx = -1;
            pdf_engine_two_page_spread(app->current_page, app->viewport.page_count, &lidx, &ridx);
            float rw = 0.0f, rh = 0.0f;
            if (lidx >= 0 && pdf_engine_get_page_size(app->engine, lidx, &rw, &rh))
                viewport_update_page_size(&app->viewport, lidx, rw, rh);
            if (ridx >= 0 && pdf_engine_get_page_size(app->engine, ridx, &rw, &rh))
                viewport_update_page_size(&app->viewport, ridx, rw, rh);
        }
        app_compute_effective_zoom(app);
        if (mode == VIEW_SINGLE_PAGE || mode == VIEW_TWO_PAGE) {
            app->scroll_x = 0.0;
            app->scroll_y = 0.0;
        } else {
            app->scroll_y = viewport_get_page_y_px(&app->viewport, app->current_page, app_current_px_per_pt(app)) - 8.0 * app->dpi_scale;
        }
        app_update_scrollbars(app);
        app_sync_page_box_and_title(app);
        app_invalidate_viewport(app);
        app_invalidate_statusbar(app);
    }
    app_update_controls_state(app);
}

void app_toggle_auto_crop(AppState *app) {
    app->auto_crop = !app->auto_crop;
    app_save_settings(app);
    pdf_engine_set_auto_crop(app->engine, app->auto_crop);
    if (app_has_doc(app)) {
        float p0w = 612.0f, p0h = 792.0f;
        pdf_engine_get_page_size(app->engine, 0, &p0w, &p0h);
        int32_t pc = app->viewport.page_count;
        viewport_free(&app->viewport);
        viewport_init(&app->viewport, pc, p0w, p0h);
        viewport_set_rotation(&app->viewport, app->rotation_steps);
        if (app->view_mode == VIEW_TWO_PAGE) {
            int32_t lidx = -1, ridx = -1;
            pdf_engine_two_page_spread(app->current_page, pc, &lidx, &ridx);
            float rw = 0.0f, rh = 0.0f;
            if (lidx >= 0 && pdf_engine_get_page_size(app->engine, lidx, &rw, &rh))
                viewport_update_page_size(&app->viewport, lidx, rw, rh);
            if (ridx >= 0 && pdf_engine_get_page_size(app->engine, ridx, &rw, &rh))
                viewport_update_page_size(&app->viewport, ridx, rw, rh);
        } else {
            float rw = 0.0f, rh = 0.0f;
            if (pdf_engine_get_page_size(app->engine, app->current_page, &rw, &rh))
                viewport_update_page_size(&app->viewport, app->current_page, rw, rh);
        }
        app_compute_effective_zoom(app);
        app_update_scrollbars(app);
        app_sync_page_box_and_title(app);
        sidebar_invalidate_thumbs(app->sidebar);
        app_invalidate_viewport(app);
        app_invalidate_statusbar(app);
    }
}

void app_toggle_smart_dark_mode(AppState *app) {
    app->smart_dark_mode = !app->smart_dark_mode;
    app_save_settings(app);
    pdf_engine_set_smart_dark_mode(app->engine, app->smart_dark_mode);
    sidebar_invalidate_thumbs(app->sidebar);
    app_invalidate_viewport(app);
}

void app_cycle_theme(AppState *app) {
    app->theme = (ReadingTheme)(((int)app->theme + 1) % 3);
    app_save_settings(app);

    if (app->edit_bg_brush) DeleteObject(app->edit_bg_brush);
    ThemePalette pal = niro_get_palette(app->theme);
    app->edit_bg_brush = CreateSolidBrush(pal.input_bg);

    app_apply_dwm_titlebar_theme(app->hwnd, app->theme);
    sidebar_apply_theme(app->sidebar, app->theme);
    search_overlay_apply_theme(app->search_ov, app->theme);
    if (appendix_win_is_open(app->appendix_win))
        appendix_win_refresh_theme(app->appendix_win, app->theme);
    app_update_controls_state(app);
    InvalidateRect(app->hwnd, NULL, FALSE);
}

void app_set_zoom_mode(AppState *app, ZoomMode zm) {
    if (!app_has_doc(app)) return;
    app->zoom_mode = zm;
    app_compute_effective_zoom(app);
    app_update_scrollbars(app);
    app_sync_page_box_and_title(app);
    app_invalidate_viewport(app);
    app_invalidate_statusbar(app);
    app_update_controls_state(app);
    app_schedule_history_save(app);
}

void app_set_manual_zoom(AppState *app, double new_zoom) {
    if (!app_has_doc(app)) return;
    app->zoom_mode = ZOOM_MANUAL;
    if (new_zoom < 0.25) new_zoom = 0.25;
    if (new_zoom > 6.0) new_zoom = 6.0;
    double old_ppp = app_current_px_per_pt(app);
    app->zoom = new_zoom;
    double new_ppp = app_current_px_per_pt(app);
    if (app->view_mode == VIEW_CONTINUOUS && old_ppp > 0.0) {
        app->scroll_y *= (new_ppp / old_ppp);
    }
    app_update_scrollbars(app);
    app_sync_page_box_and_title(app);
    app_invalidate_viewport(app);
    app_invalidate_statusbar(app);
    app_update_controls_state(app);
    app_schedule_history_save(app);
}

void app_rotate_by(AppState *app, int delta) {
    if (!app_has_doc(app)) return;
    app->rotation_steps = ((app->rotation_steps + delta) % 4 + 4) % 4;
    viewport_set_rotation(&app->viewport, app->rotation_steps);
    app_compute_effective_zoom(app);
    app_update_scrollbars(app);
    app_sync_page_box_and_title(app);
    app_invalidate_viewport(app);
    app_invalidate_statusbar(app);
    app_schedule_history_save(app);
}

void app_toggle_fullscreen(AppState *app) {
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
        if (app->pre_fs_sidebar && app_has_doc(app)) {
            sidebar_set_visible(app->sidebar, true, app->engine, app->viewport.page_count, app->current_page);
        }
    }
    app_layout_controls(app);
    app_compute_effective_zoom(app);
    app_update_scrollbars(app);
    app_update_controls_state(app);
    InvalidateRect(app->hwnd, NULL, FALSE);
}

void app_copy_selected_text(AppState *app) {
    if (!app_has_doc(app) || app->sel.char_count <= 0) return;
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
        swprintf(app->status_override, 256, i18n_tr(STR_STATUS_COPIED), wcslen(txt));
        app_invalidate_statusbar(app);
    }
    free(txt);
}

