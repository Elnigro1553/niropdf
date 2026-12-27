#include "sidebar_internal.h"

/* --- Virtualized Study Notes Window with live filter (0 bytes allocated when note_count == 0) --- */

static COLORREF note_swatch_color(uint8_t color_id) {
    switch (color_id & 3) {
        case 1:  return RGB(82, 196, 114);
        case 2:  return RGB(90, 156, 248);
        case 3:  return RGB(242, 116, 159);
        default: return RGB(247, 201, 72);
    }
}

static size_t norm_str(const wchar_t *src, uint32_t *dst, size_t max_out) {
    size_t n = 0;
    for (size_t i = 0; src && src[i] && n + 1 < max_out; i++) {
        uint32_t cp = (uint32_t)src[i];
        if (cp == 0 || cp == 0x00AD) continue;
        dst[n++] = niro_normalize_char(cp, false);
    }
    return n;
}

static bool note_matches_query(const StudyNote *sn, const uint32_t *qn, size_t qlen) {
    if (qlen == 0) return true;
    wchar_t pg[32];
    swprintf_s(pg, 32, L"%d", sn->page_index + 1);
    uint32_t tn[288];
    size_t tlen = norm_str(sn->text, tn, 256);
    tlen += norm_str(L" ", tn + tlen, 4);
    tlen += norm_str(pg, tn + tlen, 24);
    if (tlen < qlen) return false;
    for (size_t i = 0; i <= tlen - qlen; i++) {
        if (tn[i] != qn[0]) continue;
        bool ok = true;
        for (size_t j = 1; j < qlen; j++) if (tn[i + j] != qn[j]) { ok = false; break; }
        if (ok) return true;
    }
    return false;
}

static int32_t notes_collect_visible(const SidebarState *sb, int32_t out_idx[NIRO_MAX_NOTES]) {
    if (!sb || !sb->notes_ptr || sb->note_count <= 0) return 0;
    wchar_t qbuf[64] = {0};
    if (sb->note_filter_edit) GetWindowTextW(sb->note_filter_edit, qbuf, 64);
    uint32_t qn[64];
    size_t qlen = norm_str(qbuf, qn, 64);
    int32_t cnt = 0;
    int32_t lim = sb->note_count < NIRO_MAX_NOTES ? sb->note_count : NIRO_MAX_NOTES;
    for (int32_t i = 0; i < lim; i++) {
        if (note_matches_query(&sb->notes_ptr[i], qn, qlen)) out_idx[cnt++] = i;
    }
    return cnt;
}

void sb_notes_refresh_lang(SidebarState *sb) {
    if (sb && sb->note_filter_edit)
        SendMessageW(sb->note_filter_edit, EM_SETCUEBANNER, FALSE, (LPARAM)i18n_tr(STR_SB_NOTE_FILTER_PH));
}

void sb_notes_sync_layout(SidebarState *sb) {
    if (!sb || !sb->notes_wnd || !sb->note_filter_edit) return;
    RECT rc; GetClientRect(sb->notes_wnd, &rc);
    int vw = rc.right - rc.left;
    int pad = sb_spx(sb, 8);
    int top_btn_h = sb_spx(sb, 32);
    int fh = sb_spx(sb, 18);
    MoveWindow(sb->note_filter_edit, pad + sb_spx(sb, 5), top_btn_h + sb_spx(sb, 6),
               vw > (pad * 2 + 10) ? vw - pad * 2 - 10 : 10, fh, TRUE);
    ShowWindow(sb->note_filter_edit, (sb->notes_ptr && sb->note_count > 0) ? SW_SHOW : SW_HIDE);
}

void sb_update_notes_scrollbar(SidebarState *sb) {
    if (!sb || !sb->notes_wnd) return;
    int32_t vis[NIRO_MAX_NOTES];
    int32_t cnt = notes_collect_visible(sb, vis);
    int bar_h = (sb->note_count > 0) ? sb_spx(sb, NOTE_BAR_H_LOGICAL) : 0;
    int item_h = sb_spx(sb, NOTE_ITEM_H_LOGICAL);
    RECT rc; GetClientRect(sb->notes_wnd, &rc);
    int vh = (rc.bottom - rc.top) - bar_h;
    if (vh < 1) vh = 1;
    double total_h = (double)cnt * (double)item_h;
    int max_y = total_h > (double)vh ? (int)ceil(total_h - (double)vh) : 0;
    if (sb->notes_scroll_y < 0) sb->notes_scroll_y = 0;
    if (sb->notes_scroll_y > max_y) sb->notes_scroll_y = max_y;
    SCROLLINFO si; memset(&si, 0, sizeof(si)); si.cbSize = sizeof(si);
    si.fMask = SIF_RANGE | SIF_PAGE | SIF_POS;
    si.nMin = 0; si.nMax = (int)ceil(total_h); si.nPage = (UINT)vh; si.nPos = sb->notes_scroll_y;
    SetScrollInfo(sb->notes_wnd, SB_VERT, &si, TRUE);
    sb_notes_sync_layout(sb);
}

static RECT notes_export_btn_rc(const SidebarState *sb, int vw) {
    int pad = sb_spx(sb, 8);
    return (RECT){ pad, sb_spx(sb, 5), vw - pad, sb_spx(sb, 29) };
}

LRESULT CALLBACK sb_NotesWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    SidebarState *sb = (SidebarState *)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    if (!sb) return DefWindowProcW(hwnd, msg, wParam, lParam);

    switch (msg) {
        case WM_ERASEBKGND:
            return 1;

        case WM_CTLCOLOREDIT: {
            ThemePalette pal = niro_get_palette(sb->theme);
            SetTextColor((HDC)wParam, pal.text_primary);
            SetBkColor((HDC)wParam, pal.input_bg);
            return (LRESULT)sb->edit_bg;
        }

        case WM_COMMAND:
            if (LOWORD(wParam) == IDC_SB_NOTE_FILTER) {
                int code = HIWORD(wParam);
                if (code == EN_CHANGE) { sb->notes_scroll_y = 0; sb_update_notes_scrollbar(sb); InvalidateRect(hwnd, NULL, FALSE); return 0; }
                if (code == EN_SETFOCUS || code == EN_KILLFOCUS) { InvalidateRect(hwnd, NULL, FALSE); return 0; }
            }
            break;

        case WM_PAINT: {
            PAINTSTRUCT ps;
            HDC hdc = BeginPaint(hwnd, &ps);
            RECT rc; GetClientRect(hwnd, &rc);
            int vw = rc.right - rc.left, vh = rc.bottom - rc.top;
            ThemePalette pal = niro_get_palette(sb->theme);
            HBRUSH bg = CreateSolidBrush(pal.sidebar_bg);
            FillRect(hdc, &rc, bg);
            DeleteObject(bg);

            SetBkMode(hdc, TRANSPARENT);
            HFONT oldf = (HFONT)SelectObject(hdc, sb->font);
            if (!sb->notes_ptr || sb->note_count <= 0) {
                RECT msg_rc = { sb_spx(sb, 14), sb_spx(sb, 24), vw - sb_spx(sb, 14), vh - sb_spx(sb, 14) };
                SetTextColor(hdc, pal.text_secondary);
                DrawTextW(hdc, i18n_tr(STR_SB_NO_NOTES), -1, &msg_rc, DT_CENTER | DT_TOP | DT_WORDBREAK);
                SelectObject(hdc, oldf);
                EndPaint(hwnd, &ps);
                return 0;
            }

            int32_t vis[NIRO_MAX_NOTES];
            int32_t vis_cnt = notes_collect_visible(sb, vis);
            int bar_h = sb_spx(sb, NOTE_BAR_H_LOGICAL);
            int item_h = sb_spx(sb, NOTE_ITEM_H_LOGICAL);
            int list_top = bar_h;
            int list_h = vh > bar_h ? vh - bar_h : 1;

            int saved = SaveDC(hdc);
            IntersectClipRect(hdc, 0, list_top, vw, vh);
            int first = sb->notes_scroll_y / item_h;
            int last = (sb->notes_scroll_y + list_h) / item_h;
            if (first < 0) first = 0;
            if (last >= vis_cnt) last = vis_cnt - 1;

            HPEN sep_pen = CreatePen(PS_SOLID, 1, pal.border_line);
            HPEN oldp = (HPEN)SelectObject(hdc, sep_pen);
            int pad_x = sb_spx(sb, 10);
            int sw_sz = sb_spx(sb, 10);

            for (int32_t vi = first; vi <= last; vi++) {
                int32_t real_i = vis[vi];
                const StudyNote *sn = &sb->notes_ptr[real_i];
                int iy = list_top + vi * item_h - sb->notes_scroll_y;
                if (vi == sb->hover_note) {
                    RECT hr = { 0, iy, vw, iy + item_h };
                    HBRUSH hbr = CreateSolidBrush(pal.btn_hover);
                    FillRect(hdc, &hr, hbr);
                    DeleteObject(hbr);
                }
                RECT swatch = { pad_x, iy + sb_spx(sb, 9), pad_x + sw_sz, iy + sb_spx(sb, 9) + sw_sz };
                ui_draw_round_rect(hdc, swatch, sb_spx(sb, 3), note_swatch_color(sn->color_id), pal.border_line);

                wchar_t pg_lbl[32];
                swprintf(pg_lbl, 32, i18n_tr(STR_SB_PAGE_FMT), sn->page_index + 1);
                SelectObject(hdc, sb->font_bold);
                SetTextColor(hdc, pal.text_primary);
                RECT tr = { pad_x + sw_sz + sb_spx(sb, 7), iy + sb_spx(sb, 5), vw - pad_x, iy + sb_spx(sb, 23) };
                DrawTextW(hdc, pg_lbl, -1, &tr, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

                SelectObject(hdc, sb->font);
                SetTextColor(hdc, pal.text_secondary);
                RECT br = { pad_x, iy + sb_spx(sb, 24), vw - pad_x, iy + item_h - sb_spx(sb, 5) };
                const wchar_t *body = sn->text[0] ? sn->text : i18n_tr(STR_SB_NOTE_NO_TEXT);
                DrawTextW(hdc, body, -1, &br, DT_LEFT | DT_TOP | DT_WORDBREAK | DT_END_ELLIPSIS | DT_NOPREFIX);

                MoveToEx(hdc, 0, iy + item_h - 1, NULL); LineTo(hdc, vw, iy + item_h - 1);
            }
            SelectObject(hdc, oldp); DeleteObject(sep_pen);
            RestoreDC(hdc, saved);

            RECT bbar = { 0, 0, vw, bar_h };
            HBRUSH bbr = CreateSolidBrush(pal.surface_bg);
            FillRect(hdc, &bbar, bbr);
            DeleteObject(bbr);
            RECT eb = notes_export_btn_rc(sb, vw);
            ui_draw_styled_button(hdc, eb, i18n_tr(STR_SB_EXPORT_MD), sb->font, pal, pal.surface_bg,
                                  sb->hover_note == -2, false, false, false, false, sb_spx(sb, 6));
            RECT fbox = { sb_spx(sb, 8), sb_spx(sb, 34), vw - sb_spx(sb, 8), bar_h - sb_spx(sb, 5) };
            ui_draw_input_box(hdc, fbox, pal, GetFocus() == sb->note_filter_edit, sb_spx(sb, 6));
            HPEN lpen = CreatePen(PS_SOLID, 1, pal.border_line);
            HPEN olp = (HPEN)SelectObject(hdc, lpen);
            MoveToEx(hdc, 0, bar_h - 1, NULL); LineTo(hdc, vw, bar_h - 1);
            SelectObject(hdc, olp); DeleteObject(lpen);

            SelectObject(hdc, oldf);
            EndPaint(hwnd, &ps);
            return 0;
        }

        case WM_MOUSEMOVE: {
            int my = (short)HIWORD(lParam);
            int bar_h = sb_spx(sb, NOTE_BAR_H_LOGICAL);
            int item_h = sb_spx(sb, NOTE_ITEM_H_LOGICAL);
            int nh = -1;
            if (sb->note_count > 0) {
                if (my < sb_spx(sb, 32)) nh = -2;
                else if (my >= bar_h) {
                    int32_t vis[NIRO_MAX_NOTES];
                    int32_t vis_cnt = notes_collect_visible(sb, vis);
                    int idx = (sb->notes_scroll_y + (my - bar_h)) / item_h;
                    if (idx >= 0 && idx < vis_cnt) nh = idx;
                }
            }
            if (nh != sb->hover_note) { sb->hover_note = nh; InvalidateRect(hwnd, NULL, FALSE); }
            return 0;
        }

        case WM_LBUTTONDOWN: {
            int my = (short)HIWORD(lParam);
            if (!sb->notes_ptr || sb->note_count <= 0) return 0;
            if (my < sb_spx(sb, 32)) {
                PostMessageW(sb->parent, WM_APP_SIDEBAR_NOTE_ACTION, 0, -1);
                return 0;
            }
            int bar_h = sb_spx(sb, NOTE_BAR_H_LOGICAL);
            if (my < bar_h) return 0;
            int32_t vis[NIRO_MAX_NOTES];
            int32_t vis_cnt = notes_collect_visible(sb, vis);
            int item_h = sb_spx(sb, NOTE_ITEM_H_LOGICAL);
            int32_t clicked_v = (sb->notes_scroll_y + (my - bar_h)) / item_h;
            if (clicked_v >= 0 && clicked_v < vis_cnt) {
                PostMessageW(sb->parent, WM_APP_SIDEBAR_NOTE_GOTO, (WPARAM)vis[clicked_v], 0);
            }
            return 0;
        }

        case WM_RBUTTONUP: {
            int mx = (short)LOWORD(lParam), my = (short)HIWORD(lParam);
            if (!sb->notes_ptr || sb->note_count <= 0) return 0;
            int bar_h = sb_spx(sb, NOTE_BAR_H_LOGICAL);
            int item_h = sb_spx(sb, NOTE_ITEM_H_LOGICAL);
            if (my < bar_h) return 0;
            int32_t vis[NIRO_MAX_NOTES];
            int32_t vis_cnt = notes_collect_visible(sb, vis);
            int32_t clicked_v = (sb->notes_scroll_y + (my - bar_h)) / item_h;
            if (clicked_v < 0 || clicked_v >= vis_cnt) return 0;
            int32_t real_i = vis[clicked_v];

            HMENU menu = CreatePopupMenu();
            AppendMenuW(menu, MF_STRING, 1, i18n_tr(STR_NOTE_EDIT));
            HMENU csub = CreatePopupMenu();
            AppendMenuW(csub, MF_STRING | ((sb->notes_ptr[real_i].color_id & 3) == 0 ? MF_CHECKED : 0), 10, i18n_tr(STR_NOTE_COL_YELLOW));
            AppendMenuW(csub, MF_STRING | ((sb->notes_ptr[real_i].color_id & 3) == 1 ? MF_CHECKED : 0), 11, i18n_tr(STR_NOTE_COL_GREEN));
            AppendMenuW(csub, MF_STRING | ((sb->notes_ptr[real_i].color_id & 3) == 2 ? MF_CHECKED : 0), 12, i18n_tr(STR_NOTE_COL_BLUE));
            AppendMenuW(csub, MF_STRING | ((sb->notes_ptr[real_i].color_id & 3) == 3 ? MF_CHECKED : 0), 13, i18n_tr(STR_NOTE_COL_PINK));
            AppendMenuW(menu, MF_POPUP, (UINT_PTR)csub, i18n_tr(STR_NOTE_COLOR_MENU));
            AppendMenuW(menu, MF_SEPARATOR, 0, NULL);
            AppendMenuW(menu, MF_STRING, 2, i18n_tr(STR_NOTE_DELETE));
            AppendMenuW(menu, MF_SEPARATOR, 0, NULL);
            AppendMenuW(menu, MF_STRING, 3, i18n_tr(STR_SB_EXPORT_MD));

            POINT pt = { mx, my };
            ClientToScreen(hwnd, &pt);
            int cmd = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, pt.x, pt.y, 0, hwnd, NULL);
            DestroyMenu(menu);
            if (cmd == 1) PostMessageW(sb->parent, WM_APP_SIDEBAR_NOTE_ACTION, 1, (LPARAM)real_i);
            else if (cmd == 2) PostMessageW(sb->parent, WM_APP_SIDEBAR_NOTE_ACTION, 2, (LPARAM)real_i);
            else if (cmd == 3) PostMessageW(sb->parent, WM_APP_SIDEBAR_NOTE_ACTION, 0, -1);
            else if (cmd >= 10 && cmd <= 13) PostMessageW(sb->parent, WM_APP_SIDEBAR_NOTE_ACTION, (WPARAM)(10 + (cmd - 10)), (LPARAM)real_i);
            return 0;
        }

        case WM_VSCROLL: {
            int item_h = sb_spx(sb, NOTE_ITEM_H_LOGICAL);
            RECT rc; GetClientRect(hwnd, &rc);
            int vh = rc.bottom - rc.top - sb_spx(sb, NOTE_BAR_H_LOGICAL);
            if (vh < 1) vh = 1;
            SCROLLINFO si; memset(&si, 0, sizeof(si)); si.cbSize = sizeof(si); si.fMask = SIF_ALL;
            GetScrollInfo(hwnd, SB_VERT, &si);
            switch (LOWORD(wParam)) {
                case SB_LINEUP: sb->notes_scroll_y -= item_h; break;
                case SB_LINEDOWN: sb->notes_scroll_y += item_h; break;
                case SB_PAGEUP: sb->notes_scroll_y -= vh; break;
                case SB_PAGEDOWN: sb->notes_scroll_y += vh; break;
                case SB_THUMBTRACK:
                case SB_THUMBPOSITION: sb->notes_scroll_y = si.nTrackPos; break;
                default: return 0;
            }
            sb_update_notes_scrollbar(sb);
            InvalidateRect(hwnd, NULL, FALSE);
            return 0;
        }

        case WM_MOUSEWHEEL: {
            short delta = GET_WHEEL_DELTA_WPARAM(wParam);
            sb->notes_scroll_y -= (int)lround((double)delta * 0.7 * sb->dpi_scale);
            sb_update_notes_scrollbar(sb);
            InvalidateRect(hwnd, NULL, FALSE);
            return 0;
        }

        case WM_SIZE:
            sb_update_notes_scrollbar(sb);
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}
