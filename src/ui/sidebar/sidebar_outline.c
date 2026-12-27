#include "sidebar_internal.h"

void sb_exp_clear(ExpandedSet *es) { es->count = 0; }
void sb_exp_free(ExpandedSet *es) { free(es->items); es->items = NULL; es->count = 0; es->cap = 0; }
static bool exp_contains(const ExpandedSet *es, const PdfOutlineNode *n) {
    for (int32_t i = 0; i < es->count; i++) if (es->items[i] == n) return true;
    return false;
}
void sb_exp_toggle(ExpandedSet *es, const PdfOutlineNode *n) {
    for (int32_t i = 0; i < es->count; i++) {
        if (es->items[i] == n) {
            es->items[i] = es->items[--es->count];
            return;
        }
    }
    if (es->count >= es->cap) {
        int32_t ncap = es->cap ? es->cap * 2 : 64;
        const PdfOutlineNode **ni = (const PdfOutlineNode **)realloc(es->items, (size_t)ncap * sizeof(*ni));
        if (!ni) return;
        es->items = ni; es->cap = ncap;
    }
    es->items[es->count++] = n;
}


/* --- Accent-insensitive outline filtering & flattening --- */

static size_t normalize_wide_str(const wchar_t *src, uint32_t *dst, size_t max_out) {
    if (!src || max_out == 0) return 0;
    size_t out = 0;
    bool last_space = true;
    for (size_t i = 0; src[i] && out + 1 < max_out; i++) {
        uint32_t cp = (uint32_t)src[i];
        if (cp >= 0xD800 && cp <= 0xDBFF && src[i + 1]) {
            uint32_t lo = (uint32_t)src[i + 1];
            if (lo >= 0xDC00 && lo <= 0xDFFF) { cp = 0x10000 + (((cp - 0xD800) << 10) | (lo - 0xDC00)); i++; }
        }
        if (cp == 0 || cp == 0x00AD) continue;
        if (niro_is_space(cp)) { if (!last_space) { dst[out++] = ' '; last_space = true; } continue; }
        last_space = false;
        dst[out++] = niro_normalize_char(cp, false);
    }
    while (out > 0 && dst[out - 1] == ' ') out--;
    return out;
}

static bool title_matches_norm(const wchar_t *title, const uint32_t *qnorm, size_t qlen) {
    if (qlen == 0) return true;
    if (!title || !*title) return false;
    uint32_t tnorm[256];
    size_t tlen = normalize_wide_str(title, tnorm, 256);
    if (tlen < qlen) return false;
    size_t limit = tlen - qlen;
    for (size_t i = 0; i <= limit; i++) {
        if (tnorm[i] != qnorm[0]) continue;
        bool ok = true;
        for (size_t j = 1; j < qlen; j++) if (tnorm[i + j] != qnorm[j]) { ok = false; break; }
        if (ok) return true;
    }
    return false;
}

static bool node_or_desc_matches(const PdfOutlineNode *node, const uint32_t *qnorm, size_t qlen) {
    if (!node) return false;
    if (title_matches_norm(node->title, qnorm, qlen)) return true;
    for (const PdfOutlineNode *c = node->first_child; c; c = c->next_sibling) {
        if (node_or_desc_matches(c, qnorm, qlen)) return true;
    }
    return false;
}

static void push_row(SidebarState *sb, const PdfOutlineNode *node, uint16_t depth, bool has_ch, bool exp) {
    if (sb->row_count >= sb->row_cap) {
        int32_t ncap = sb->row_cap ? sb->row_cap * 2 : 128;
        OutlineFlatRow *nr = (OutlineFlatRow *)realloc(sb->rows, (size_t)ncap * sizeof(OutlineFlatRow));
        if (!nr) return;
        sb->rows = nr; sb->row_cap = ncap;
    }
    sb->rows[sb->row_count].node = node;
    sb->rows[sb->row_count].depth = depth;
    sb->rows[sb->row_count].has_children = has_ch ? 1 : 0;
    sb->rows[sb->row_count].expanded = exp ? 1 : 0;
    sb->rows[sb->row_count].pad = 0;
    sb->row_count++;
}

static void flatten_outline(SidebarState *sb, const PdfOutlineNode *node, uint16_t depth,
                            const uint32_t *qnorm, size_t qlen, int *auto_exp_budget) {
    bool filtering = (qlen > 0);
    for (const PdfOutlineNode *cur = node; cur; cur = cur->next_sibling) {
        if (filtering && !node_or_desc_matches(cur, qnorm, qlen)) continue;
        bool has_ch = (cur->first_child != NULL);
        bool is_exp = false;
        if (has_ch) {
            if (filtering && *auto_exp_budget > 0) { is_exp = true; (*auto_exp_budget)--; }
            else is_exp = exp_contains(&sb->expanded, cur);
        }
        push_row(sb, cur, depth, has_ch, is_exp);
        if (has_ch && is_exp) {
            flatten_outline(sb, cur->first_child, (uint16_t)(depth + 1), qnorm, qlen, auto_exp_budget);
        }
    }
}

void sb_update_virtual_scrollbar(HWND hwnd, int32_t item_count, int item_h, int *io_scroll_y) {
    RECT rc; GetClientRect(hwnd, &rc);
    int vh = rc.bottom - rc.top;
    if (item_h < 20) item_h = 20;
    double total_h = (double)item_count * (double)item_h;
    int max_y = total_h > (double)vh ? (int)ceil(total_h - (double)vh) : 0;
    if (*io_scroll_y < 0) *io_scroll_y = 0;
    if (*io_scroll_y > max_y) *io_scroll_y = max_y;

    const double MAX_SI = 100000000.0;
    SCROLLINFO si; memset(&si, 0, sizeof(si)); si.cbSize = sizeof(si);
    si.fMask = SIF_RANGE | SIF_PAGE | SIF_POS;
    if (total_h > MAX_SI && total_h > 0.0) {
        double r = MAX_SI / total_h;
        si.nMin = 0; si.nMax = (int)MAX_SI; si.nPage = (UINT)((double)vh * r); si.nPos = (int)((double)(*io_scroll_y) * r);
    } else {
        si.nMin = 0; si.nMax = (int)ceil(total_h); si.nPage = (UINT)(vh > 0 ? vh : 1); si.nPos = *io_scroll_y;
    }
    SetScrollInfo(hwnd, SB_VERT, &si, TRUE);
}

void sb_update_outline_scrollbar(SidebarState *sb) {
    sb_update_virtual_scrollbar(sb->tree, sb->row_count, sb_spx(sb, OUTLINE_ROW_H_LOGICAL), &sb->outline_scroll_y);
}
void sb_update_thumb_scrollbar(SidebarState *sb) {
    sb_update_virtual_scrollbar(sb->thumbs, sb->page_count, sb_spx(sb, THUMB_ITEM_H_LOGICAL), &sb->thumb_scroll_y);
}
void sb_update_results_scrollbar(SidebarState *sb) {
    int32_t count = sb->search ? search_client_match_count(sb->search) : 0;
    int hdr_h = (count > 0) ? sb_spx(sb, RESULT_HDR_H_LOGICAL) : 0;
    int item_h = sb_spx(sb, RESULT_ITEM_H_LOGICAL);
    RECT rc; GetClientRect(sb->results, &rc);
    int vh = (rc.bottom - rc.top) - hdr_h;
    if (vh < 1) vh = 1;
    double total_h = (double)count * (double)item_h;
    int max_y = total_h > (double)vh ? (int)ceil(total_h - (double)vh) : 0;
    if (sb->results_scroll_y < 0) sb->results_scroll_y = 0;
    if (sb->results_scroll_y > max_y) sb->results_scroll_y = max_y;
    const double MAX_SI = 100000000.0;
    SCROLLINFO si; memset(&si, 0, sizeof(si)); si.cbSize = sizeof(si);
    si.fMask = SIF_RANGE | SIF_PAGE | SIF_POS;
    if (total_h > MAX_SI && total_h > 0.0) {
        double r = MAX_SI / total_h;
        si.nMin = 0; si.nMax = (int)MAX_SI; si.nPage = (UINT)((double)vh * r); si.nPos = (int)((double)sb->results_scroll_y * r);
    } else {
        si.nMin = 0; si.nMax = (int)ceil(total_h); si.nPage = (UINT)vh; si.nPos = sb->results_scroll_y;
    }
    SetScrollInfo(sb->results, SB_VERT, &si, TRUE);
}

void sb_update_tab0_visibility(SidebarState *sb) {
    bool show_tab0 = (sb->active_tab == 0);
    ShowWindow(sb->filter_edit, (show_tab0 && sb->has_outline_items) ? SW_SHOW : SW_HIDE);
    ShowWindow(sb->tree, (show_tab0 && sb->has_outline_items && sb->has_filtered_items) ? SW_SHOW : SW_HIDE);
}

void sb_rebuild_outline_tree(SidebarState *sb) {
    if (!sb) return;
    wchar_t qbuf[128] = {0};
    if (sb->filter_edit) GetWindowTextW(sb->filter_edit, qbuf, 128);
    uint32_t qnorm[128];
    size_t qlen = normalize_wide_str(qbuf, qnorm, 128);
    sb->filter_has_text = (qlen > 0);
    sb->row_count = 0;
    sb->selected_row = -1;
    sb->hover_row = -1;
    if (sb->outline_root) {
        int budget = 250;
        flatten_outline(sb, sb->outline_root, 0, qnorm, qlen, &budget);
    }
    sb->has_filtered_items = (sb->row_count > 0);
    sb_update_outline_scrollbar(sb);
    sb_update_tab0_visibility(sb);
    InvalidateRect(sb->tree, NULL, FALSE);
    InvalidateRect(sb->host, NULL, FALSE);
}

void sb_ensure_outline_loaded(SidebarState *sb, PdfEngineState *eng) {
    if (sb->outline_loaded || !eng || !pdf_engine_is_open(eng)) return;
    sb->outline_loaded = true;
    if (sb->outline_root) { pdf_engine_free_outline(sb->outline_root); sb->outline_root = NULL; }
    sb_exp_clear(&sb->expanded);
    sb->outline_scroll_y = 0;
    sb->outline_root = pdf_engine_load_outline(eng);
    sb->has_outline_items = (sb->outline_root != NULL);
    sb_rebuild_outline_tree(sb);
}

/* --- Virtualized Owner-Draw Outline Window (replaces SysTreeView32 -> saves ~1.5-2 MB RAM!) --- */

LRESULT CALLBACK sb_OutlineWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    SidebarState *sb = (SidebarState *)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    if (!sb) return DefWindowProcW(hwnd, msg, wParam, lParam);

    switch (msg) {
        case WM_ERASEBKGND:
            return 1;

        case WM_PAINT: {
            PAINTSTRUCT ps;
            HDC hdc = BeginPaint(hwnd, &ps);
            RECT rc; GetClientRect(hwnd, &rc);
            int vw = rc.right - rc.left;
            int vh = rc.bottom - rc.top;
            ThemePalette pal = niro_get_palette(sb->theme);

            HBRUSH bg = CreateSolidBrush(pal.sidebar_bg);
            FillRect(hdc, &rc, bg);
            DeleteObject(bg);

            if (sb->row_count > 0 && vh > 0) {
                int row_h = sb_spx(sb, OUTLINE_ROW_H_LOGICAL);
                int first = sb->outline_scroll_y / row_h;
                int last = (sb->outline_scroll_y + vh) / row_h;
                if (first < 0) first = 0;
                if (last >= sb->row_count) last = sb->row_count - 1;

                HFONT oldf = (HFONT)SelectObject(hdc, sb->font);
                SetBkMode(hdc, TRANSPARENT);
                int indent_step = sb_spx(sb, 14);
                int chev_w = sb_spx(sb, 16);

                for (int32_t i = first; i <= last; i++) {
                    OutlineFlatRow r = sb->rows[i];
                    int iy = i * row_h - sb->outline_scroll_y;
                    RECT row_rc = { 0, iy, vw, iy + row_h };
                    bool sel = (i == sb->selected_row);
                    bool hov = (i == sb->hover_row);

                    if (sel || hov) {
                        HBRUSH rbr = CreateSolidBrush(sel ? pal.btn_active_bg : pal.btn_hover);
                        FillRect(hdc, &row_rc, rbr);
                        DeleteObject(rbr);
                    }
                    int x = sb_spx(sb, 6) + (int)r.depth * indent_step;
                    if (x > vw - sb_spx(sb, 48)) x = vw - sb_spx(sb, 48);

                    if (r.has_children) {
                        RECT crc = { x, iy, x + chev_w, iy + row_h };
                        SetTextColor(hdc, pal.text_secondary);
                        DrawTextW(hdc, r.expanded ? L"▾" : L"▸", -1, &crc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
                    }
                    RECT trc = { x + chev_w, iy, vw - sb_spx(sb, 6), iy + row_h };
                    SelectObject(hdc, sel ? sb->font_bold : sb->font);
                    SetTextColor(hdc, sel ? pal.btn_active_fg : pal.text_primary);
                    const wchar_t *txt = (r.node && r.node->title) ? r.node->title : L"(Sin título)";
                    DrawTextW(hdc, txt, -1, &trc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
                }
                SelectObject(hdc, oldf);
            }
            EndPaint(hwnd, &ps);
            return 0;
        }

        case WM_MOUSEMOVE: {
            int my = (short)HIWORD(lParam);
            int row_h = sb_spx(sb, OUTLINE_ROW_H_LOGICAL);
            int32_t idx = (sb->outline_scroll_y + my) / row_h;
            if (idx < 0 || idx >= sb->row_count) idx = -1;
            if (idx != sb->hover_row) {
                sb->hover_row = idx;
                InvalidateRect(hwnd, NULL, FALSE);
            }
            return 0;
        }

        case WM_LBUTTONDOWN: {
            int mx = (short)LOWORD(lParam);
            int my = (short)HIWORD(lParam);
            int row_h = sb_spx(sb, OUTLINE_ROW_H_LOGICAL);
            int32_t idx = (sb->outline_scroll_y + my) / row_h;
            if (idx >= 0 && idx < sb->row_count) {
                OutlineFlatRow r = sb->rows[idx];
                int indent_step = sb_spx(sb, 14);
                int x = sb_spx(sb, 6) + (int)r.depth * indent_step;
                if (r.has_children && mx >= x - sb_spx(sb, 4) && mx <= x + sb_spx(sb, 20)) {
                    sb_exp_toggle(&sb->expanded, r.node);
                    sb_rebuild_outline_tree(sb);
                    return 0;
                }
                sb->selected_row = idx;
                InvalidateRect(hwnd, NULL, FALSE);
                if (r.node && r.node->page_index >= 0 && r.node->page_index < sb->page_count) {
                    PostMessageW(sb->parent, WM_APP_SIDEBAR_GOTO, (WPARAM)r.node->page_index, 0);
                }
            }
            return 0;
        }

        case WM_VSCROLL: {
            int row_h = sb_spx(sb, OUTLINE_ROW_H_LOGICAL);
            RECT rc; GetClientRect(hwnd, &rc);
            int vh = rc.bottom - rc.top;
            double total_h = (double)sb->row_count * (double)row_h;
            const double MAX_SI = 100000000.0;
            SCROLLINFO si; memset(&si, 0, sizeof(si)); si.cbSize = sizeof(si); si.fMask = SIF_ALL;
            GetScrollInfo(hwnd, SB_VERT, &si);
            switch (LOWORD(wParam)) {
                case SB_LINEUP:   sb->outline_scroll_y -= row_h * 2; break;
                case SB_LINEDOWN: sb->outline_scroll_y += row_h * 2; break;
                case SB_PAGEUP:   sb->outline_scroll_y -= vh; break;
                case SB_PAGEDOWN: sb->outline_scroll_y += vh; break;
                case SB_THUMBTRACK:
                case SB_THUMBPOSITION:
                    sb->outline_scroll_y = (total_h > MAX_SI)
                        ? (int)((double)si.nTrackPos * (total_h / MAX_SI)) : si.nTrackPos;
                    break;
                default: return 0;
            }
            sb_update_outline_scrollbar(sb);
            InvalidateRect(hwnd, NULL, FALSE);
            return 0;
        }

        case WM_MOUSEWHEEL: {
            short delta = GET_WHEEL_DELTA_WPARAM(wParam);
            sb->outline_scroll_y -= (int)lround((double)delta * 0.6 * sb->dpi_scale);
            sb_update_outline_scrollbar(sb);
            InvalidateRect(hwnd, NULL, FALSE);
            return 0;
        }

        case WM_SIZE:
            sb_update_outline_scrollbar(sb);
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

