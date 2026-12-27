#include "sidebar_internal.h"

/* --- Virtualized Search Results Window --- */

static void draw_snippet_highlighted(HDC hdc, RECT rc, const wchar_t *text, uint8_t hl_start, uint8_t hl_len,
                                     HFONT font_reg, HFONT font_bold, ThemePalette pal) {
    if (!text || !text[0]) return;
    int tlen = (int)wcslen(text), s = (int)hl_start, l = (int)hl_len;
    if (s < 0) s = 0; if (s > tlen) s = tlen;
    if (l < 0 || s + l > tlen) l = tlen - s;
    int x = rc.left, h = rc.bottom - rc.top;
    SIZE sz = {0};
    SelectObject(hdc, font_reg);
    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, pal.text_secondary);
    if (s > 0 && x < rc.right) {
        GetTextExtentPoint32W(hdc, text, s, &sz);
        RECT pr = { x, rc.top, x + sz.cx < rc.right ? x + sz.cx : rc.right, rc.bottom };
        DrawTextW(hdc, text, s, &pr, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        x += sz.cx;
    }
    if (l > 0 && x < rc.right) {
        SelectObject(hdc, font_bold);
        GetTextExtentPoint32W(hdc, text + s, l, &sz);
        int end_x = x + sz.cx < rc.right ? x + sz.cx : rc.right;
        RECT hrc = { x - 1, rc.top + (h > 18 ? 1 : 0), end_x + 1, rc.bottom - (h > 18 ? 1 : 0) };
        ui_draw_round_rect(hdc, hrc, 3, pal.btn_active_bg, pal.btn_active_border);
        SetTextColor(hdc, pal.btn_active_fg);
        RECT tr = { x, rc.top, end_x, rc.bottom };
        DrawTextW(hdc, text + s, l, &tr, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        x = end_x + 1;
    }
    int rest = tlen - (s + l);
    if (rest > 0 && x < rc.right) {
        SelectObject(hdc, font_reg);
        SetTextColor(hdc, pal.text_secondary);
        RECT rr = { x, rc.top, rc.right, rc.bottom };
        DrawTextW(hdc, text + s + l, rest, &rr, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
    }
}

LRESULT CALLBACK sb_ResultsWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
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

            int32_t m_count = 0;
            const SearchMatch *matches = sb->search ? search_client_lock_matches(sb->search, &m_count) : NULL;
            const SearchSnippet *snippets = sb->search ? search_client_get_snippets_locked(sb->search) : NULL;

            SetBkMode(hdc, TRANSPARENT);
            if (m_count <= 0 || !matches) {
                if (sb->search) search_client_unlock_matches(sb->search);
                HFONT oldf = (HFONT)SelectObject(hdc, sb->font);
                RECT msg_rc = { sb_spx(sb, 14), sb_spx(sb, 24), vw - sb_spx(sb, 14), vh - sb_spx(sb, 14) };
                SetTextColor(hdc, pal.text_secondary);
                const wchar_t *empty_txt = (sb->search && search_client_is_running(sb->search))
                    ? i18n_tr(STR_STATUS_SEARCHING) : i18n_tr(STR_SB_NO_RESULTS);
                DrawTextW(hdc, empty_txt, -1, &msg_rc, DT_CENTER | DT_TOP | DT_WORDBREAK);
                SelectObject(hdc, oldf);
                EndPaint(hwnd, &ps);
                return 0;
            }

            int hdr_h = sb_spx(sb, RESULT_HDR_H_LOGICAL);
            int item_h = sb_spx(sb, RESULT_ITEM_H_LOGICAL);
            /* Count distinct matching pages in O(N) scan (zero extra heap!) */
            int32_t distinct_pages = 0, last_p = -1;
            for (int32_t k = 0; k < m_count; k++) {
                if (matches[k].page_index != last_p) { distinct_pages++; last_p = matches[k].page_index; }
            }
            RECT hdr_rc = { 0, 0, vw, hdr_h };
            HBRUSH hbr = CreateSolidBrush(pal.surface_bg); FillRect(hdc, &hdr_rc, hbr); DeleteObject(hbr);
            HFONT oldf = (HFONT)SelectObject(hdc, sb->font_bold);
            SetTextColor(hdc, pal.text_secondary);
            wchar_t sum_buf[64];
            swprintf_s(sum_buf, 64, i18n_tr(STR_SB_RESULTS_SUMMARY_FMT), m_count, distinct_pages);
            RECT htx = { sb_spx(sb, 10), 0, vw - sb_spx(sb, 10), hdr_h };
            DrawTextW(hdc, sum_buf, -1, &htx, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
            HPEN sep_pen = CreatePen(PS_SOLID, 1, pal.border_line);
            HPEN oldp = (HPEN)SelectObject(hdc, sep_pen);
            MoveToEx(hdc, 0, hdr_h - 1, NULL); LineTo(hdc, vw, hdr_h - 1);

            int list_h = vh > hdr_h ? vh - hdr_h : 1;
            int first = sb->results_scroll_y / item_h;
            int last = (sb->results_scroll_y + list_h) / item_h;
            if (first < 0) first = 0;
            if (last >= m_count) last = m_count - 1;

            int saved = SaveDC(hdc);
            IntersectClipRect(hdc, 0, hdr_h, vw, vh);
            SelectObject(hdc, sb->font);
            int pad_x = sb_spx(sb, 10);

            for (int32_t i = first; i <= last; i++) {
                int iy = hdr_h + i * item_h - sb->results_scroll_y;
                bool active = (i == sb->active_match);
                RECT row = { 0, iy, vw, iy + item_h };
                if (active) {
                    HBRUSH abr = CreateSolidBrush(pal.btn_active_bg); FillRect(hdc, &row, abr); DeleteObject(abr);
                    RECT strip = { 0, iy, sb_spx(sb, 3), iy + item_h };
                    HBRUSH sbr = CreateSolidBrush(pal.btn_active_border); FillRect(hdc, &strip, sbr); DeleteObject(sbr);
                }
                wchar_t pg_lbl[32], idx_lbl[24];
                swprintf(pg_lbl, 32, i18n_tr(STR_SB_PAGE_FMT), matches[i].page_index + 1);
                swprintf(idx_lbl, 24, L"#%d", i + 1);
                SelectObject(hdc, sb->font_bold);
                SetTextColor(hdc, active ? pal.btn_active_fg : pal.text_primary);
                RECT top_l = { pad_x, iy + sb_spx(sb, 5), vw - sb_spx(sb, 48), iy + sb_spx(sb, 24) };
                DrawTextW(hdc, pg_lbl, -1, &top_l, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
                SelectObject(hdc, sb->font);
                SetTextColor(hdc, pal.text_secondary);
                RECT top_r = { vw - sb_spx(sb, 52), iy + sb_spx(sb, 5), vw - pad_x, iy + sb_spx(sb, 24) };
                DrawTextW(hdc, idx_lbl, -1, &top_r, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
                if (snippets) {
                    RECT snip_rc = { pad_x, iy + sb_spx(sb, 25), vw - pad_x, iy + item_h - sb_spx(sb, 6) };
                    draw_snippet_highlighted(hdc, snip_rc, snippets[i].text, snippets[i].match_start, snippets[i].match_len,
                                             sb->font, sb->font_bold, pal);
                }
                MoveToEx(hdc, 0, iy + item_h - 1, NULL); LineTo(hdc, vw, iy + item_h - 1);
            }
            RestoreDC(hdc, saved);
            SelectObject(hdc, oldp); DeleteObject(sep_pen);
            SelectObject(hdc, oldf);
            search_client_unlock_matches(sb->search);
            EndPaint(hwnd, &ps);
            return 0;
        }

        case WM_VSCROLL: {
            int32_t m_count = sb->search ? search_client_match_count(sb->search) : 0;
            int item_h = sb_spx(sb, RESULT_ITEM_H_LOGICAL);
            RECT rc; GetClientRect(hwnd, &rc); int vh = rc.bottom - rc.top;
            double total_h = (double)m_count * (double)item_h;
            const double MAX_SI = 100000000.0;
            SCROLLINFO si; memset(&si, 0, sizeof(si)); si.cbSize = sizeof(si); si.fMask = SIF_ALL;
            GetScrollInfo(hwnd, SB_VERT, &si);
            switch (LOWORD(wParam)) {
                case SB_LINEUP: sb->results_scroll_y -= item_h; break;
                case SB_LINEDOWN: sb->results_scroll_y += item_h; break;
                case SB_PAGEUP: sb->results_scroll_y -= vh; break;
                case SB_PAGEDOWN: sb->results_scroll_y += vh; break;
                case SB_THUMBTRACK:
                case SB_THUMBPOSITION:
                    sb->results_scroll_y = (total_h > MAX_SI) ? (int)((double)si.nTrackPos * (total_h / MAX_SI)) : si.nTrackPos;
                    break;
                default: return 0;
            }
            sb_update_results_scrollbar(sb);
            InvalidateRect(hwnd, NULL, FALSE);
            return 0;
        }

        case WM_MOUSEWHEEL: {
            short delta = GET_WHEEL_DELTA_WPARAM(wParam);
            sb->results_scroll_y -= (int)lround((double)delta * 0.7 * sb->dpi_scale);
            sb_update_results_scrollbar(sb);
            InvalidateRect(hwnd, NULL, FALSE);
            return 0;
        }

        case WM_LBUTTONDOWN: {
            int my = (short)HIWORD(lParam);
            int hdr_h = sb_spx(sb, RESULT_HDR_H_LOGICAL);
            if (my < hdr_h) return 0;
            int32_t m_count = sb->search ? search_client_match_count(sb->search) : 0;
            int item_h = sb_spx(sb, RESULT_ITEM_H_LOGICAL);
            int32_t clicked = (sb->results_scroll_y + (my - hdr_h)) / item_h;
            if (clicked >= 0 && clicked < m_count)
                PostMessageW(sb->parent, WM_APP_SIDEBAR_MATCH, (WPARAM)clicked, 0);
            return 0;
        }

        case WM_SIZE:
            sb_update_results_scrollbar(sb);
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

