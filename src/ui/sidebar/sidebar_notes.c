#include "sidebar_internal.h"

/* --- Virtualized Study Notes Window (0 bytes allocated when note_count == 0) --- */

static COLORREF note_swatch_color(uint8_t color_id) {
    switch (color_id & 3) {
        case 1:  return RGB(82, 196, 114);  /* Green */
        case 2:  return RGB(90, 156, 248);  /* Blue */
        case 3:  return RGB(242, 116, 159); /* Pink */
        default: return RGB(247, 201, 72);  /* Yellow */
    }
}

void sb_update_notes_scrollbar(SidebarState *sb) {
    if (!sb || !sb->notes_wnd) return;
    int item_h = sb_spx(sb, NOTE_ITEM_H_LOGICAL);
    sb_update_virtual_scrollbar(sb->notes_wnd, sb->note_count, item_h, &sb->notes_scroll_y);
}

static RECT notes_export_btn_rc(const SidebarState *sb, int vw) {
    int pad = sb_spx(sb, 8);
    int bar_h = sb_spx(sb, NOTE_BAR_H_LOGICAL);
    return (RECT){ pad, sb_spx(sb, 5), vw - pad, bar_h - sb_spx(sb, 5) };
}

LRESULT CALLBACK sb_NotesWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    SidebarState *sb = (SidebarState *)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    if (!sb) return DefWindowProcW(hwnd, msg, wParam, lParam);

    switch (msg) {
        case WM_ERASEBKGND:
            return 1;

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

            int bar_h = sb_spx(sb, NOTE_BAR_H_LOGICAL);
            int item_h = sb_spx(sb, NOTE_ITEM_H_LOGICAL);
            int list_top = bar_h;
            int list_h = vh > bar_h ? vh - bar_h : 1;

            int saved = SaveDC(hdc);
            IntersectClipRect(hdc, 0, list_top, vw, vh);
            int first = sb->notes_scroll_y / item_h;
            int last = (sb->notes_scroll_y + list_h) / item_h;
            if (first < 0) first = 0;
            if (last >= sb->note_count) last = sb->note_count - 1;

            HPEN sep_pen = CreatePen(PS_SOLID, 1, pal.border_line);
            HPEN oldp = (HPEN)SelectObject(hdc, sep_pen);
            int pad_x = sb_spx(sb, 10);
            int sw_sz = sb_spx(sb, 10);

            for (int32_t i = first; i <= last; i++) {
                const StudyNote *sn = &sb->notes_ptr[i];
                int iy = list_top + i * item_h - sb->notes_scroll_y;
                if (i == sb->hover_note) {
                    RECT hr = { 0, iy, vw, iy + item_h };
                    HBRUSH hbr = CreateSolidBrush(pal.btn_hover);
                    FillRect(hdc, &hr, hbr);
                    DeleteObject(hbr);
                }
                RECT swatch = { pad_x, iy + sb_spx(sb, 9), pad_x + sw_sz, iy + sb_spx(sb, 9) + sw_sz };
                COLORREF col = note_swatch_color(sn->color_id);
                ui_draw_round_rect(hdc, swatch, sb_spx(sb, 3), col, pal.border_line);

                wchar_t pg_lbl[32];
                swprintf(pg_lbl, 32, i18n_tr(STR_SB_PAGE_FMT), sn->page_index + 1);
                SelectObject(hdc, sb->font_bold);
                SetTextColor(hdc, pal.text_primary);
                RECT tr = { pad_x + sw_sz + sb_spx(sb, 7), iy + sb_spx(sb, 5), vw - pad_x, iy + sb_spx(sb, 23) };
                DrawTextW(hdc, pg_lbl, -1, &tr, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

                SelectObject(hdc, sb->font);
                SetTextColor(hdc, sn->text[0] ? pal.text_secondary : pal.text_secondary);
                RECT br = { pad_x, iy + sb_spx(sb, 24), vw - pad_x, iy + item_h - sb_spx(sb, 5) };
                const wchar_t *body = sn->text[0] ? sn->text : i18n_tr(STR_SB_NOTE_NO_TEXT);
                DrawTextW(hdc, body, -1, &br, DT_LEFT | DT_TOP | DT_WORDBREAK | DT_END_ELLIPSIS | DT_NOPREFIX);

                MoveToEx(hdc, 0, iy + item_h - 1, NULL); LineTo(hdc, vw, iy + item_h - 1);
            }
            SelectObject(hdc, oldp); DeleteObject(sep_pen);
            RestoreDC(hdc, saved);

            /* Top Export Markdown bar */
            RECT bbar = { 0, 0, vw, bar_h };
            HBRUSH bbr = CreateSolidBrush(pal.surface_bg);
            FillRect(hdc, &bbar, bbr);
            DeleteObject(bbr);
            RECT eb = notes_export_btn_rc(sb, vw);
            ui_draw_styled_button(hdc, eb, i18n_tr(STR_SB_EXPORT_MD), sb->font, pal, pal.surface_bg,
                                  sb->hover_note == -2, false, false, false, false, sb_spx(sb, 6));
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
                if (my < bar_h) nh = -2;
                else {
                    int idx = (sb->notes_scroll_y + (my - bar_h)) / item_h;
                    if (idx >= 0 && idx < sb->note_count) nh = idx;
                }
            }
            if (nh != sb->hover_note) { sb->hover_note = nh; InvalidateRect(hwnd, NULL, FALSE); }
            return 0;
        }

        case WM_LBUTTONDOWN: {
            int my = (short)HIWORD(lParam);
            if (!sb->notes_ptr || sb->note_count <= 0) return 0;
            int bar_h = sb_spx(sb, NOTE_BAR_H_LOGICAL);
            if (my < bar_h) {
                PostMessageW(sb->parent, WM_APP_SIDEBAR_NOTE_ACTION, 0, -1); /* 0 = export .md */
                return 0;
            }
            int item_h = sb_spx(sb, NOTE_ITEM_H_LOGICAL);
            int32_t clicked = (sb->notes_scroll_y + (my - bar_h)) / item_h;
            if (clicked >= 0 && clicked < sb->note_count) {
                PostMessageW(sb->parent, WM_APP_SIDEBAR_NOTE_GOTO, (WPARAM)clicked, 0);
            }
            return 0;
        }

        case WM_RBUTTONUP: {
            int mx = (short)LOWORD(lParam), my = (short)HIWORD(lParam);
            if (!sb->notes_ptr || sb->note_count <= 0) return 0;
            int bar_h = sb_spx(sb, NOTE_BAR_H_LOGICAL);
            int item_h = sb_spx(sb, NOTE_ITEM_H_LOGICAL);
            if (my < bar_h) return 0;
            int32_t clicked = (sb->notes_scroll_y + (my - bar_h)) / item_h;
            if (clicked < 0 || clicked >= sb->note_count) return 0;

            HMENU menu = CreatePopupMenu();
            AppendMenuW(menu, MF_STRING, 1, i18n_tr(STR_NOTE_EDIT));
            HMENU csub = CreatePopupMenu();
            AppendMenuW(csub, MF_STRING | ((sb->notes_ptr[clicked].color_id & 3) == 0 ? MF_CHECKED : 0), 10, i18n_tr(STR_NOTE_COL_YELLOW));
            AppendMenuW(csub, MF_STRING | ((sb->notes_ptr[clicked].color_id & 3) == 1 ? MF_CHECKED : 0), 11, i18n_tr(STR_NOTE_COL_GREEN));
            AppendMenuW(csub, MF_STRING | ((sb->notes_ptr[clicked].color_id & 3) == 2 ? MF_CHECKED : 0), 12, i18n_tr(STR_NOTE_COL_BLUE));
            AppendMenuW(csub, MF_STRING | ((sb->notes_ptr[clicked].color_id & 3) == 3 ? MF_CHECKED : 0), 13, i18n_tr(STR_NOTE_COL_PINK));
            AppendMenuW(menu, MF_POPUP, (UINT_PTR)csub, i18n_tr(STR_NOTE_COLOR_MENU));
            AppendMenuW(menu, MF_SEPARATOR, 0, NULL);
            AppendMenuW(menu, MF_STRING, 2, i18n_tr(STR_NOTE_DELETE));
            AppendMenuW(menu, MF_SEPARATOR, 0, NULL);
            AppendMenuW(menu, MF_STRING, 3, i18n_tr(STR_SB_EXPORT_MD));

            POINT pt = { mx, my };
            ClientToScreen(hwnd, &pt);
            int cmd = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, pt.x, pt.y, 0, hwnd, NULL);
            DestroyMenu(menu);
            if (cmd == 1) PostMessageW(sb->parent, WM_APP_SIDEBAR_NOTE_ACTION, 1, (LPARAM)clicked);      /* edit */
            else if (cmd == 2) PostMessageW(sb->parent, WM_APP_SIDEBAR_NOTE_ACTION, 2, (LPARAM)clicked); /* delete */
            else if (cmd == 3) PostMessageW(sb->parent, WM_APP_SIDEBAR_NOTE_ACTION, 0, -1);              /* export */
            else if (cmd >= 10 && cmd <= 13) PostMessageW(sb->parent, WM_APP_SIDEBAR_NOTE_ACTION, (WPARAM)(10 + (cmd - 10)), (LPARAM)clicked);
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
