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
            app->auto_check_updates = settings.auto_check_updates;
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
            if (app->auto_check_updates) {
                app->checking_update = true;
                app->silent_update_check = true;
                updater_check_async(hwnd);
            }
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

        case WM_LBUTTONDOWN:   return app_handle_lbuttondown(app, hwnd, lParam);
        case WM_LBUTTONDBLCLK: return app_handle_lbuttondblclk(app, lParam);
        case WM_MBUTTONDOWN:   return app_handle_mbuttondown(app, lParam);
        case WM_MOUSELEAVE:    return app_handle_mouseleave(app, hwnd);
        case WM_MOUSEMOVE:     return app_handle_mousemove(app, hwnd, wParam, lParam);
        case WM_LBUTTONUP:     return app_handle_lbuttonup(app, hwnd, lParam);
        case WM_RBUTTONUP:     if (app_handle_rbuttonup(app, hwnd, lParam)) return 0; break;
        case WM_XBUTTONDOWN:   if (app_handle_xbuttondown(app, wParam)) return TRUE; break;
        case WM_VSCROLL:       return app_handle_vscroll(app, hwnd, wParam);
        case WM_HSCROLL:       return app_handle_hscroll(app, hwnd, wParam);
        case WM_MOUSEWHEEL:    return app_handle_mousewheel(app, wParam);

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
                case IDM_SETTINGS:       app_show_settings_dialog(app); break;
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
            bool silent = app->silent_update_check;
            app->checking_update = false;
            app->silent_update_check = false;
            if (res && res->ok) {
                app->update_checked_once = true;
                if (res->has_update && res->latest_tag[0])
                    wcsncpy_s(app->available_update_tag, 32, res->latest_tag, _TRUNCATE);
                else
                    app->available_update_tag[0] = L'\0';
            }
            if (!app_has_doc(app)) app_invalidate_viewport(app);
            if (res) {
                if (!silent) {
                    if (!res->ok) {
                        MessageBoxW(hwnd, res->error_msg[0] ? res->error_msg : i18n_tr(STR_MSG_UPDATE_ERR), NIRO_APP_NAME, MB_OK | MB_ICONWARNING);
                    } else if (res->has_update) {
                        wchar_t msgbuf[1024];
                        if (res->asset_url[0] && res->sha256_url[0]) {
                            if (res->is_repair) {
                                swprintf_s(msgbuf, 1024, i18n_tr(STR_MSG_UPDATE_REPAIR_FMT), res->latest_tag);
                            } else {
                                swprintf_s(msgbuf, 1024, i18n_tr(STR_MSG_UPDATE_AVAIL_AUTO_FMT), res->latest_tag, NIRO_VERSION_STR);
                                if (res->release_notes[0]) {
                                    wcscat_s(msgbuf, 1024, L"\n\n");
                                    wcscat_s(msgbuf, 1024, res->release_notes);
                                }
                            }
                            if (MessageBoxW(hwnd, msgbuf, NIRO_APP_NAME, MB_YESNO | MB_ICONINFORMATION) == IDYES) {
                                app->applying_update = true;
                                wcscpy_s(app->status_override, 256, i18n_tr(STR_MSG_UPDATE_DOWNLOADING));
                                app_invalidate_statusbar(app);
                                updater_download_and_apply_async(hwnd, res);
                            }
                        } else {
                            if (res->is_repair) {
                                swprintf_s(msgbuf, 1024, i18n_tr(STR_MSG_UPDATE_REPAIR_FMT), res->latest_tag);
                            } else {
                                swprintf_s(msgbuf, 1024, i18n_tr(STR_MSG_UPDATE_AVAIL_FMT), res->latest_tag, NIRO_VERSION_STR);
                                if (res->release_notes[0]) {
                                    wcscat_s(msgbuf, 1024, L"\n\n");
                                    wcscat_s(msgbuf, 1024, res->release_notes);
                                }
                            }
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
                }
                free(res);
            }
            return 0;
        }

        case WM_APP_UPDATE_PROGRESS: {
            int pct = (int)wParam;
            uint64_t bytes = (uint64_t)lParam;
            if (app->applying_update) {
                if (pct >= 0) {
                    swprintf_s(app->status_override, 256, i18n_is_en()
                        ? L"Downloading update… %d%% (Esc to cancel)"
                        : L"Descargando actualización… %d%% (Esc para cancelar)", pct);
                } else {
                    swprintf_s(app->status_override, 256, i18n_is_en()
                        ? L"Downloading update… %.1f MB (Esc to cancel)"
                        : L"Descargando actualización… %.1f MB (Esc para cancelar)", (double)bytes / (1024.0 * 1024.0));
                }
                app_invalidate_statusbar(app);
            }
            return 0;
        }

        case WM_APP_UPDATE_APPLY_STATUS: {
            UpdateApplyResult *ar = (UpdateApplyResult *)lParam;
            app->applying_update = false;
            if (ar) {
                if (ar->ok && ar->should_exit) {
                    wcscpy_s(app->status_override, 256, i18n_tr(STR_MSG_UPDATE_INSTALLING));
                    app_invalidate_statusbar(app);
                    PostMessageW(hwnd, WM_CLOSE, 0, 0);
                } else if (ar->cancelled) {
                    app->status_override[0] = L'\0';
                    app_invalidate_statusbar(app);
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

    if (argv && argc >= 4 && wcscmp(argv[1], L"--compare-fallback") == 0) {
        int32_t pnum = (int32_t)_wtoi(argv[3]);
        int code = run_compare_fallback(argv[2], pnum, NULL, NULL);
        LocalFree(argv);
        return code;
    }

    updater_recover_leftovers_in_dir(NULL);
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
        if ((msg.message == WM_KEYDOWN || msg.message == WM_SYSKEYDOWN) && app_handle_keydown(&app, hwnd, &msg)) {
            continue;
        }
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    return (int)msg.wParam;
}
