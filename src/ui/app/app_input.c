#include "app_internal.h"

LRESULT app_handle_lbuttondown(AppState *app, HWND hwnd, LPARAM lParam) {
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

LRESULT app_handle_lbuttondblclk(AppState *app, LPARAM lParam) {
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

LRESULT app_handle_mbuttondown(AppState *app, LPARAM lParam) {
    int mx = (short)LOWORD(lParam);
    int my = (short)HIWORD(lParam);
    if (!app->is_fullscreen) app_hit_test_tabbar(app, mx, my, true);
    return 0;
}

LRESULT app_handle_mouseleave(AppState *app, HWND hwnd) {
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
}

LRESULT app_handle_mousemove(AppState *app, HWND hwnd, WPARAM wParam, LPARAM lParam) {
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

LRESULT app_handle_lbuttonup(AppState *app, HWND hwnd, LPARAM lParam) {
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

bool app_handle_rbuttonup(AppState *app, HWND hwnd, LPARAM lParam) {
    int mx = (short)LOWORD(lParam);
    int my = (short)HIWORD(lParam);
    RECT vr; app_get_viewport_rect(app, &vr);
    if (app_has_doc(app) && mx >= vr.left && mx < vr.right && my >= vr.top && my < vr.bottom) {
        POINT pt = { mx, my };
        ClientToScreen(hwnd, &pt);
        app_show_page_context_menu(app, pt.x, pt.y);
        return true;
    }
    return false;
}

bool app_handle_xbuttondown(AppState *app, WPARAM wParam) {
    if (app_has_doc(app)) {
        WORD btn = GET_XBUTTON_WPARAM(wParam);
        if (btn == XBUTTON1) { app_navigate_jump_history(app, true); return true; }
        if (btn == XBUTTON2) { app_navigate_jump_history(app, false); return true; }
    }
    return false;
}

LRESULT app_handle_vscroll(AppState *app, HWND hwnd, WPARAM wParam) {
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

LRESULT app_handle_hscroll(AppState *app, HWND hwnd, WPARAM wParam) {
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

LRESULT app_handle_mousewheel(AppState *app, WPARAM wParam) {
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

bool app_handle_keydown(AppState *app, HWND hwnd, const MSG *msg) {
    bool ctrl  = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
    bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
    bool alt   = (GetKeyState(VK_MENU) & 0x8000) != 0;
    HWND focus = GetFocus();

    if (msg->wParam == VK_F11) { app_toggle_fullscreen(app); return true; }
    if (msg->wParam == VK_F12 && app_has_doc(app)) { SendMessageW(hwnd, WM_COMMAND, IDC_BTN_SIDEBAR, 0); return true; }
    if (msg->wParam == VK_F3 && app_has_doc(app) && search_client_match_count(app->search) > 0) {
        app_jump_to_match(app, app->active_match + (shift ? -1 : 1));
        return true;
    }
    if (alt && msg->wParam == VK_LEFT && app_has_doc(app))  { app_navigate_jump_history(app, true); return true; }
    if (alt && msg->wParam == VK_RIGHT && app_has_doc(app)) { app_navigate_jump_history(app, false); return true; }

    if (ctrl && shift && msg->wParam == 'A' && app_has_doc(app)) { app_mark_current_page_as_appendix(app); return true; }
    if (ctrl && shift && msg->wParam == 'C' && app_has_doc(app)) { app_toggle_auto_crop(app); return true; }
    if (ctrl && shift && msg->wParam == 'S' && app_has_doc(app)) { app_toggle_snapshot_mode(app); return true; }
    if (ctrl && shift && msg->wParam == 'F' && app->tabs.count > 0) { app_search_all_open_tabs(app); return true; }
    if (ctrl && shift && msg->wParam == 'L') { app_toggle_language(app); return true; }

    if (ctrl && !alt) {
        if (msg->wParam == VK_OEM_COMMA) { app_show_settings_dialog(app); return true; }
        if (msg->wParam == 'O') { app_prompt_open_pdf(app); return true; }
        if (msg->wParam == 'P' && app_has_doc(app)) { app_do_print_active(app); return true; }
        if (msg->wParam == 'W' && app->tabs.active_index >= 0) { app_close_tab(app, app->tabs.active_index); return true; }
        if (msg->wParam == 'B' && app_has_doc(app)) { SendMessageW(hwnd, WM_COMMAND, IDC_BTN_SIDEBAR, 0); return true; }
        if (msg->wParam == 'F' && app_has_doc(app)) { app_toggle_search_bar(app, true); return true; }
        if (msg->wParam == 'G' && app_has_doc(app) && app->edit_page) {
            SetFocus(app->edit_page);
            SendMessageW(app->edit_page, EM_SETSEL, 0, -1);
            return true;
        }
        if (msg->wParam == 'H' && app_has_doc(app) && app->sel.char_count > 0) {
            app_add_note_from_selection(app);
            return true;
        }
        if (msg->wParam == 'T') { app_cycle_theme(app); return true; }
        if (msg->wParam == 'M' && app_has_doc(app)) { SendMessageW(hwnd, WM_COMMAND, IDC_BTN_VIEW_MODE, 0); return true; }
        if (msg->wParam == 'L' && app_has_doc(app)) { app_rotate_by(app, -1); return true; }
        if (msg->wParam == 'R' && app_has_doc(app)) { app_rotate_by(app, 1); return true; }
        if ((msg->wParam == '0' || msg->wParam == VK_NUMPAD0) && app_has_doc(app)) { app_set_zoom_mode(app, ZOOM_FIT_PAGE); return true; }
        if ((msg->wParam == '1' || msg->wParam == VK_NUMPAD1) && app_has_doc(app)) { app_set_manual_zoom(app, 1.0); return true; }
        if ((msg->wParam == '2' || msg->wParam == VK_NUMPAD2) && app_has_doc(app)) { app_set_zoom_mode(app, ZOOM_FIT_WIDTH); return true; }
        if ((msg->wParam == VK_OEM_PLUS || msg->wParam == VK_ADD) && app_has_doc(app)) { app_set_manual_zoom(app, app->zoom * 1.15); return true; }
        if ((msg->wParam == VK_OEM_MINUS || msg->wParam == VK_SUBTRACT) && app_has_doc(app)) { app_set_manual_zoom(app, app->zoom / 1.15); return true; }
        if (msg->wParam == 'C' && app_has_doc(app) && app->sel.char_count > 0 &&
            focus != app->edit_page && focus != search_overlay_get_edit(app->search_ov) && focus != sidebar_get_filter_edit(app->sidebar)) {
            app_copy_selected_text(app);
            return true;
        }
        if (msg->wParam == VK_TAB && app->tabs.count > 0) {
            int32_t d = shift ? -1 : 1;
            int32_t next = (app->tabs.active_index < 0) ? (d > 0 ? 0 : app->tabs.count - 1)
                : ((app->tabs.active_index + d) % app->tabs.count + app->tabs.count) % app->tabs.count;
            app_switch_to_tab(app, next);
            return true;
        }
    }

    if (msg->wParam == VK_ESCAPE) {
        if (app->applying_update) { updater_cancel_download(); return true; }
        if (app->snapshot_mode) { app->snapshot_mode = false; app->is_dragging_snapshot = false; app->status_override[0] = L'\0'; app_invalidate_viewport(app); app_invalidate_statusbar(app); return true; }
        if (app->search_bar_visible) { app_toggle_search_bar(app, false); return true; }
        if (app->sel.char_count > 0) { app_clear_selection(app); app_invalidate_viewport(app); return true; }
        if (app->is_fullscreen) { app_toggle_fullscreen(app); return true; }
    }

    if (msg->wParam == VK_RETURN && focus == app->edit_page) {
        wchar_t buf[64] = {0};
        GetWindowTextW(app->edit_page, buf, 64);
        int32_t lbl_pg = pdf_engine_find_page_by_label(app->engine, buf);
        if (lbl_pg >= 0) {
            app_go_to_page(app, lbl_pg, false, true);
        } else {
            int p = _wtoi(buf);
            if (p >= 1) app_go_to_page(app, p - 1, false, true);
        }
        SetFocus(hwnd);
        return true;
    }
    if (msg->wParam == VK_RETURN && focus == search_overlay_get_edit(app->search_ov)) {
        if (app->search_debounce_pending) {
            KillTimer(hwnd, IDT_SEARCH_DEBOUNCE);
            app->search_debounce_pending = false;
            app_execute_search(app);
        } else if (search_client_match_count(app->search) > 0 && !search_client_is_running(app->search)) {
            app_jump_to_match(app, app->active_match + (shift ? -1 : 1));
        } else {
            app_execute_search(app);
        }
        return true;
    }

    if (app_has_doc(app) && focus != app->edit_page && focus != search_overlay_get_edit(app->search_ov) && focus != sidebar_get_filter_edit(app->sidebar)) {
        if (app->view_mode == VIEW_SINGLE_PAGE || app->view_mode == VIEW_TWO_PAGE) {
            int step = (app->view_mode == VIEW_TWO_PAGE) ? 2 : 1;
            if (msg->wParam == VK_NEXT || msg->wParam == VK_RIGHT || (msg->wParam == VK_SPACE && !shift)) {
                app_go_to_page(app, app->current_page + step, false, false);
                return true;
            }
            if (msg->wParam == VK_PRIOR || msg->wParam == VK_LEFT || (msg->wParam == VK_SPACE && shift)) {
                app_go_to_page(app, app->current_page - step, false, false);
                return true;
            }
            if (msg->wParam == VK_HOME) { app_go_to_page(app, 0, false, true); return true; }
            if (msg->wParam == VK_END)  { app_go_to_page(app, app->viewport.page_count - 1, false, true); return true; }
        } else {
            if (msg->wParam == VK_NEXT || (msg->wParam == VK_SPACE && !shift)) { SendMessageW(hwnd, WM_VSCROLL, SB_PAGEDOWN, 0); return true; }
            if (msg->wParam == VK_PRIOR || (msg->wParam == VK_SPACE && shift)) { SendMessageW(hwnd, WM_VSCROLL, SB_PAGEUP, 0); return true; }
            if (msg->wParam == VK_HOME) { SendMessageW(hwnd, WM_VSCROLL, SB_TOP, 0); return true; }
            if (msg->wParam == VK_END)  { SendMessageW(hwnd, WM_VSCROLL, SB_BOTTOM, 0); return true; }
        }
    }
    return false;
}
