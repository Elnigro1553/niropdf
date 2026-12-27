#include "app_internal.h"

AppState *g_app = NULL;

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
            i18n_set_language(settings.language);
            app->theme = settings.theme;
            app->default_view_mode = settings.view_mode; /* Defaults to VIEW_SINGLE_PAGE */
            app->auto_crop = settings.auto_crop;
            app->smart_dark_mode = settings.smart_dark_mode;
            app->view_mode = app->default_view_mode;
            app->zoom = 1.0;
            app->zoom_mode = ZOOM_FIT_WIDTH;
            app->active_match = -1;
            app->last_displayed_page = -1;
            app->sel.page_index = -1;

            app->ui_font = CreateFontW(-app_spx(app, 12), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
            app->ui_font_bold = CreateFontW(-app_spx(app, 12), 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
                DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
            app->title_font = CreateFontW(-app_spx(app, 26), 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
                DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
            app->edit_bg_brush = CreateSolidBrush(niro_get_palette(app->theme).input_bg);
            app->hover_tab_zone = -2;

            app->btn_sidebar    = app_make_btn(hwnd, i18n_tr(STR_TB_PANEL), IDC_BTN_SIDEBAR);
            app->btn_open       = app_make_btn(hwnd, i18n_tr(STR_TB_OPEN), IDC_BTN_OPEN);
            app->btn_prev_page  = app_make_btn(hwnd, L"◄", IDC_BTN_PREV_PAGE);
            app->edit_page      = CreateWindowExW(0, L"EDIT", L"", WS_CHILD | ES_AUTOHSCROLL | ES_CENTER, 0, 0, 10, 10, hwnd, (HMENU)IDC_EDIT_PAGE, NULL, NULL);
            app->lbl_total      = CreateWindowW(L"STATIC", L"/ 0", WS_CHILD | SS_LEFT, 0, 0, 10, 10, hwnd, (HMENU)IDC_STATIC_TOTAL, NULL, NULL);
            app->btn_next_page  = app_make_btn(hwnd, L"►", IDC_BTN_NEXT_PAGE);
            app->btn_zoom_out   = app_make_btn(hwnd, L"−", IDC_BTN_ZOOM_OUT);
            app->btn_zoom_reset = app_make_btn(hwnd, L"100%", IDC_BTN_ZOOM_RESET);
            app->btn_zoom_in    = app_make_btn(hwnd, L"+", IDC_BTN_ZOOM_IN);
            app->btn_fit_width  = app_make_btn(hwnd, i18n_tr(STR_TB_FIT_WIDTH), IDC_BTN_FIT_WIDTH);
            app->btn_fit_page   = app_make_btn(hwnd, i18n_tr(STR_TB_FIT_PAGE), IDC_BTN_FIT_PAGE);
            app->btn_rot_left   = app_make_btn(hwnd, L"⟲", IDC_BTN_ROT_LEFT);
            app->btn_rot_right  = app_make_btn(hwnd, L"⟳", IDC_BTN_ROT_RIGHT);
            app->btn_view_mode  = app_make_btn(hwnd, i18n_tr(STR_TB_SINGLE), IDC_BTN_VIEW_MODE);
            app->btn_search     = app_make_btn(hwnd, i18n_tr(STR_TB_SEARCH), IDC_BTN_SEARCH);
            app->btn_theme      = app_make_btn(hwnd, i18n_theme_name(app->theme), IDC_BTN_THEME);
            app->btn_fullscreen = app_make_btn(hwnd, L"F11", IDC_BTN_FULLSCREEN);

            SendMessageW(app->edit_page, WM_SETFONT, (WPARAM)app->ui_font, TRUE);
            SendMessageW(app->lbl_total, WM_SETFONT, (WPARAM)app->ui_font, TRUE);

            app->search_ov = search_overlay_create(hwnd, app->ui_font, app->theme, app->dpi_scale);
            app_rebuild_main_tooltips(app);

            app->engine = pdf_engine_create(NIRO_MUPDF_STORE_BYTES);
            pdf_engine_set_auto_crop(app->engine, app->auto_crop);
            pdf_engine_set_smart_dark_mode(app->engine, app->smart_dark_mode);
            app->search = search_client_create(hwnd);
            tabs_init(&app->tabs);
            app->sidebar = sidebar_create(hwnd, app->ui_font);
            sidebar_set_search_client(app->sidebar, app->search);
            sidebar_apply_theme(app->sidebar, app->theme);
            app_apply_dwm_titlebar_theme(hwnd, app->theme);

            app_refresh_recent(app);
            app->session_count = storage_load_sessions(app->sessions, NIRO_MAX_SESSIONS);
            app->active_session_idx = -1;
            DragAcceptFiles(hwnd, TRUE);
            SetTimer(hwnd, IDT_STATUS_MEM, 500, NULL);
            SetTimer(hwnd, IDT_THUMB_RENDER, 30, NULL);

            app_layout_controls(app);
            app_update_controls_state(app);
            return 0;
        }

        case WM_DRAWITEM:
            app_draw_owner_button(app, (const DRAWITEMSTRUCT *)lParam);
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
            app_layout_controls(app);
            app_compute_effective_zoom(app);
            app_update_scrollbars(app);
            app_sync_page_box_and_title(app);
            app_invalidate_chrome(app);
            app_invalidate_viewport(app);
            app_invalidate_statusbar(app);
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
                app_paint_tabbar(app, hdc, w);

                int tbh = app_tabbar_h(app);
                int th = app_toolbar_h(app);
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
                    MoveToEx(hdc, sx, tbh + app_spx(app, 9), NULL);
                    LineTo(hdc, sx, tbh + th - app_spx(app, 9));
                }
                SelectObject(hdc, op);
                DeleteObject(pen);

                /* Active document filename aligned right in toolbar */
                DocumentTab *tab = tabs_active(&app->tabs);
                if (tab && app->tb_title_x < w - app_spx(app, 80)) {
                    RECT tr = { app->tb_title_x, tbh, w - app_spx(app, 12), tbh + th };
                    SetBkMode(hdc, TRANSPARENT);
                    SetTextColor(hdc, pal.text_secondary);
                    HFONT of = (HFONT)SelectObject(hdc, app->ui_font);
                    DrawTextW(hdc, tab->file_name, -1, &tr, DT_RIGHT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
                    SelectObject(hdc, of);
                }
            }

            RECT vr; app_get_viewport_rect(app, &vr);
            int vw = vr.right - vr.left;
            int vh = vr.bottom - vr.top;

            if (!app->is_fullscreen && app_has_doc(app) && sidebar_is_visible(app->sidebar)) {
                int sw = sidebar_width(app->sidebar);
                RECT split = { sw, vr.top, sw + app_spx(app, SPLITTER_W), vr.bottom };
                HBRUSH sbr = CreateSolidBrush(pal.border_line);
                FillRect(hdc, &split, sbr);
                DeleteObject(sbr);
            }

            bool use_nc_direct = app_has_doc(app) && pdf_engine_get_nirocore(app->engine) != NULL;
            if (use_nc_direct) app_free_viewport_backbuffer(app);
            bool use_bb = !use_nc_direct && app_ensure_viewport_backbuffer(app, hdc, vw, vh);
            HDC target_dc = use_bb ? app->vp_dc : hdc;
            int target_y  = use_bb ? 0 : vr.top;
            RECT home_rc  = use_bb ? (RECT){ 0, 0, vw, vh } : vr;

            if (!app_has_doc(app)) {
                app_paint_home_screen(app, target_dc, home_rc);
            } else {
                int32_t m_count = 0;
                const SearchMatch *matches = search_client_lock_matches(app->search, &m_count);

                POINT old_org = {0};
                if (!use_bb && vr.left > 0) SetViewportOrgEx(hdc, vr.left, 0, &old_org);

                if (app->view_mode == VIEW_SINGLE_PAGE) {
                    pdf_engine_paint_single_page(
                        app->engine, target_dc, target_y, vw, vh, &app->viewport,
                        app->current_page, app->scroll_x, app->scroll_y,
                        app_current_px_per_pt(app), app->theme,
                        matches, m_count, app->active_match, &app->sel);
                } else if (app->view_mode == VIEW_TWO_PAGE) {
                    pdf_engine_paint_two_page(
                        app->engine, target_dc, target_y, vw, vh, &app->viewport,
                        app->current_page, app->scroll_x, app->scroll_y,
                        app_current_px_per_pt(app), app->theme,
                        matches, m_count, app->active_match, &app->sel);
                } else {
                    pdf_engine_paint_viewport(
                        app->engine, target_dc, target_y, vw, vh, &app->viewport,
                        app->scroll_x, app->scroll_y,
                        app_current_px_per_pt(app), app->theme,
                        app->is_thumb_tracking,
                        matches, m_count, app->active_match, &app->sel);
                }

                if (!use_bb && vr.left > 0) SetViewportOrgEx(hdc, old_org.x, old_org.y, NULL);
                search_client_unlock_matches(app->search);
            }

            if (use_bb) {
                /* Single atomic BitBlt eliminates visible top-to-bottom tearing */
                BitBlt(hdc, vr.left, vr.top, vw, vh, app->vp_dc, 0, 0, SRCCOPY);
            }
            if (app->snapshot_mode && app->is_dragging_snapshot) {
                int sx0 = (app->snap_start.x < app->snap_cur.x ? app->snap_start.x : app->snap_cur.x) + vr.left;
                int sx1 = (app->snap_start.x < app->snap_cur.x ? app->snap_cur.x : app->snap_start.x) + vr.left;
                int sy0 = (app->snap_start.y < app->snap_cur.y ? app->snap_start.y : app->snap_cur.y) + vr.top;
                int sy1 = (app->snap_start.y < app->snap_cur.y ? app->snap_cur.y : app->snap_start.y) + vr.top;
                HPEN sp = CreatePen(PS_DASH, 1, RGB(37, 99, 235));
                HPEN op = (HPEN)SelectObject(hdc, sp);
                HBRUSH ob = (HBRUSH)SelectObject(hdc, GetStockObject(NULL_BRUSH));
                Rectangle(hdc, sx0, sy0, sx1, sy1);
                SelectObject(hdc, ob); SelectObject(hdc, op); DeleteObject(sp);
            }
            if (use_bb || use_nc_direct) {
                SetTimer(hwnd, IDT_FREE_BACKBUF, 500, NULL);
            }

            app_paint_statusbar(app, hdc);
            EndPaint(hwnd, &ps);
            return 0;
        }

        case WM_LBUTTONDOWN: {
            int mx = (short)LOWORD(lParam);
            int my = (short)HIWORD(lParam);
            POINT pt = { mx, my };
            if (!app->is_fullscreen) {
                if (PtInRect(&app->status_pause_rc, pt)) { app_toggle_pause_session(app); return 0; }
                if (PtInRect(&app->status_stop_rc, pt))  { app_stop_active_session(app); return 0; }
                if (PtInRect(&app->status_sess_rc, pt))  { app_show_quick_sessions_menu(app); return 0; }
                if (app_hit_test_tabbar(app, mx, my, false)) return 0;
            }

            if (!app->is_fullscreen && app_has_doc(app) && sidebar_is_visible(app->sidebar)) {
                int sw = sidebar_width(app->sidebar);
                int spw = app_spx(app, SPLITTER_W);
                if (mx >= sw && mx <= sw + spw && my >= app_top_chrome_h(app)) {
                    app->is_dragging_splitter = true;
                    SetCapture(hwnd);
                    return 0;
                }
            }

            if (!app_has_doc(app)) {
                app_handle_home_click(app, mx, my);
                return 0;
            }

            RECT vr; app_get_viewport_rect(app, &vr);
            if (mx >= vr.left && mx < vr.right && my >= vr.top && my < vr.bottom) {
                SetFocus(hwnd);
                int vx = mx - vr.left;
                int vy = my - vr.top;
                if (app->snapshot_mode) {
                    app->is_dragging_snapshot = true;
                    app->snap_start = (POINT){ vx, vy };
                    app->snap_cur = app->snap_start;
                    SetCapture(hwnd);
                    return 0;
                }
                app->mouse_down_pt.x = vx;
                app->mouse_down_pt.y = vy;

                int32_t pidx = -1;
                float px = 0, py = 0;
                if (pdf_engine_viewport_to_page_pt(
                        app->engine, &app->viewport, app->view_mode, app->current_page,
                        vr.right - vr.left, vr.bottom - vr.top,
                        app->scroll_x, app->scroll_y, app_current_px_per_pt(app),
                        vx, vy, &pidx, &px, &py))
                {
                    PdfLinkTarget lnk;
                    app->has_pending_link = pdf_engine_hit_test_link(app->engine, pidx, px, py, &lnk);
                    if (app->has_pending_link) app->pending_link = lnk;

                    int32_t cidx = pdf_engine_hit_test_char(app->engine, pidx, px, py, 12.0f);
                    app_clear_selection(app);
                    if (cidx >= 0) {
                        app->is_selecting_text = true;
                        app->sel_anchor_char = cidx;
                        app->sel_page_index = pidx;
                        SetCapture(hwnd);
                    }
                    app_invalidate_viewport(app);
                } else {
                    app_clear_selection(app);
                    app_invalidate_viewport(app);
                }
            }
            return 0;
        }

        case WM_LBUTTONDBLCLK: {
            if (!app_has_doc(app)) return 0;
            RECT vr; app_get_viewport_rect(app, &vr);
            int mx = (short)LOWORD(lParam);
            int my = (short)HIWORD(lParam);
            if (mx >= vr.left && mx < vr.right && my >= vr.top && my < vr.bottom) {
                int32_t pidx = -1;
                float px = 0, py = 0;
                if (pdf_engine_viewport_to_page_pt(
                        app->engine, &app->viewport, app->view_mode, app->current_page,
                        vr.right - vr.left, vr.bottom - vr.top,
                        app->scroll_x, app->scroll_y, app_current_px_per_pt(app),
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
                        app_invalidate_viewport(app);
                    }
                }
            }
            return 0;
        }

        case WM_MBUTTONDOWN: {
            int mx = (short)LOWORD(lParam);
            int my = (short)HIWORD(lParam);
            if (!app->is_fullscreen) app_hit_test_tabbar(app, mx, my, true);
            return 0;
        }

        case WM_MOUSELEAVE:
            app->tracking_mouse = false;
            if (app->hover_tab_zone != -2) {
                app->hover_tab_zone = -2;
                if (!app->is_fullscreen) {
                    RECT tr = { 0, 0, 4096, app_tabbar_h(app) };
                    InvalidateRect(hwnd, &tr, FALSE);
                }
            }
            if (app->home_hover_kind != HOME_HIT_NONE) {
                app->home_hover_kind = HOME_HIT_NONE;
                app->home_hover_idx = -1;
                if (!app_has_doc(app)) app_invalidate_viewport(app);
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
                app_layout_controls(app);
                app_compute_effective_zoom(app);
                app_update_scrollbars(app);
                InvalidateRect(app->hwnd, NULL, FALSE);
                return 0;
            }

            if (!app->is_fullscreen) {
                int z = app_tabbar_zone_at(app, mx, my);
                if (z != app->hover_tab_zone) {
                    app->hover_tab_zone = z;
                    RECT rc; GetClientRect(hwnd, &rc);
                    RECT tr = { 0, 0, rc.right, app_tabbar_h(app) };
                    InvalidateRect(hwnd, &tr, FALSE);
                }
                if (z != -2) {
                    SetCursor(LoadCursorW(NULL, IDC_HAND));
                    return 0;
                }
            }

            if (!app_has_doc(app)) {
                int hk = HOME_HIT_NONE, hi = -1;
                app_home_hit_test(app, mx, my, &hk, &hi);
                if (hk != app->home_hover_kind || hi != app->home_hover_idx) {
                    app->home_hover_kind = hk;
                    app->home_hover_idx = hi;
                    app_invalidate_viewport(app);
                }
                SetCursor(LoadCursorW(NULL, hk != HOME_HIT_NONE ? IDC_HAND : IDC_ARROW));
                return 0;
            }

            if (!app->is_fullscreen && sidebar_is_visible(app->sidebar)) {
                int sw = sidebar_width(app->sidebar);
                if (mx >= sw && mx <= sw + app_spx(app, SPLITTER_W) && my >= app_top_chrome_h(app)) {
                    SetCursor(LoadCursorW(NULL, IDC_SIZEWE));
                    return 0;
                }
            }

            RECT vr; app_get_viewport_rect(app, &vr);
            if (app->snapshot_mode && app->is_dragging_snapshot && (wParam & MK_LBUTTON)) {
                app->snap_cur = (POINT){ mx - vr.left, my - vr.top };
                SetCursor(LoadCursorW(NULL, IDC_CROSS));
                app_invalidate_viewport(app);
                return 0;
            }
            if (app->snapshot_mode && mx >= vr.left && mx < vr.right && my >= vr.top && my < vr.bottom) {
                SetCursor(LoadCursorW(NULL, IDC_CROSS));
                return 0;
            }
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
                        app->scroll_x, app->scroll_y, app_current_px_per_pt(app),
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
                            app_invalidate_viewport(app);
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
                        app->scroll_x, app->scroll_y, app_current_px_per_pt(app),
                        mx - vr.left, my - vr.top, &pidx, &px, &py))
                {
                    PdfLinkTarget lnk;
                    if (pdf_engine_hit_test_link(app->engine, pidx, px, py, &lnk)) {
                        SetCursor(LoadCursorW(NULL, IDC_HAND));
                        if (lnk.is_internal) {
                            if (app->hover_link_page != lnk.target_page) {
                                app->hover_link_page = lnk.target_page;
                                pdf_engine_get_page_preview(app->engine, lnk.target_page, app->hover_link_preview, 64);
                            }
                            wchar_t plbl[32] = {0};
                            if (pdf_engine_format_page_label(app->engine, lnk.target_page, plbl, 32)) {
                                swprintf_s(app->status_override, 256, L"→ %s (p.%d)%s%s",
                                           plbl, lnk.target_page + 1,
                                           app->hover_link_preview[0] ? L" · " : L"", app->hover_link_preview);
                            } else if (app->hover_link_preview[0]) {
                                swprintf_s(app->status_override, 256, L"→ p.%d · %s",
                                           lnk.target_page + 1, app->hover_link_preview);
                            } else {
                                swprintf(app->status_override, 256, i18n_tr(STR_STATUS_LINK_INT), lnk.target_page + 1);
                            }
                        } else {
                            wchar_t *uw = niro_utf8_to_wide(lnk.uri);
                            swprintf(app->status_override, 256, i18n_tr(STR_STATUS_LINK_EXT), uw ? uw : L"");
                            free(uw);
                        }
                        app_invalidate_statusbar(app);
                        return 0;
                    }
                    app->hover_link_page = -1;
                    int32_t cidx = pdf_engine_hit_test_char(app->engine, pidx, px, py, 6.0f);
                    SetCursor(LoadCursorW(NULL, cidx >= 0 ? IDC_IBEAM : IDC_ARROW));
                    /* Hover tooltip over study highlights */
                    const wchar_t *hover_note = NULL;
                    if (app->notes && app->note_count > 0) {
                        for (int32_t ni = 0; ni < app->note_count; ni++) {
                            const StudyNote *sn = &app->notes[ni];
                            if (sn->page_index == pidx && px >= sn->x0 && px <= sn->x1 && py >= sn->y0 && py <= sn->y1) {
                                hover_note = sn->text[0] ? sn->text : i18n_tr(STR_SB_NOTE_NO_TEXT);
                                break;
                            }
                        }
                    }
                    if (hover_note) {
                        app->hover_note_active = true;
                        swprintf_s(app->status_override, 256, L"📝 %s", hover_note);
                        app_invalidate_statusbar(app);
                        return 0;
                    }
                    if (app->hover_note_active || app->status_override[0]) {
                        app->hover_note_active = false;
                        app->status_override[0] = L'\0';
                        app_invalidate_statusbar(app);
                    }
                    return 0;
                }
            }
            SetCursor(LoadCursorW(NULL, IDC_ARROW));
            return 0;
        }

        case WM_LBUTTONUP: {
            if (app->is_dragging_snapshot) {
                app->is_dragging_snapshot = false;
                app->snapshot_mode = false;
                ReleaseCapture();
                RECT sr = { app->snap_start.x, app->snap_start.y, app->snap_cur.x, app->snap_cur.y };
                app_invalidate_viewport(app);
                app_copy_snapshot_rect(app, sr);
                return 0;
            }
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
                RECT vr; app_get_viewport_rect(app, &vr);
                int vx = (short)LOWORD(lParam) - vr.left;
                int vy = (short)HIWORD(lParam) - vr.top;
                int dx = vx - app->mouse_down_pt.x;
                int dy = vy - app->mouse_down_pt.y;
                PdfLinkTarget lnk = app->pending_link;
                app->has_pending_link = false;
                if (dx * dx + dy * dy <= 16) {
                    if (lnk.is_internal) {
                        app_go_to_page(app, lnk.target_page, false, true);
                    } else if (lnk.uri[0]) {
                        wchar_t *uw = niro_utf8_to_wide(lnk.uri);
                        if (uw) {
                            if (!niro_is_safe_external_uri(uw)) {
                                wcscpy_s(app->status_override, 256, i18n_tr(STR_MSG_LINK_BLOCKED));
                                app_invalidate_statusbar(app);
                            } else {
                                wchar_t preview[464];
                                size_t ulen = wcslen(uw);
                                if (ulen > 460) {
                                    wcsncpy_s(preview, 464, uw, 460);
                                    preview[460] = L'\x2026';
                                    preview[461] = L'\0';
                                } else {
                                    wcsncpy_s(preview, 464, uw, _TRUNCATE);
                                }
                                wchar_t qbuf[640];
                                swprintf_s(qbuf, 640, i18n_tr(STR_MSG_OPEN_LINK_CONFIRM_FMT), preview);
                                if (MessageBoxW(hwnd, qbuf, NIRO_APP_NAME, MB_YESNO | MB_ICONQUESTION) == IDYES) {
                                    ShellExecuteW(hwnd, L"open", uw, NULL, NULL, SW_SHOWNORMAL);
                                }
                            }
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
            RECT vr; app_get_viewport_rect(app, &vr);
            if (app_has_doc(app) && mx >= vr.left && mx < vr.right && my >= vr.top && my < vr.bottom) {
                POINT pt = { mx, my };
                ClientToScreen(hwnd, &pt);
                app_show_page_context_menu(app, pt.x, pt.y);
                return 0;
            }
            break;
        }

        case WM_XBUTTONDOWN: {
            if (app_has_doc(app)) {
                WORD btn = GET_XBUTTON_WPARAM(wParam);
                if (btn == XBUTTON1) { app_navigate_jump_history(app, true); return TRUE; }
                if (btn == XBUTTON2) { app_navigate_jump_history(app, false); return TRUE; }
            }
            break;
        }

        case WM_VSCROLL: {
            if (!app_has_doc(app)) {
                int vw = 0, vh = 0; app_get_viewport_size(app, &vw, &vh);
                SCROLLINFO si; memset(&si, 0, sizeof(si)); si.cbSize = sizeof(si); si.fMask = SIF_ALL;
                GetScrollInfo(hwnd, SB_VERT, &si);
                switch (LOWORD(wParam)) {
                    case SB_LINEUP:   app->home_scroll_y -= app_spx(app, 48); break;
                    case SB_LINEDOWN: app->home_scroll_y += app_spx(app, 48); break;
                    case SB_PAGEUP:   app->home_scroll_y -= (int)((double)vh * 0.85); break;
                    case SB_PAGEDOWN: app->home_scroll_y += (int)((double)vh * 0.85); break;
                    case SB_THUMBTRACK:
                    case SB_THUMBPOSITION: app->home_scroll_y = si.nTrackPos; break;
                    default: return 0;
                }
                app_update_scrollbars(app);
                app_invalidate_viewport(app);
                return 0;
            }
            int vw = 0, vh = 0; app_get_viewport_size(app, &vw, &vh);
            double ppp = app_current_px_per_pt(app);
            double total_h = (app->view_mode == VIEW_CONTINUOUS)
                ? viewport_total_height_px(&app->viewport, ppp) : 0.0;
            if (app->view_mode == VIEW_SINGLE_PAGE) {
                pdf_engine_single_page_layout(&app->viewport, app->current_page, vw, vh, ppp, 24.0, 0, 0,
                                              NULL, NULL, NULL, NULL, NULL, &total_h);
            } else if (app->view_mode == VIEW_TWO_PAGE) {
                pdf_engine_two_page_layout(&app->viewport, app->current_page, vw, vh, ppp, 24.0, 12.0, 0, 0,
                                           NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL, &total_h);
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
                        app_invalidate_viewport(app);
                    }
                    break;
                default: return 0;
            }
            app->scroll_y = new_y;
            app_update_scrollbars(app);
            app_sync_page_box_and_title(app);
            app_invalidate_viewport(app);
            app_invalidate_statusbar(app);
            return 0;
        }

        case WM_HSCROLL: {
            if (!app_has_doc(app)) return 0;
            int vw = 0, vh = 0; app_get_viewport_size(app, &vw, &vh);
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
            app_update_scrollbars(app);
            app_invalidate_viewport(app);
            return 0;
        }

        case WM_MOUSEWHEEL: {
            short delta = GET_WHEEL_DELTA_WPARAM(wParam);
            if (!app_has_doc(app)) {
                app->home_scroll_y -= (int)lround((double)delta * 0.7 * app->dpi_scale);
                app_update_scrollbars(app);
                app_invalidate_viewport(app);
                return 0;
            }
            if (GET_KEYSTATE_WPARAM(wParam) & MK_CONTROL) {
                app_set_manual_zoom(app, app->zoom * (delta > 0 ? 1.15 : (1.0 / 1.15)));
                return 0;
            }

            if (app->view_mode == VIEW_SINGLE_PAGE || app->view_mode == VIEW_TWO_PAGE) {
                int vw = 0, vh = 0; app_get_viewport_size(app, &vw, &vh);
                double th = 0.0;
                int step = (app->view_mode == VIEW_TWO_PAGE) ? 2 : 1;
                if (app->view_mode == VIEW_TWO_PAGE) {
                    pdf_engine_two_page_layout(&app->viewport, app->current_page, vw, vh, app_current_px_per_pt(app), 24.0, 12.0, 0, 0,
                                               NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL, &th);
                } else {
                    pdf_engine_single_page_layout(&app->viewport, app->current_page, vw, vh, app_current_px_per_pt(app), 24.0, 0, 0,
                                                  NULL, NULL, NULL, NULL, NULL, &th);
                }
                double max_y = fmax(0.0, th - (double)vh);
                if (delta < 0 && app->scroll_y >= max_y - 1.0) {
                    if (app->current_page + step < app->viewport.page_count || (step == 2 && app->current_page < app->viewport.page_count - 1))
                        app_go_to_page(app, app->current_page + step, false, false);
                    return 0;
                }
                if (delta > 0 && app->scroll_y <= 1.0) {
                    if (app->current_page > 0)
                        app_go_to_page(app, app->current_page - step, true, false);
                    return 0;
                }
            }

            app->scroll_y -= (double)delta * 0.9 * app->dpi_scale;
            app_update_scrollbars(app);
            app_sync_page_box_and_title(app);
            app_invalidate_viewport(app);
            app_invalidate_statusbar(app);
            return 0;
        }

        case WM_TIMER:
            if (wParam == IDT_DEFERRED_PAINT) {
                KillTimer(hwnd, IDT_DEFERRED_PAINT);
                app->is_thumb_tracking = false;
                app_invalidate_viewport(app);
            } else if (wParam == IDT_STATUS_MEM) {
                pdf_engine_check_fallback_idle(app->engine, 10000);
                app_invalidate_statusbar(app);
            } else if (wParam == IDT_THUMB_RENDER) {
                sidebar_on_thumb_timer(app->sidebar, app->engine, app->theme);
            } else if (wParam == IDT_SAVE_HISTORY) {
                KillTimer(hwnd, IDT_SAVE_HISTORY);
                app_save_current_history(app);
            } else if (wParam == IDT_SESSION_TICK) {
                if (app->active_session_idx >= 0 && app->active_session_idx < app->session_count && app->session_running) {
                    session_add_second(&app->sessions[app->active_session_idx]);
                    app->unsaved_session_sec++;
                    if (app->unsaved_session_sec >= 30) {
                        app->unsaved_session_sec = 0;
                        storage_save_sessions(app->sessions, app->session_count);
                    }
                    app_invalidate_statusbar(app);
                    if (!app_has_doc(app)) app_invalidate_viewport(app);
                } else {
                    KillTimer(hwnd, IDT_SESSION_TICK);
                }
            } else if (wParam == IDT_SEARCH_DEBOUNCE) {
                KillTimer(hwnd, IDT_SEARCH_DEBOUNCE);
                app->search_debounce_pending = false;
                if (app->search_bar_visible && app_has_doc(app)) {
                    app_execute_search(app);
                }
            } else if (wParam == IDT_FREE_BACKBUF) {
                KillTimer(hwnd, IDT_FREE_BACKBUF);
                app_free_viewport_backbuffer(app);
                pdf_engine_trim_memory(app->engine);
            }
            return 0;

        case WM_COMMAND: {
            int id = LOWORD(wParam);
            int code = HIWORD(wParam);
            if (id == IDC_EDIT_PAGE && (code == EN_SETFOCUS || code == EN_KILLFOCUS)) {
                app_invalidate_statusbar(app);
                return 0;
            }
            switch (id) {
                case IDC_BTN_SIDEBAR:
                    if (app_has_doc(app)) {
                        sidebar_set_visible(app->sidebar, !sidebar_is_visible(app->sidebar), app->engine, app->viewport.page_count, app->current_page);
                        app_layout_controls(app);
                        app_compute_effective_zoom(app);
                        app_update_scrollbars(app);
                        app_update_controls_state(app);
                        InvalidateRect(hwnd, NULL, FALSE);
                    }
                    break;
                case IDC_BTN_OPEN:       app_prompt_open_pdf(app); break;
                case IDC_BTN_PREV_PAGE:  app_go_to_page(app, app->current_page - (app->view_mode == VIEW_TWO_PAGE ? 2 : 1), false, false); break;
                case IDC_BTN_NEXT_PAGE:  app_go_to_page(app, app->current_page + (app->view_mode == VIEW_TWO_PAGE ? 2 : 1), false, false); break;
                case IDC_BTN_ZOOM_OUT:   app_set_manual_zoom(app, app->zoom / 1.15); break;
                case IDC_BTN_ZOOM_RESET: app_set_manual_zoom(app, 1.0); break;
                case IDC_BTN_ZOOM_IN:    app_set_manual_zoom(app, app->zoom * 1.15); break;
                case IDC_BTN_FIT_WIDTH:
                case IDM_FIT_WIDTH:      app_set_zoom_mode(app, ZOOM_FIT_WIDTH); break;
                case IDC_BTN_FIT_PAGE:
                case IDM_FIT_PAGE:       app_set_zoom_mode(app, ZOOM_FIT_PAGE); break;
                case IDC_BTN_ROT_LEFT:
                case IDM_ROT_LEFT:       app_rotate_by(app, -1); break;
                case IDC_BTN_ROT_RIGHT:
                case IDM_ROT_RIGHT:      app_rotate_by(app, 1); break;
                case IDC_BTN_VIEW_MODE: {
                    ViewMode next = (app->view_mode == VIEW_SINGLE_PAGE) ? VIEW_TWO_PAGE :
                        (app->view_mode == VIEW_TWO_PAGE ? VIEW_CONTINUOUS : VIEW_SINGLE_PAGE);
                    app_set_view_mode(app, next);
                    break;
                }
                case IDM_MODE_SINGLE:    app_set_view_mode(app, VIEW_SINGLE_PAGE); break;
                case IDM_MODE_TWO_PAGE:  app_set_view_mode(app, VIEW_TWO_PAGE); break;
                case IDM_MODE_CONT:      app_set_view_mode(app, VIEW_CONTINUOUS); break;
                case IDM_AUTO_CROP:      app_toggle_auto_crop(app); break;
                case IDM_SMART_DARK:     app_toggle_smart_dark_mode(app); break;
                case IDC_BTN_SEARCH:     app_toggle_search_bar(app, !app->search_bar_visible); break;
                case IDC_SO_CLOSE:       app_toggle_search_bar(app, false); break;
                case IDC_SO_PREV:        app_jump_to_match(app, app->active_match - 1); break;
                case IDC_SO_NEXT:        app_jump_to_match(app, app->active_match + 1); break;
                case IDC_SO_RESULTS:
                    if (app_has_doc(app)) {
                        sidebar_open_results_tab(app->sidebar, app->engine, app->viewport.page_count, app->current_page);
                        app_layout_controls(app);
                        app_compute_effective_zoom(app);
                        app_update_scrollbars(app);
                        app_update_controls_state(app);
                        InvalidateRect(hwnd, NULL, FALSE);
                    }
                    break;
                case IDC_SO_MATCH_CASE:
                    app->search_match_case = !app->search_match_case;
                    search_overlay_set_match_case(app->search_ov, app->search_match_case);
                    if (app->search_bar_visible) app_execute_search(app);
                    break;
                case IDC_SO_WHOLE_WORD:
                    app->search_whole_word = !app->search_whole_word;
                    search_overlay_set_whole_word(app->search_ov, app->search_whole_word);
                    if (app->search_bar_visible) app_execute_search(app);
                    break;
                case IDC_BTN_THEME:      app_cycle_theme(app); break;
                case IDC_BTN_FULLSCREEN: app_toggle_fullscreen(app); break;
                case IDM_COPY_TEXT:      app_copy_selected_text(app); break;
                case IDM_NOTE_ADD:       app_add_note_from_selection(app); break;
                case IDM_NOTE_CLEAR_PAGE:app_clear_notes_on_current_page(app); break;
                case IDM_REVEAL_FILE:    app_reveal_active_file_in_explorer(app); break;
                case IDM_SNAPSHOT:       app_toggle_snapshot_mode(app); break;
                case IDM_SEARCH_ALL_TABS:app_search_all_open_tabs(app); break;
                case IDM_NOTES_EXP_JSON: app_export_notes_json(app); break;
                case IDM_NOTES_IMP_JSON: app_import_notes_json(app); break;
                case IDM_VERIFY_SIG: {
                    int32_t sst = -1;
                    wchar_t sig_msg[1024] = {0};
                    pdf_engine_verify_all_sigs(app->engine, &sst, sig_msg, 1024);
                    MessageBoxW(hwnd, sig_msg[0] ? sig_msg : L"No se pudo verificar la firma.", NIRO_APP_NAME,
                                MB_OK | (sst == 0 ? MB_ICONINFORMATION : MB_ICONWARNING));
                    break;
                }
                case IDM_PRINT:          app_do_print_active(app); break;
                case IDM_AP_MARK:        app_mark_current_page_as_appendix(app); break;
                case IDM_SESS_NEW:       app_create_new_session(app, true); break;
                default:
                    if (id >= IDM_AP_OPEN_BASE && id < IDM_AP_OPEN_BASE + NIRO_MAX_APPENDICES)
                        app_open_appendix_index(app, id - IDM_AP_OPEN_BASE);
                    else if (id >= IDM_AP_DEL_BASE && id < IDM_AP_DEL_BASE + NIRO_MAX_APPENDICES)
                        app_remove_appendix_index(app, id - IDM_AP_DEL_BASE);
                    else if (id >= IDM_SESS_START_BASE && id < IDM_SESS_START_BASE + NIRO_MAX_SESSIONS)
                        app_activate_session_index(app, id - IDM_SESS_START_BASE, true);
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
                        app_open_pdf_path(app, path);
                }
            }
            DragFinish(drop);
            return 0;
        }

        case WM_APP_SIDEBAR_GOTO:
            app_go_to_page(app, (int32_t)wParam, false, true);
            return 0;

        case WM_APP_SIDEBAR_MATCH:
            app_jump_to_match(app, (int32_t)wParam);
            return 0;

        case WM_APP_SIDEBAR_NOTE_GOTO: {
            int32_t ni = (int32_t)wParam;
            if (app->notes && ni >= 0 && ni < app->note_count) {
                app_go_to_page(app, app->notes[ni].page_index, false, true);
            }
            return 0;
        }

        case WM_APP_SIDEBAR_NOTE_ACTION: {
            int act = (int)wParam;
            int32_t ni = (int32_t)lParam;
            if (act == 0) app_export_notes_markdown(app);
            else if (act == 1) app_edit_note_index(app, ni);
            else if (act == 2) app_delete_note_index(app, ni);
            else if (act >= 10 && act <= 13) app_set_note_color_index(app, ni, (uint8_t)(act - 10));
            return 0;
        }

        case WM_APP_SEARCH_PROGRESS:
            app_update_search_label(app);
            sidebar_refresh_results(app->sidebar, app->active_match);
            if (!app->jumped_to_first_match && search_client_match_count(app->search) > 0) {
                app->jumped_to_first_match = true;
                app_jump_to_match(app, 0);
            }
            return 0;

        case WM_APP_SEARCH_DONE:
            app_update_search_label(app);
            sidebar_refresh_results(app->sidebar, app->active_match);
            if (!app->jumped_to_first_match && search_client_match_count(app->search) > 0) {
                app->jumped_to_first_match = true;
                app_jump_to_match(app, 0);
            }
            pdf_engine_trim_memory(app->engine);
            app_invalidate_statusbar(app);
            app_invalidate_viewport(app);
            return 0;

        case WM_APP_SEARCH_TEXT_CHANGED: {
            wchar_t q[256] = {0};
            HWND ed = search_overlay_get_edit(app->search_ov);
            if (ed) GetWindowTextW(ed, q, 256);
            if (!q[0]) {
                KillTimer(hwnd, IDT_SEARCH_DEBOUNCE);
                app->search_debounce_pending = false;
                search_client_clear(app->search);
                app->active_match = -1;
                app->jumped_to_first_match = false;
                search_overlay_set_status(app->search_ov, L"");
                sidebar_refresh_results(app->sidebar, -1);
                pdf_engine_trim_memory(app->engine);
                app_invalidate_viewport(app);
                app_invalidate_statusbar(app);
            } else {
                app->search_debounce_pending = true;
                SetTimer(hwnd, IDT_SEARCH_DEBOUNCE, 260, NULL);
            }
            return 0;
        }

        case WM_APP_UPDATE_RESULT: {
            UpdateCheckResult *res = (UpdateCheckResult *)lParam;
            app->checking_update = false;
            if (!app_has_doc(app)) app_invalidate_viewport(app);
            if (res) {
                if (!res->ok) {
                    MessageBoxW(hwnd, res->error_msg[0] ? res->error_msg : i18n_tr(STR_MSG_UPDATE_ERR), NIRO_APP_NAME, MB_OK | MB_ICONWARNING);
                } else if (res->has_update) {
                    wchar_t msgbuf[512];
                    if (res->asset_url[0] && res->sha256_url[0]) {
                        swprintf(msgbuf, 512, i18n_tr(STR_MSG_UPDATE_AVAIL_AUTO_FMT), res->latest_tag, NIRO_VERSION_STR);
                        if (MessageBoxW(hwnd, msgbuf, NIRO_APP_NAME, MB_YESNO | MB_ICONINFORMATION) == IDYES) {
                            wcscpy_s(app->status_override, 256, i18n_tr(STR_MSG_UPDATE_DOWNLOADING));
                            app_invalidate_statusbar(app);
                            updater_download_and_apply_async(hwnd, res);
                        }
                    } else {
                        swprintf(msgbuf, 512, i18n_tr(STR_MSG_UPDATE_AVAIL_FMT), res->latest_tag, NIRO_VERSION_STR);
                        if (MessageBoxW(hwnd, msgbuf, NIRO_APP_NAME, MB_YESNO | MB_ICONINFORMATION) == IDYES) {
                            const wchar_t *safe_url = niro_is_safe_release_url(res->release_url)
                                ? res->release_url
                                : L"https://github.com/Elnigro1553/niropdf/releases";
                            ShellExecuteW(hwnd, L"open", safe_url, NULL, NULL, SW_SHOWNORMAL);
                        }
                    }
                } else {
                    wchar_t msgbuf[256];
                    swprintf(msgbuf, 256, i18n_tr(STR_MSG_UPDATE_LATEST_FMT), NIRO_VERSION_STR);
                    MessageBoxW(hwnd, msgbuf, NIRO_APP_NAME, MB_OK | MB_ICONINFORMATION);
                }
                free(res);
            }
            return 0;
        }

        case WM_APP_UPDATE_APPLY_STATUS: {
            UpdateApplyResult *ar = (UpdateApplyResult *)lParam;
            if (ar) {
                if (ar->ok && ar->should_exit) {
                    wcscpy_s(app->status_override, 256, i18n_tr(STR_MSG_UPDATE_INSTALLING));
                    app_invalidate_statusbar(app);
                    PostMessageW(hwnd, WM_CLOSE, 0, 0);
                } else {
                    app->status_override[0] = L'\0';
                    app_invalidate_statusbar(app);
                    MessageBoxW(hwnd, ar->error_msg[0] ? ar->error_msg : i18n_tr(STR_MSG_UPDATE_ERR), NIRO_APP_NAME, MB_OK | MB_ICONWARNING);
                }
                free(ar);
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
                    app_open_pdf_path(app, incoming);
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
            app_save_active_tab_state(app);
            app_save_open_tabs_session(app);
            app_free_viewport_backbuffer(app);
            if (app->appendix_win) { appendix_win_close(app->appendix_win); app->appendix_win = NULL; }
            free(app->notes); app->notes = NULL; app->note_count = 0;
            search_overlay_destroy(app->search_ov);
            app->search_ov = NULL;
            search_client_destroy(app->search);
            app->search = NULL;
            sidebar_destroy(app->sidebar);
            app->sidebar = NULL;
            pdf_engine_destroy(app->engine);
            app->engine = NULL;
            viewport_free(&app->viewport);
            tabs_free(&app->tabs);
            if (app->tooltip) { DestroyWindow(app->tooltip); app->tooltip = NULL; }
            if (app->edit_bg_brush) DeleteObject(app->edit_bg_brush);
            if (app->ui_font) DeleteObject(app->ui_font);
            if (app->ui_font_bold) DeleteObject(app->ui_font_bold);
            if (app->title_font) DeleteObject(app->title_font);
            PostQuitMessage(0);
            return 0;
    }

    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

static void apply_process_mitigations(void) {
    typedef BOOL(WINAPI *SetProcMitFn)(PROCESS_MITIGATION_POLICY, PVOID, SIZE_T);
    HMODULE k32 = GetModuleHandleW(L"kernel32.dll");
    if (!k32) return;
    SetProcMitFn pSetMit = (SetProcMitFn)GetProcAddress(k32, "SetProcessMitigationPolicy");
    if (!pSetMit) return;

    PROCESS_MITIGATION_IMAGE_LOAD_POLICY img_pol;
    memset(&img_pol, 0, sizeof(img_pol));
    img_pol.NoRemoteImages = 1;
    img_pol.NoLowMandatoryLabelImages = 1;
    img_pol.PreferSystem32Images = 1;
    pSetMit(ProcessImageLoadPolicy, &img_pol, sizeof(img_pol));

    PROCESS_MITIGATION_STRICT_HANDLE_CHECK_POLICY hnd_pol;
    memset(&hnd_pol, 0, sizeof(hnd_pol));
    hnd_pol.RaiseExceptionOnInvalidHandleReference = 1;
    hnd_pol.HandleExceptionsPermanentlyEnabled = 1;
    pSetMit(ProcessStrictHandleCheckPolicy, &hnd_pol, sizeof(hnd_pol));
}

int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE hPrevInstance, LPWSTR lpCmdLine, int nCmdShow) {
    (void)hPrevInstance;
    (void)lpCmdLine;

    apply_process_mitigations();

    int argc = 0;
    wchar_t **argv = CommandLineToArgvW(GetCommandLineW(), &argc);

    if (argv && argc >= 2 && wcscmp(argv[1], L"--selftest") == 0) {
        int code = run_selftest();
        LocalFree(argv);
        return code;
    }

    if (argv && argc >= 4 && wcscmp(argv[1], L"--bench") == 0) {
        const wchar_t *out_file = argc >= 5 ? argv[4] : NULL;
        int code = run_benchmark(argv[2], argv[3], out_file);
        LocalFree(argv);
        return code;
    }

    if (argv && argc >= 6 && wcscmp(argv[1], L"--dump-bmp") == 0) {
        int32_t pnum = (int32_t)_wtoi(argv[3]);
        int code = run_dump_bmp(argv[2], pnum, argv[4], argv[5]);
        LocalFree(argv);
        return code;
    }

    app_enable_dpi_awareness();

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
            app_open_pdf_path(&app, argv[1]);
        } else if (mapped_active >= 0) {
            app_switch_to_tab(&app, mapped_active);
        } else {
            InvalidateRect(hwnd, NULL, FALSE);
        }
    } else if (argv && argc >= 2 && GetFileAttributesW(argv[1]) != INVALID_FILE_ATTRIBUTES) {
        app_open_pdf_path(&app, argv[1]);
    }
    if (argv) LocalFree(argv);

    MSG msg;
    while (GetMessageW(&msg, NULL, 0, 0) > 0) {
        if (msg.message == WM_KEYDOWN || msg.message == WM_SYSKEYDOWN) {
            bool ctrl  = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
            bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
            bool alt   = (GetKeyState(VK_MENU) & 0x8000) != 0;
            HWND focus = GetFocus();

            if (msg.wParam == VK_F11) { app_toggle_fullscreen(&app); continue; }
            if (msg.wParam == VK_F12 && app_has_doc(&app)) { SendMessageW(hwnd, WM_COMMAND, IDC_BTN_SIDEBAR, 0); continue; }
            if (msg.wParam == VK_F3 && app_has_doc(&app) && search_client_match_count(app.search) > 0) {
                app_jump_to_match(&app, app.active_match + (shift ? -1 : 1));
                continue;
            }
            if (alt && msg.wParam == VK_LEFT && app_has_doc(&app))  { app_navigate_jump_history(&app, true); continue; }
            if (alt && msg.wParam == VK_RIGHT && app_has_doc(&app)) { app_navigate_jump_history(&app, false); continue; }

            if (ctrl && shift && msg.wParam == 'A' && app_has_doc(&app)) {
                app_mark_current_page_as_appendix(&app);
                continue;
            }
            if (ctrl && shift && msg.wParam == 'C' && app_has_doc(&app)) {
                app_toggle_auto_crop(&app);
                continue;
            }
            if (ctrl && shift && msg.wParam == 'S' && app_has_doc(&app)) {
                app_toggle_snapshot_mode(&app);
                continue;
            }
            if (ctrl && shift && msg.wParam == 'F' && app.tabs.count > 0) {
                app_search_all_open_tabs(&app);
                continue;
            }
            if (ctrl && shift && msg.wParam == 'L') {
                app_toggle_language(&app);
                continue;
            }
            if (ctrl && !alt) {
                if (msg.wParam == 'O') { app_prompt_open_pdf(&app); continue; }
                if (msg.wParam == 'P' && app_has_doc(&app)) { app_do_print_active(&app); continue; }
                if (msg.wParam == 'W' && app.tabs.active_index >= 0) { app_close_tab(&app, app.tabs.active_index); continue; }
                if (msg.wParam == 'B' && app_has_doc(&app)) { SendMessageW(hwnd, WM_COMMAND, IDC_BTN_SIDEBAR, 0); continue; }
                if (msg.wParam == 'F' && app_has_doc(&app)) { app_toggle_search_bar(&app, true); continue; }
                if (msg.wParam == 'G' && app_has_doc(&app) && app.edit_page) {
                    SetFocus(app.edit_page);
                    SendMessageW(app.edit_page, EM_SETSEL, 0, -1);
                    continue;
                }
                if (msg.wParam == 'H' && app_has_doc(&app) && app.sel.char_count > 0) {
                    app_add_note_from_selection(&app);
                    continue;
                }
                if (msg.wParam == 'T') { app_cycle_theme(&app); continue; }
                if (msg.wParam == 'M' && app_has_doc(&app)) { SendMessageW(hwnd, WM_COMMAND, IDC_BTN_VIEW_MODE, 0); continue; }
                if (msg.wParam == 'L' && app_has_doc(&app)) { app_rotate_by(&app, -1); continue; }
                if (msg.wParam == 'R' && app_has_doc(&app)) { app_rotate_by(&app, 1); continue; }
                if ((msg.wParam == '0' || msg.wParam == VK_NUMPAD0) && app_has_doc(&app)) { app_set_zoom_mode(&app, ZOOM_FIT_PAGE); continue; }
                if ((msg.wParam == '1' || msg.wParam == VK_NUMPAD1) && app_has_doc(&app)) { app_set_manual_zoom(&app, 1.0); continue; }
                if ((msg.wParam == '2' || msg.wParam == VK_NUMPAD2) && app_has_doc(&app)) { app_set_zoom_mode(&app, ZOOM_FIT_WIDTH); continue; }
                if ((msg.wParam == VK_OEM_PLUS || msg.wParam == VK_ADD) && app_has_doc(&app)) { app_set_manual_zoom(&app, app.zoom * 1.15); continue; }
                if ((msg.wParam == VK_OEM_MINUS || msg.wParam == VK_SUBTRACT) && app_has_doc(&app)) { app_set_manual_zoom(&app, app.zoom / 1.15); continue; }
                if (msg.wParam == 'C' && app_has_doc(&app) && app.sel.char_count > 0 &&
                    focus != app.edit_page && focus != search_overlay_get_edit(app.search_ov) && focus != sidebar_get_filter_edit(app.sidebar)) {
                    app_copy_selected_text(&app);
                    continue;
                }
                if (msg.wParam == VK_TAB && app.tabs.count > 0) {
                    int32_t d = shift ? -1 : 1;
                    int32_t next = (app.tabs.active_index < 0) ? (d > 0 ? 0 : app.tabs.count - 1)
                        : ((app.tabs.active_index + d) % app.tabs.count + app.tabs.count) % app.tabs.count;
                    app_switch_to_tab(&app, next);
                    continue;
                }
            }

            if (msg.wParam == VK_ESCAPE) {
                if (app.snapshot_mode) { app.snapshot_mode = false; app.is_dragging_snapshot = false; app.status_override[0] = L'\0'; app_invalidate_viewport(&app); app_invalidate_statusbar(&app); continue; }
                if (app.search_bar_visible) { app_toggle_search_bar(&app, false); continue; }
                if (app.sel.char_count > 0) { app_clear_selection(&app); app_invalidate_viewport(&app); continue; }
                if (app.is_fullscreen) { app_toggle_fullscreen(&app); continue; }
            }

            if (msg.wParam == VK_RETURN && focus == app.edit_page) {
                wchar_t buf[64] = {0};
                GetWindowTextW(app.edit_page, buf, 64);
                int32_t lbl_pg = pdf_engine_find_page_by_label(app.engine, buf);
                if (lbl_pg >= 0) {
                    app_go_to_page(&app, lbl_pg, false, true);
                } else {
                    int p = _wtoi(buf);
                    if (p >= 1) app_go_to_page(&app, p - 1, false, true);
                }
                SetFocus(hwnd);
                continue;
            }
            if (msg.wParam == VK_RETURN && focus == search_overlay_get_edit(app.search_ov)) {
                if (app.search_debounce_pending) {
                    KillTimer(hwnd, IDT_SEARCH_DEBOUNCE);
                    app.search_debounce_pending = false;
                    app_execute_search(&app);
                } else if (search_client_match_count(app.search) > 0 && !search_client_is_running(app.search)) {
                    app_jump_to_match(&app, app.active_match + (shift ? -1 : 1));
                } else {
                    app_execute_search(&app);
                }
                continue;
            }

            if (app_has_doc(&app) && focus != app.edit_page && focus != search_overlay_get_edit(app.search_ov) && focus != sidebar_get_filter_edit(app.sidebar)) {
                if (app.view_mode == VIEW_SINGLE_PAGE || app.view_mode == VIEW_TWO_PAGE) {
                    int step = (app.view_mode == VIEW_TWO_PAGE) ? 2 : 1;
                    if (msg.wParam == VK_NEXT || msg.wParam == VK_RIGHT || (msg.wParam == VK_SPACE && !shift)) {
                        app_go_to_page(&app, app.current_page + step, false, false);
                        continue;
                    }
                    if (msg.wParam == VK_PRIOR || msg.wParam == VK_LEFT || (msg.wParam == VK_SPACE && shift)) {
                        app_go_to_page(&app, app.current_page - step, false, false);
                        continue;
                    }
                    if (msg.wParam == VK_HOME) { app_go_to_page(&app, 0, false, true); continue; }
                    if (msg.wParam == VK_END)  { app_go_to_page(&app, app.viewport.page_count - 1, false, true); continue; }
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
