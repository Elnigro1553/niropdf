#include "sidebar_internal.h"

void sb_clear_thumb_cache(SidebarState *sb) {
    for (int i = 0; i < MAX_THUMB_CACHE; i++) {
        if (sb->cache[i].hbmp) { DeleteObject(sb->cache[i].hbmp); sb->cache[i].hbmp = NULL; }
        sb->cache[i].page_index = -1;
        sb->cache[i].w = 0; sb->cache[i].h = 0; sb->cache[i].last_use = 0;
    }
}

ThumbCacheEntry *sb_find_thumb(SidebarState *sb, int32_t page_index) {
    for (int i = 0; i < MAX_THUMB_CACHE; i++) {
        if (sb->cache[i].page_index == page_index) {
            sb->cache[i].last_use = ++sb->tick;
            return &sb->cache[i];
        }
    }
    return NULL;
}

void sb_store_thumb(SidebarState *sb, int32_t page_index, HBITMAP hbmp, int w, int h) {
    int victim = 0;
    uint32_t oldest = UINT32_MAX;
    for (int i = 0; i < MAX_THUMB_CACHE; i++) {
        if (sb->cache[i].page_index < 0) { victim = i; break; }
        if (sb->cache[i].last_use < oldest) { oldest = sb->cache[i].last_use; victim = i; }
    }
    if (sb->cache[victim].hbmp) DeleteObject(sb->cache[victim].hbmp);
    sb->cache[victim].page_index = page_index;
    sb->cache[victim].hbmp = hbmp;
    sb->cache[victim].w = w;
    sb->cache[victim].h = h;
    sb->cache[victim].last_use = ++sb->tick;
}


/* --- Virtualized Thumbnails Window --- */

LRESULT CALLBACK sb_ThumbsWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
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

            if (sb->page_count > 0 && vh > 0) {
                int item_h = sb_spx(sb, THUMB_ITEM_H_LOGICAL);
                int first = sb->thumb_scroll_y / item_h;
                int last = (sb->thumb_scroll_y + vh) / item_h;
                if (first < 0) first = 0;
                if (last >= sb->page_count) last = sb->page_count - 1;

                HDC mem_dc = CreateCompatibleDC(hdc);
                HFONT old_font = (HFONT)SelectObject(hdc, sb->font);
                SetBkMode(hdc, TRANSPARENT);
                int box_w = sb_spx(sb, THUMB_MAX_W_LOGICAL + 8);
                int box_h = sb_spx(sb, THUMB_MAX_H_LOGICAL + 8);

                for (int32_t i = first; i <= last; i++) {
                    int iy = i * item_h - sb->thumb_scroll_y;
                    int bx = (vw - box_w) / 2, by = iy + sb_spx(sb, 6);
                    if (i == sb->current_page) {
                        RECT sel_rc = { 4, iy + 2, vw - 4, iy + item_h - 2 };
                        HBRUSH sbr = CreateSolidBrush(pal.btn_active_bg);
                        FillRect(hdc, &sel_rc, sbr); DeleteObject(sbr);
                    }
                    RECT box_rc = { bx, by, bx + box_w, by + box_h };
                    HBRUSH wbr = CreateSolidBrush(sb->theme == THEME_DARK ? RGB(0x27, 0x2B, 0x33) : RGB(0xFF, 0xFF, 0xFF));
                    FillRect(hdc, &box_rc, wbr); DeleteObject(wbr);
                    HPEN pen = CreatePen(PS_SOLID, i == sb->current_page ? 2 : 1,
                                         i == sb->current_page ? pal.btn_active_border : pal.page_border);
                    HPEN oldp = (HPEN)SelectObject(hdc, pen);
                    SelectObject(hdc, GetStockObject(NULL_BRUSH));
                    Rectangle(hdc, box_rc.left, box_rc.top, box_rc.right, box_rc.bottom);
                    SelectObject(hdc, oldp); DeleteObject(pen);

                    ThumbCacheEntry *ce = sb_find_thumb(sb, i);
                    if (ce && ce->hbmp && mem_dc) {
                        HGDIOBJ oldb = SelectObject(mem_dc, ce->hbmp);
                        BitBlt(hdc, bx + (box_w - ce->w) / 2, by + (box_h - ce->h) / 2, ce->w, ce->h, mem_dc, 0, 0, SRCCOPY);
                        SelectObject(mem_dc, oldb);
                    }
                    wchar_t num[16]; swprintf(num, 16, L"%d", i + 1);
                    RECT txt_rc = { 0, by + box_h + 2, vw, iy + item_h - 2 };
                    SetTextColor(hdc, i == sb->current_page ? pal.btn_active_fg : pal.text_secondary);
                    DrawTextW(hdc, num, -1, &txt_rc, DT_CENTER | DT_TOP | DT_SINGLELINE);
                }
                SelectObject(hdc, old_font);
                if (mem_dc) DeleteDC(mem_dc);
            }
            EndPaint(hwnd, &ps);
            return 0;
        }

        case WM_VSCROLL: {
            int item_h = sb_spx(sb, THUMB_ITEM_H_LOGICAL);
            RECT rc; GetClientRect(hwnd, &rc); int vh = rc.bottom - rc.top;
            double total_h = (double)sb->page_count * (double)item_h;
            const double MAX_SI = 100000000.0;
            SCROLLINFO si; memset(&si, 0, sizeof(si)); si.cbSize = sizeof(si); si.fMask = SIF_ALL;
            GetScrollInfo(hwnd, SB_VERT, &si);
            switch (LOWORD(wParam)) {
                case SB_LINEUP: sb->thumb_scroll_y -= 48; break;
                case SB_LINEDOWN: sb->thumb_scroll_y += 48; break;
                case SB_PAGEUP: sb->thumb_scroll_y -= vh; break;
                case SB_PAGEDOWN: sb->thumb_scroll_y += vh; break;
                case SB_THUMBTRACK:
                case SB_THUMBPOSITION:
                    sb->thumb_scroll_y = (total_h > MAX_SI) ? (int)((double)si.nTrackPos * (total_h / MAX_SI)) : si.nTrackPos;
                    break;
                default: return 0;
            }
            sb_update_thumb_scrollbar(sb);
            InvalidateRect(hwnd, NULL, FALSE);
            return 0;
        }

        case WM_MOUSEWHEEL: {
            short delta = GET_WHEEL_DELTA_WPARAM(wParam);
            sb->thumb_scroll_y -= (int)lround((double)delta * 0.8 * sb->dpi_scale);
            sb_update_thumb_scrollbar(sb);
            InvalidateRect(hwnd, NULL, FALSE);
            return 0;
        }

        case WM_LBUTTONDOWN: {
            int my = (short)HIWORD(lParam);
            int item_h = sb_spx(sb, THUMB_ITEM_H_LOGICAL);
            int32_t clicked = (sb->thumb_scroll_y + my) / item_h;
            if (clicked >= 0 && clicked < sb->page_count)
                PostMessageW(sb->parent, WM_APP_SIDEBAR_GOTO, (WPARAM)clicked, 0);
            return 0;
        }

        case WM_SIZE:
            sb_update_thumb_scrollbar(sb);
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

