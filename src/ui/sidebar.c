#include "sidebar.h"
#include "ui_chrome.h"
#include "i18n.h"
#include <commctrl.h>

#define MAX_THUMB_CACHE        16
#define THUMB_ITEM_H_LOGICAL  184
#define THUMB_MAX_W_LOGICAL   124
#define THUMB_MAX_H_LOGICAL   152
#define SIDEBAR_TAB_H_LOGICAL  30
#define FILTER_BAR_H_LOGICAL   36
#define OUTLINE_ROW_H_LOGICAL  24
#define RESULT_ITEM_H_LOGICAL  54

#define IDC_SB_FILTER         4001
#define IDT_SB_FILTER         1

typedef struct ThumbCacheEntry {
    int32_t page_index;
    HBITMAP hbmp;
    int w;
    int h;
    uint32_t last_use;
} ThumbCacheEntry;

/* Virtualized flat outline row (16 bytes/node vs ~600+ bytes inside SysTreeView32!) */
typedef struct OutlineFlatRow {
    const PdfOutlineNode *node;
    uint16_t depth;
    uint8_t has_children;
    uint8_t expanded;
    uint32_t pad;
} OutlineFlatRow;

/* Expand state map keyed by node pointer (only allocated for expanded nodes) */
typedef struct ExpandedSet {
    const PdfOutlineNode **items;
    int32_t count;
    int32_t cap;
} ExpandedSet;

struct SidebarState {
    HWND parent;
    HWND host;
    HWND filter_edit;
    HWND tree;    /* Now our lightweight virtualized NiroSidebarOutline (zero SysTreeView32!) */
    HWND thumbs;
    HWND results;
    HFONT font;
    HFONT font_bold;
    HBRUSH edit_bg;
    ReadingTheme theme;
    double dpi_scale;

    bool visible;
    int width_px;
    int active_tab; /* 0 = Índice, 1 = Miniaturas, 2 = Resultados */
    bool outline_loaded;
    bool has_outline_items;
    bool filter_has_text;
    bool has_filtered_items;
    PdfOutlineNode *outline_root;
    OutlineFlatRow *rows;
    int32_t row_count;
    int32_t row_cap;
    int32_t selected_row;
    int32_t hover_row;
    int outline_scroll_y;
    ExpandedSet expanded;

    int32_t page_count;
    int32_t current_page;
    int thumb_scroll_y;
    int results_scroll_y;
    int32_t active_match;
    SearchClient *search;
    uint32_t tick;

    ThumbCacheEntry cache[MAX_THUMB_CACHE];
};

static SidebarState *g_sb_host_ctx = NULL;

static int sb_spx(const SidebarState *sb, int logical) {
    return (int)lround((double)logical * sb->dpi_scale);
}

static void exp_clear(ExpandedSet *es) { es->count = 0; }
static void exp_free(ExpandedSet *es) { free(es->items); es->items = NULL; es->count = 0; es->cap = 0; }
static bool exp_contains(const ExpandedSet *es, const PdfOutlineNode *n) {
    for (int32_t i = 0; i < es->count; i++) if (es->items[i] == n) return true;
    return false;
}
static void exp_toggle(ExpandedSet *es, const PdfOutlineNode *n) {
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

static void clear_thumb_cache(SidebarState *sb) {
    for (int i = 0; i < MAX_THUMB_CACHE; i++) {
        if (sb->cache[i].hbmp) { DeleteObject(sb->cache[i].hbmp); sb->cache[i].hbmp = NULL; }
        sb->cache[i].page_index = -1;
        sb->cache[i].w = 0; sb->cache[i].h = 0; sb->cache[i].last_use = 0;
    }
}

static ThumbCacheEntry *find_thumb(SidebarState *sb, int32_t page_index) {
    for (int i = 0; i < MAX_THUMB_CACHE; i++) {
        if (sb->cache[i].page_index == page_index) {
            sb->cache[i].last_use = ++sb->tick;
            return &sb->cache[i];
        }
    }
    return NULL;
}

static void store_thumb(SidebarState *sb, int32_t page_index, HBITMAP hbmp, int w, int h) {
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

static void update_virtual_scrollbar(HWND hwnd, int32_t item_count, int item_h, int *io_scroll_y) {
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

static void update_outline_scrollbar(SidebarState *sb) {
    update_virtual_scrollbar(sb->tree, sb->row_count, sb_spx(sb, OUTLINE_ROW_H_LOGICAL), &sb->outline_scroll_y);
}
static void update_thumb_scrollbar(SidebarState *sb) {
    update_virtual_scrollbar(sb->thumbs, sb->page_count, sb_spx(sb, THUMB_ITEM_H_LOGICAL), &sb->thumb_scroll_y);
}
static void update_results_scrollbar(SidebarState *sb) {
    int32_t count = sb->search ? search_client_match_count(sb->search) : 0;
    update_virtual_scrollbar(sb->results, count, sb_spx(sb, RESULT_ITEM_H_LOGICAL), &sb->results_scroll_y);
}

static void update_tab0_visibility(SidebarState *sb) {
    bool show_tab0 = (sb->active_tab == 0);
    ShowWindow(sb->filter_edit, (show_tab0 && sb->has_outline_items) ? SW_SHOW : SW_HIDE);
    ShowWindow(sb->tree, (show_tab0 && sb->has_outline_items && sb->has_filtered_items) ? SW_SHOW : SW_HIDE);
}

static void rebuild_outline_tree(SidebarState *sb) {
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
    update_outline_scrollbar(sb);
    update_tab0_visibility(sb);
    InvalidateRect(sb->tree, NULL, FALSE);
    InvalidateRect(sb->host, NULL, FALSE);
}

static void ensure_outline_loaded(SidebarState *sb, PdfEngineState *eng) {
    if (sb->outline_loaded || !eng || !pdf_engine_is_open(eng)) return;
    sb->outline_loaded = true;
    if (sb->outline_root) { pdf_engine_free_outline(sb->outline_root); sb->outline_root = NULL; }
    exp_clear(&sb->expanded);
    sb->outline_scroll_y = 0;
    sb->outline_root = pdf_engine_load_outline(eng);
    sb->has_outline_items = (sb->outline_root != NULL);
    rebuild_outline_tree(sb);
}

/* --- Virtualized Owner-Draw Outline Window (replaces SysTreeView32 -> saves ~1.5-2 MB RAM!) --- */

static LRESULT CALLBACK OutlineWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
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
                    exp_toggle(&sb->expanded, r.node);
                    rebuild_outline_tree(sb);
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
            update_outline_scrollbar(sb);
            InvalidateRect(hwnd, NULL, FALSE);
            return 0;
        }

        case WM_MOUSEWHEEL: {
            short delta = GET_WHEEL_DELTA_WPARAM(wParam);
            sb->outline_scroll_y -= (int)lround((double)delta * 0.6 * sb->dpi_scale);
            update_outline_scrollbar(sb);
            InvalidateRect(hwnd, NULL, FALSE);
            return 0;
        }

        case WM_SIZE:
            update_outline_scrollbar(sb);
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

/* --- Virtualized Thumbnails Window --- */

static LRESULT CALLBACK ThumbsWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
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

                    ThumbCacheEntry *ce = find_thumb(sb, i);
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
            update_thumb_scrollbar(sb);
            InvalidateRect(hwnd, NULL, FALSE);
            return 0;
        }

        case WM_MOUSEWHEEL: {
            short delta = GET_WHEEL_DELTA_WPARAM(wParam);
            sb->thumb_scroll_y -= (int)lround((double)delta * 0.8 * sb->dpi_scale);
            update_thumb_scrollbar(sb);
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
            update_thumb_scrollbar(sb);
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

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

static LRESULT CALLBACK ResultsWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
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

            int item_h = sb_spx(sb, RESULT_ITEM_H_LOGICAL);
            int first = sb->results_scroll_y / item_h;
            int last = (sb->results_scroll_y + vh) / item_h;
            if (first < 0) first = 0;
            if (last >= m_count) last = m_count - 1;

            HFONT oldf = (HFONT)SelectObject(hdc, sb->font);
            HPEN sep_pen = CreatePen(PS_SOLID, 1, pal.border_line);
            HPEN oldp = (HPEN)SelectObject(hdc, sep_pen);
            int pad_x = sb_spx(sb, 10);

            for (int32_t i = first; i <= last; i++) {
                int iy = i * item_h - sb->results_scroll_y;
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
            update_results_scrollbar(sb);
            InvalidateRect(hwnd, NULL, FALSE);
            return 0;
        }

        case WM_MOUSEWHEEL: {
            short delta = GET_WHEEL_DELTA_WPARAM(wParam);
            sb->results_scroll_y -= (int)lround((double)delta * 0.7 * sb->dpi_scale);
            update_results_scrollbar(sb);
            InvalidateRect(hwnd, NULL, FALSE);
            return 0;
        }

        case WM_LBUTTONDOWN: {
            int my = (short)HIWORD(lParam);
            int32_t m_count = sb->search ? search_client_match_count(sb->search) : 0;
            int item_h = sb_spx(sb, RESULT_ITEM_H_LOGICAL);
            int32_t clicked = (sb->results_scroll_y + my) / item_h;
            if (clicked >= 0 && clicked < m_count)
                PostMessageW(sb->parent, WM_APP_SIDEBAR_MATCH, (WPARAM)clicked, 0);
            return 0;
        }

        case WM_SIZE:
            update_results_scrollbar(sb);
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

/* --- Sidebar Host Window --- */

static void switch_sidebar_tab(SidebarState *sb, int new_tab) {
    if (new_tab < 0 || new_tab > 2 || new_tab == sb->active_tab) return;
    sb->active_tab = new_tab;
    if (new_tab != 1) clear_thumb_cache(sb);
    update_tab0_visibility(sb);
    ShowWindow(sb->thumbs, new_tab == 1 ? SW_SHOW : SW_HIDE);
    ShowWindow(sb->results, new_tab == 2 ? SW_SHOW : SW_HIDE);
    if (new_tab == 1) { update_thumb_scrollbar(sb); InvalidateRect(sb->thumbs, NULL, FALSE); }
    else if (new_tab == 2) { update_results_scrollbar(sb); InvalidateRect(sb->results, NULL, FALSE); }
    InvalidateRect(sb->host, NULL, FALSE);
}

static LRESULT CALLBACK SidebarHostProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    SidebarState *sb = (SidebarState *)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    if (!sb) sb = g_sb_host_ctx;
    if (!sb) return DefWindowProcW(hwnd, msg, wParam, lParam);

    switch (msg) {
        case WM_ERASEBKGND:
            return 1;

        case WM_PAINT: {
            PAINTSTRUCT ps;
            HDC hdc = BeginPaint(hwnd, &ps);
            RECT rc; GetClientRect(hwnd, &rc);
            int w = rc.right - rc.left;
            int tab_h = sb_spx(sb, SIDEBAR_TAB_H_LOGICAL);
            int filter_h = sb_spx(sb, FILTER_BAR_H_LOGICAL);
            ThemePalette pal = niro_get_palette(sb->theme);

            RECT top_rc = { 0, 0, w, tab_h };
            HBRUSH br = CreateSolidBrush(pal.surface_bg); FillRect(hdc, &top_rc, br); DeleteObject(br);
            int t0 = w / 3, t1 = (w * 2) / 3;
            RECT tr[3] = { { 0, 0, t0, tab_h }, { t0, 0, t1, tab_h }, { t1, 0, w - 1, tab_h } };
            const wchar_t *labels[3] = { i18n_tr(STR_SB_BOOKMARKS), i18n_tr(STR_SB_THUMBNAILS), i18n_tr(STR_SB_RESULTS) };
            HBRUSH act_br = CreateSolidBrush(pal.sidebar_bg); FillRect(hdc, &tr[sb->active_tab], act_br); DeleteObject(act_br);
            RECT acc = { tr[sb->active_tab].left, tab_h - sb_spx(sb, 2), tr[sb->active_tab].right, tab_h };
            HBRUSH abr = CreateSolidBrush(pal.btn_active_border); FillRect(hdc, &acc, abr); DeleteObject(abr);

            HPEN pen = CreatePen(PS_SOLID, 1, pal.border_line);
            HPEN oldp = (HPEN)SelectObject(hdc, pen);
            MoveToEx(hdc, 0, tab_h - 1, NULL); LineTo(hdc, w, tab_h - 1);
            MoveToEx(hdc, w - 1, 0, NULL); LineTo(hdc, w - 1, rc.bottom);
            SelectObject(hdc, oldp); DeleteObject(pen);

            SetBkMode(hdc, TRANSPARENT);
            HFONT oldf = (HFONT)SelectObject(hdc, sb->font);
            for (int i = 0; i < 3; i++) {
                SelectObject(hdc, i == sb->active_tab ? sb->font_bold : sb->font);
                SetTextColor(hdc, i == sb->active_tab ? pal.btn_active_fg : pal.text_secondary);
                DrawTextW(hdc, labels[i], -1, &tr[i], DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
            }
            SelectObject(hdc, sb->font);

            if (sb->active_tab == 0) {
                if (sb->has_outline_items) {
                    RECT fbg = { 0, tab_h, w - 1, tab_h + filter_h };
                    HBRUSH sbg = CreateSolidBrush(pal.sidebar_bg); FillRect(hdc, &fbg, sbg); DeleteObject(sbg);
                    RECT fbox = { sb_spx(sb, 8), tab_h + sb_spx(sb, 6), w - sb_spx(sb, 9), tab_h + filter_h - sb_spx(sb, 6) };
                    ui_draw_input_box(hdc, fbox, pal, GetFocus() == sb->filter_edit, sb_spx(sb, 6));
                    if (!sb->has_filtered_items) {
                        RECT body_rc = { 0, tab_h + filter_h, w - 1, rc.bottom };
                        HBRUSH bbg = CreateSolidBrush(pal.sidebar_bg); FillRect(hdc, &body_rc, bbg); DeleteObject(bbg);
                        RECT msg_rc = { sb_spx(sb, 14), tab_h + filter_h + sb_spx(sb, 20), w - sb_spx(sb, 15), rc.bottom - sb_spx(sb, 14) };
                        SetTextColor(hdc, pal.text_secondary);
                        DrawTextW(hdc, i18n_tr(STR_SB_NO_FILTER_MATCH), -1, &msg_rc, DT_CENTER | DT_TOP | DT_WORDBREAK);
                    }
                } else if (sb->outline_loaded) {
                    RECT body_rc = { 0, tab_h, w - 1, rc.bottom };
                    HBRUSH bbg = CreateSolidBrush(pal.sidebar_bg); FillRect(hdc, &body_rc, bbg); DeleteObject(bbg);
                    RECT msg_rc = { sb_spx(sb, 16), tab_h + sb_spx(sb, 24), w - sb_spx(sb, 17), rc.bottom - sb_spx(sb, 16) };
                    SetTextColor(hdc, pal.text_secondary);
                    DrawTextW(hdc, i18n_tr(STR_SB_EMPTY_BOOKMARKS), -1, &msg_rc, DT_CENTER | DT_TOP | DT_WORDBREAK);
                }
            }
            SelectObject(hdc, oldf);
            EndPaint(hwnd, &ps);
            return 0;
        }

        case WM_LBUTTONDOWN: {
            int mx = (short)LOWORD(lParam), my = (short)HIWORD(lParam);
            RECT rc; GetClientRect(hwnd, &rc);
            int w = rc.right - rc.left, tab_h = sb_spx(sb, SIDEBAR_TAB_H_LOGICAL);
            if (my < tab_h && w > 0) switch_sidebar_tab(sb, (mx < w / 3) ? 0 : ((mx < (w * 2) / 3) ? 1 : 2));
            return 0;
        }

        case WM_CTLCOLOREDIT: {
            ThemePalette pal = niro_get_palette(sb->theme);
            SetTextColor((HDC)wParam, pal.text_primary);
            SetBkColor((HDC)wParam, pal.input_bg);
            return (LRESULT)sb->edit_bg;
        }

        case WM_COMMAND:
            if (LOWORD(wParam) == IDC_SB_FILTER) {
                int code = HIWORD(wParam);
                if (code == EN_CHANGE) { KillTimer(hwnd, IDT_SB_FILTER); SetTimer(hwnd, IDT_SB_FILTER, 140, NULL); return 0; }
                if (code == EN_SETFOCUS || code == EN_KILLFOCUS) { InvalidateRect(hwnd, NULL, FALSE); return 0; }
            }
            break;

        case WM_TIMER:
            if (wParam == IDT_SB_FILTER) { KillTimer(hwnd, IDT_SB_FILTER); rebuild_outline_tree(sb); return 0; }
            break;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

SidebarState *sidebar_create(HWND parent, HFONT font) {
    static bool registered = false;
    if (!registered) {
        WNDCLASSEXW wc; memset(&wc, 0, sizeof(wc));
        wc.cbSize = sizeof(wc);
        wc.hInstance = GetModuleHandleW(NULL);
        wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
        wc.lpfnWndProc = SidebarHostProc;  wc.lpszClassName = L"NiroSidebarHost";    RegisterClassExW(&wc);
        wc.lpfnWndProc = OutlineWndProc;   wc.lpszClassName = L"NiroSidebarOutline"; RegisterClassExW(&wc);
        wc.lpfnWndProc = ThumbsWndProc;    wc.lpszClassName = L"NiroSidebarThumbs";  RegisterClassExW(&wc);
        wc.lpfnWndProc = ResultsWndProc;   wc.lpszClassName = L"NiroSidebarResults"; RegisterClassExW(&wc);
        registered = true;
    }

    SidebarState *sb = (SidebarState *)calloc(1, sizeof(SidebarState));
    if (!sb) return NULL;
    sb->parent = parent; sb->font = font; sb->dpi_scale = 1.0; sb->width_px = 248;
    sb->active_tab = 0; sb->active_match = -1; sb->selected_row = -1; sb->hover_row = -1;
    for (int i = 0; i < MAX_THUMB_CACHE; i++) sb->cache[i].page_index = -1;

    LOGFONTW lf; memset(&lf, 0, sizeof(lf));
    if (font && GetObjectW(font, sizeof(lf), &lf) > 0) {
        lf.lfWeight = FW_SEMIBOLD;
        sb->font_bold = CreateFontIndirectW(&lf);
    }
    if (!sb->font_bold) sb->font_bold = font;

    g_sb_host_ctx = sb;
    sb->host = CreateWindowExW(0, L"NiroSidebarHost", L"", WS_CHILD | WS_CLIPCHILDREN, 0, 0, 10, 10, parent, NULL, GetModuleHandleW(NULL), NULL);
    SetWindowLongPtrW(sb->host, GWLP_USERDATA, (LONG_PTR)sb);

    sb->filter_edit = CreateWindowExW(0, L"EDIT", L"", WS_CHILD | ES_AUTOHSCROLL, 0, 0, 10, 10, sb->host, (HMENU)IDC_SB_FILTER, NULL, NULL);
    SendMessageW(sb->filter_edit, WM_SETFONT, (WPARAM)font, TRUE);
    SendMessageW(sb->filter_edit, EM_SETCUEBANNER, FALSE, (LPARAM)i18n_tr(STR_SB_FILTER_PLACEHOLDER));

    sb->tree = CreateWindowExW(0, L"NiroSidebarOutline", L"", WS_CHILD | WS_VSCROLL, 0, 0, 10, 10, sb->host, NULL, GetModuleHandleW(NULL), NULL);
    SetWindowLongPtrW(sb->tree, GWLP_USERDATA, (LONG_PTR)sb);

    sb->thumbs = CreateWindowExW(0, L"NiroSidebarThumbs", L"", WS_CHILD | WS_VSCROLL, 0, 0, 10, 10, sb->host, NULL, GetModuleHandleW(NULL), NULL);
    SetWindowLongPtrW(sb->thumbs, GWLP_USERDATA, (LONG_PTR)sb);

    sb->results = CreateWindowExW(0, L"NiroSidebarResults", L"", WS_CHILD | WS_VSCROLL, 0, 0, 10, 10, sb->host, NULL, GetModuleHandleW(NULL), NULL);
    SetWindowLongPtrW(sb->results, GWLP_USERDATA, (LONG_PTR)sb);

    g_sb_host_ctx = NULL;
    sidebar_apply_theme(sb, THEME_LIGHT);
    return sb;
}

void sidebar_destroy(SidebarState *sb) {
    if (!sb) return;
    clear_thumb_cache(sb);
    free(sb->rows);
    exp_free(&sb->expanded);
    if (sb->outline_root) { pdf_engine_free_outline(sb->outline_root); sb->outline_root = NULL; }
    if (sb->host) DestroyWindow(sb->host);
    if (sb->edit_bg) DeleteObject(sb->edit_bg);
    if (sb->font_bold && sb->font_bold != sb->font) DeleteObject(sb->font_bold);
    free(sb);
}

void sidebar_set_visible(SidebarState *sb, bool visible, PdfEngineState *eng, int32_t page_count, int32_t current_page) {
    if (!sb) return;
    sb->visible = visible; sb->page_count = page_count; sb->current_page = current_page;
    ShowWindow(sb->host, visible ? SW_SHOW : SW_HIDE);
    if (visible) {
        if (eng && pdf_engine_is_open(eng)) ensure_outline_loaded(sb, eng);
        update_tab0_visibility(sb);
        ShowWindow(sb->thumbs, sb->active_tab == 1 ? SW_SHOW : SW_HIDE);
        ShowWindow(sb->results, sb->active_tab == 2 ? SW_SHOW : SW_HIDE);
        if (sb->active_tab == 0) { update_outline_scrollbar(sb); InvalidateRect(sb->tree, NULL, FALSE); }
        else if (sb->active_tab == 1) { update_thumb_scrollbar(sb); InvalidateRect(sb->thumbs, NULL, FALSE); }
        else if (sb->active_tab == 2) { update_results_scrollbar(sb); InvalidateRect(sb->results, NULL, FALSE); }
    } else {
        clear_thumb_cache(sb);
    }
}

bool sidebar_is_visible(const SidebarState *sb) { return sb && sb->visible; }
int sidebar_width(const SidebarState *sb) { return sb ? sb->width_px : 0; }
void sidebar_set_width(SidebarState *sb, int width_px) {
    if (!sb) return;
    int min_w = sb_spx(sb, 190), max_w = sb_spx(sb, 460);
    if (width_px < min_w) width_px = min_w;
    if (width_px > max_w) width_px = max_w;
    sb->width_px = width_px;
}

void sidebar_layout(SidebarState *sb, int x, int y, int w, int h, double dpi_scale) {
    if (!sb) return;
    sb->dpi_scale = dpi_scale;
    MoveWindow(sb->host, x, y, w, h, TRUE);
    int tab_h = sb_spx(sb, SIDEBAR_TAB_H_LOGICAL), filter_h = sb_spx(sb, FILTER_BAR_H_LOGICAL);
    int cw = w > 1 ? w - 1 : 1, ch = h > tab_h ? h - tab_h : 1;
    int ftop = tab_h + sb_spx(sb, 9), fh = filter_h - sb_spx(sb, 18);
    if (fh < 14) fh = 14;
    MoveWindow(sb->filter_edit, sb_spx(sb, 13), ftop, cw > sb_spx(sb, 26) ? cw - sb_spx(sb, 26) : 10, fh, TRUE);
    MoveWindow(sb->tree, 0, tab_h + filter_h, cw, ch > filter_h ? ch - filter_h : 1, TRUE);
    MoveWindow(sb->thumbs, 0, tab_h, cw, ch, TRUE);
    MoveWindow(sb->results, 0, tab_h, cw, ch, TRUE);
    if (sb->active_tab == 0) update_outline_scrollbar(sb);
    if (sb->active_tab == 1) update_thumb_scrollbar(sb);
    if (sb->active_tab == 2) update_results_scrollbar(sb);
    InvalidateRect(sb->host, NULL, FALSE);
}

void sidebar_apply_theme(SidebarState *sb, ReadingTheme theme) {
    if (!sb) return;
    sb->theme = theme;
    ThemePalette pal = niro_get_palette(theme);
    if (sb->edit_bg) DeleteObject(sb->edit_bg);
    sb->edit_bg = CreateSolidBrush(pal.input_bg);
    ui_apply_dark_scrollbars(sb->tree, theme);
    ui_apply_dark_scrollbars(sb->thumbs, theme);
    ui_apply_dark_scrollbars(sb->results, theme);
    clear_thumb_cache(sb);
    InvalidateRect(sb->host, NULL, TRUE);
    InvalidateRect(sb->filter_edit, NULL, TRUE);
    InvalidateRect(sb->tree, NULL, FALSE);
    InvalidateRect(sb->thumbs, NULL, FALSE);
    InvalidateRect(sb->results, NULL, FALSE);
}

void sidebar_refresh_lang(SidebarState *sb) {
    if (!sb) return;
    SendMessageW(sb->filter_edit, EM_SETCUEBANNER, FALSE, (LPARAM)i18n_tr(STR_SB_FILTER_PLACEHOLDER));
    InvalidateRect(sb->host, NULL, FALSE);
    InvalidateRect(sb->results, NULL, FALSE);
}

void sidebar_set_document(SidebarState *sb, PdfEngineState *eng, int32_t page_count, int32_t current_page) {
    if (!sb) return;
    clear_thumb_cache(sb);
    if (sb->outline_root) { pdf_engine_free_outline(sb->outline_root); sb->outline_root = NULL; }
    sb->outline_loaded = false; sb->has_outline_items = false; sb->has_filtered_items = false; sb->filter_has_text = false;
    sb->row_count = 0; sb->outline_scroll_y = 0; sb->selected_row = -1; sb->hover_row = -1;
    exp_clear(&sb->expanded);
    sb->page_count = page_count; sb->current_page = current_page;
    sb->thumb_scroll_y = 0; sb->results_scroll_y = 0; sb->active_match = -1;
    KillTimer(sb->host, IDT_SB_FILTER);
    SetWindowTextW(sb->filter_edit, L"");
    if (sb->visible && eng && pdf_engine_is_open(eng)) ensure_outline_loaded(sb, eng);
    update_tab0_visibility(sb);
    update_outline_scrollbar(sb); update_thumb_scrollbar(sb); update_results_scrollbar(sb);
    InvalidateRect(sb->tree, NULL, FALSE); InvalidateRect(sb->thumbs, NULL, FALSE); InvalidateRect(sb->results, NULL, FALSE);
}

void sidebar_clear_document(SidebarState *sb) {
    sidebar_set_document(sb, NULL, 0, 0);
}

void sidebar_sync_page(SidebarState *sb, int32_t current_page) {
    if (!sb || sb->current_page == current_page) return;
    sb->current_page = current_page;
    if (sb->visible && sb->active_tab == 1) {
        RECT rc; GetClientRect(sb->thumbs, &rc); int vh = rc.bottom - rc.top;
        int item_h = sb_spx(sb, THUMB_ITEM_H_LOGICAL), top = current_page * item_h;
        if (top < sb->thumb_scroll_y || top + item_h > sb->thumb_scroll_y + vh) {
            sb->thumb_scroll_y = top - vh / 3;
            update_thumb_scrollbar(sb);
        }
        InvalidateRect(sb->thumbs, NULL, FALSE);
    }
}

void sidebar_on_thumb_timer(SidebarState *sb, PdfEngineState *eng, ReadingTheme theme) {
    if (!sb || !sb->visible || sb->active_tab != 1 || !eng || !pdf_engine_is_open(eng) || sb->page_count <= 0) return;
    RECT rc; GetClientRect(sb->thumbs, &rc); int vh = rc.bottom - rc.top;
    if (vh <= 0) return;
    int item_h = sb_spx(sb, THUMB_ITEM_H_LOGICAL);
    int first = sb->thumb_scroll_y / item_h, last = (sb->thumb_scroll_y + vh) / item_h;
    if (first < 0) first = 0; if (last >= sb->page_count) last = sb->page_count - 1;
    int max_w = sb_spx(sb, THUMB_MAX_W_LOGICAL), max_h = sb_spx(sb, THUMB_MAX_H_LOGICAL);
    for (int32_t i = first; i <= last; i++) {
        if (!find_thumb(sb, i)) {
            int tw = 0, th = 0;
            HBITMAP bmp = pdf_engine_render_thumbnail(eng, i, max_w, max_h, theme, &tw, &th);
            if (bmp) { store_thumb(sb, i, bmp, tw, th); InvalidateRect(sb->thumbs, NULL, FALSE); }
            else { store_thumb(sb, i, NULL, 0, 0); } /* avoid infinite retry loop on failed page */
            break;
        }
    }
}

void sidebar_invalidate_thumbs(SidebarState *sb) {
    if (!sb) return;
    clear_thumb_cache(sb);
    InvalidateRect(sb->thumbs, NULL, FALSE);
}

void sidebar_set_search_client(SidebarState *sb, SearchClient *sc) {
    if (!sb) return;
    sb->search = sc;
    update_results_scrollbar(sb);
}

void sidebar_refresh_results(SidebarState *sb, int32_t active_match) {
    if (!sb) return;
    sb->active_match = active_match;
    update_results_scrollbar(sb);
    if (sb->visible && sb->active_tab == 2) {
        if (active_match >= 0) {
            RECT rc; GetClientRect(sb->results, &rc); int vh = rc.bottom - rc.top;
            int item_h = sb_spx(sb, RESULT_ITEM_H_LOGICAL), top = active_match * item_h;
            if (top < sb->results_scroll_y || top + item_h > sb->results_scroll_y + vh) {
                sb->results_scroll_y = top - vh / 3;
                update_results_scrollbar(sb);
            }
        }
        InvalidateRect(sb->results, NULL, FALSE);
    }
}

void sidebar_open_results_tab(SidebarState *sb, PdfEngineState *eng, int32_t page_count, int32_t current_page) {
    if (!sb) return;
    if (!sb->visible) sidebar_set_visible(sb, true, eng, page_count, current_page);
    switch_sidebar_tab(sb, 2);
    update_results_scrollbar(sb);
    InvalidateRect(sb->results, NULL, FALSE);
}

HWND sidebar_get_filter_edit(const SidebarState *sb) { return sb ? sb->filter_edit : NULL; }
bool sidebar_handle_notify(SidebarState *sb, NMHDR *nm) { (void)sb; (void)nm; return false; }
