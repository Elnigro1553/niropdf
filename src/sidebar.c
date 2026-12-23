#include "sidebar.h"
#include "ui_chrome.h"
#include "i18n.h"
#include <commctrl.h>

#define MAX_THUMB_CACHE 16
#define THUMB_ITEM_H_LOGICAL 184
#define THUMB_MAX_W_LOGICAL  124
#define THUMB_MAX_H_LOGICAL  152
#define SIDEBAR_TAB_H_LOGICAL 30

typedef struct ThumbCacheEntry {
    int32_t page_index;
    HBITMAP hbmp;
    int w;
    int h;
    uint32_t last_use;
} ThumbCacheEntry;

struct SidebarState {
    HWND parent;
    HWND host;
    HWND tree;
    HWND thumbs;
    HFONT font;
    ReadingTheme theme;
    double dpi_scale;

    bool visible;
    int width_px;
    int active_tab; /* 0 = Índice, 1 = Miniaturas */
    bool outline_loaded;
    bool has_outline_items;
    int32_t page_count;
    int32_t current_page;
    int thumb_scroll_y;
    uint32_t tick;

    ThumbCacheEntry cache[MAX_THUMB_CACHE];
};

static SidebarState *g_sb_host_ctx = NULL;

static void clear_thumb_cache(SidebarState *sb) {
    for (int i = 0; i < MAX_THUMB_CACHE; i++) {
        if (sb->cache[i].hbmp) {
            DeleteObject(sb->cache[i].hbmp);
            sb->cache[i].hbmp = NULL;
        }
        sb->cache[i].page_index = -1;
        sb->cache[i].w = 0;
        sb->cache[i].h = 0;
        sb->cache[i].last_use = 0;
    }
}

static ThumbCacheEntry *find_thumb(SidebarState *sb, int32_t page_index) {
    for (int i = 0; i < MAX_THUMB_CACHE; i++) {
        if (sb->cache[i].hbmp && sb->cache[i].page_index == page_index) {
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
        if (!sb->cache[i].hbmp) { victim = i; break; }
        if (sb->cache[i].last_use < oldest) { oldest = sb->cache[i].last_use; victim = i; }
    }
    if (sb->cache[victim].hbmp) DeleteObject(sb->cache[victim].hbmp);
    sb->cache[victim].page_index = page_index;
    sb->cache[victim].hbmp = hbmp;
    sb->cache[victim].w = w;
    sb->cache[victim].h = h;
    sb->cache[victim].last_use = ++sb->tick;
}

static void populate_tree_recursive(HWND tree, HTREEITEM parent, const PdfOutlineNode *node) {
    for (const PdfOutlineNode *cur = node; cur; cur = cur->next_sibling) {
        TVINSERTSTRUCTW tvi;
        memset(&tvi, 0, sizeof(tvi));
        tvi.hParent = parent;
        tvi.hInsertAfter = TVI_LAST;
        tvi.item.mask = TVIF_TEXT | TVIF_PARAM;
        tvi.item.pszText = cur->title ? cur->title : L"(Sin título)";
        tvi.item.lParam = (LPARAM)cur->page_index;
        HTREEITEM h = TreeView_InsertItem(tree, &tvi);
        if (cur->first_child && h) {
            populate_tree_recursive(tree, h, cur->first_child);
        }
    }
}

static void ensure_outline_loaded(SidebarState *sb, PdfEngineState *eng) {
    if (sb->outline_loaded || !eng || !pdf_engine_is_open(eng))
        return;
    sb->outline_loaded = true;
    SendMessageW(sb->tree, WM_SETREDRAW, FALSE, 0);
    TreeView_DeleteAllItems(sb->tree);
    PdfOutlineNode *root = pdf_engine_load_outline(eng);
    sb->has_outline_items = (root != NULL);
    if (root) {
        populate_tree_recursive(sb->tree, TVI_ROOT, root);
        pdf_engine_free_outline(root);
    }
    SendMessageW(sb->tree, WM_SETREDRAW, TRUE, 0);
    ShowWindow(sb->tree, (sb->active_tab == 0 && sb->has_outline_items) ? SW_SHOW : SW_HIDE);
    InvalidateRect(sb->tree, NULL, TRUE);
    InvalidateRect(sb->host, NULL, FALSE);
}

static void update_thumb_scrollbar(SidebarState *sb) {
    RECT rc;
    GetClientRect(sb->thumbs, &rc);
    int vh = rc.bottom - rc.top;
    int item_h = (int)lround((double)THUMB_ITEM_H_LOGICAL * sb->dpi_scale);
    if (item_h < 40) item_h = 40;
    double total_h = (double)sb->page_count * (double)item_h;
    int max_y = total_h > (double)vh ? (int)ceil(total_h - (double)vh) : 0;
    if (sb->thumb_scroll_y < 0) sb->thumb_scroll_y = 0;
    if (sb->thumb_scroll_y > max_y) sb->thumb_scroll_y = max_y;

    const double MAX_SI = 100000000.0;
    SCROLLINFO si;
    memset(&si, 0, sizeof(si));
    si.cbSize = sizeof(si);
    si.fMask = SIF_RANGE | SIF_PAGE | SIF_POS;
    if (total_h > MAX_SI && total_h > 0.0) {
        double r = MAX_SI / total_h;
        si.nMin = 0;
        si.nMax = (int)MAX_SI;
        si.nPage = (UINT)((double)vh * r);
        si.nPos = (int)((double)sb->thumb_scroll_y * r);
    } else {
        si.nMin = 0;
        si.nMax = (int)ceil(total_h);
        si.nPage = (UINT)(vh > 0 ? vh : 1);
        si.nPos = sb->thumb_scroll_y;
    }
    SetScrollInfo(sb->thumbs, SB_VERT, &si, TRUE);
}

static LRESULT CALLBACK ThumbsWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    SidebarState *sb = (SidebarState *)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    if (!sb) return DefWindowProcW(hwnd, msg, wParam, lParam);

    switch (msg) {
        case WM_ERASEBKGND:
            return 1;

        case WM_PAINT: {
            PAINTSTRUCT ps;
            HDC hdc = BeginPaint(hwnd, &ps);
            RECT rc;
            GetClientRect(hwnd, &rc);
            int vw = rc.right - rc.left;
            int vh = rc.bottom - rc.top;
            ThemePalette pal = niro_get_palette(sb->theme);

            HBRUSH bg = CreateSolidBrush(pal.sidebar_bg);
            FillRect(hdc, &rc, bg);
            DeleteObject(bg);

            if (sb->page_count > 0 && vh > 0) {
                int item_h = (int)lround((double)THUMB_ITEM_H_LOGICAL * sb->dpi_scale);
                int first = sb->thumb_scroll_y / item_h;
                int last = (sb->thumb_scroll_y + vh) / item_h;
                if (first < 0) first = 0;
                if (last >= sb->page_count) last = sb->page_count - 1;

                HDC mem_dc = CreateCompatibleDC(hdc);
                HFONT old_font = (HFONT)SelectObject(hdc, sb->font);
                SetBkMode(hdc, TRANSPARENT);

                int box_w = (int)lround((double)(THUMB_MAX_W_LOGICAL + 8) * sb->dpi_scale);
                int box_h = (int)lround((double)(THUMB_MAX_H_LOGICAL + 8) * sb->dpi_scale);

                for (int32_t i = first; i <= last; i++) {
                    int iy = i * item_h - sb->thumb_scroll_y;
                    int bx = (vw - box_w) / 2;
                    int by = iy + (int)lround(6.0 * sb->dpi_scale);

                    if (i == sb->current_page) {
                        RECT sel_rc = { 4, iy + 2, vw - 4, iy + item_h - 2 };
                        HBRUSH sbr = CreateSolidBrush(pal.btn_active_bg);
                        FillRect(hdc, &sel_rc, sbr);
                        DeleteObject(sbr);
                    }

                    RECT box_rc = { bx, by, bx + box_w, by + box_h };
                    HBRUSH wbr = CreateSolidBrush(sb->theme == THEME_DARK ? RGB(0x27, 0x2B, 0x33) : RGB(0xFF, 0xFF, 0xFF));
                    FillRect(hdc, &box_rc, wbr);
                    DeleteObject(wbr);

                    HPEN pen = CreatePen(PS_SOLID, i == sb->current_page ? 2 : 1,
                                         i == sb->current_page ? pal.btn_active_border : pal.page_border);
                    HPEN oldp = (HPEN)SelectObject(hdc, pen);
                    SelectObject(hdc, GetStockObject(NULL_BRUSH));
                    Rectangle(hdc, box_rc.left, box_rc.top, box_rc.right, box_rc.bottom);
                    SelectObject(hdc, oldp);
                    DeleteObject(pen);

                    ThumbCacheEntry *ce = find_thumb(sb, i);
                    if (ce && ce->hbmp && mem_dc) {
                        HGDIOBJ oldb = SelectObject(mem_dc, ce->hbmp);
                        int dx = bx + (box_w - ce->w) / 2;
                        int dy = by + (box_h - ce->h) / 2;
                        BitBlt(hdc, dx, dy, ce->w, ce->h, mem_dc, 0, 0, SRCCOPY);
                        SelectObject(mem_dc, oldb);
                    }

                    wchar_t num[16];
                    swprintf(num, 16, L"%d", i + 1);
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
            int item_h = (int)lround((double)THUMB_ITEM_H_LOGICAL * sb->dpi_scale);
            RECT rc; GetClientRect(hwnd, &rc);
            int vh = rc.bottom - rc.top;
            double total_h = (double)sb->page_count * (double)item_h;
            const double MAX_SI = 100000000.0;

            SCROLLINFO si;
            memset(&si, 0, sizeof(si));
            si.cbSize = sizeof(si);
            si.fMask = SIF_ALL;
            GetScrollInfo(hwnd, SB_VERT, &si);

            switch (LOWORD(wParam)) {
                case SB_LINEUP:    sb->thumb_scroll_y -= 48; break;
                case SB_LINEDOWN:  sb->thumb_scroll_y += 48; break;
                case SB_PAGEUP:    sb->thumb_scroll_y -= vh; break;
                case SB_PAGEDOWN:  sb->thumb_scroll_y += vh; break;
                case SB_THUMBTRACK:
                case SB_THUMBPOSITION:
                    sb->thumb_scroll_y = (total_h > MAX_SI)
                        ? (int)((double)si.nTrackPos * (total_h / MAX_SI))
                        : si.nTrackPos;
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
            int item_h = (int)lround((double)THUMB_ITEM_H_LOGICAL * sb->dpi_scale);
            int32_t clicked = (sb->thumb_scroll_y + my) / item_h;
            if (clicked >= 0 && clicked < sb->page_count) {
                PostMessageW(sb->parent, WM_APP_SIDEBAR_GOTO, (WPARAM)clicked, 0);
            }
            return 0;
        }

        case WM_SIZE:
            update_thumb_scrollbar(sb);
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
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
            int tab_h = (int)lround((double)SIDEBAR_TAB_H_LOGICAL * sb->dpi_scale);
            ThemePalette pal = niro_get_palette(sb->theme);

            RECT top_rc = { 0, 0, w, tab_h };
            HBRUSH br = CreateSolidBrush(pal.surface_bg);
            FillRect(hdc, &top_rc, br);
            DeleteObject(br);

            int half = w / 2;
            RECT r0 = { 0, 0, half, tab_h };
            RECT r1 = { half, 0, w, tab_h };

            HBRUSH act_br = CreateSolidBrush(pal.sidebar_bg);
            FillRect(hdc, sb->active_tab == 0 ? &r0 : &r1, act_br);
            DeleteObject(act_br);

            HPEN pen = CreatePen(PS_SOLID, 1, pal.border_line);
            HPEN oldp = (HPEN)SelectObject(hdc, pen);
            MoveToEx(hdc, 0, tab_h - 1, NULL); LineTo(hdc, w, tab_h - 1);
            MoveToEx(hdc, w - 1, 0, NULL); LineTo(hdc, w - 1, rc.bottom);
            SelectObject(hdc, oldp);
            DeleteObject(pen);

            SetBkMode(hdc, TRANSPARENT);
            HFONT oldf = (HFONT)SelectObject(hdc, sb->font);
            SetTextColor(hdc, sb->active_tab == 0 ? pal.btn_active_fg : pal.text_secondary);
            DrawTextW(hdc, i18n_tr(STR_SB_BOOKMARKS), -1, &r0, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
            SetTextColor(hdc, sb->active_tab == 1 ? pal.btn_active_fg : pal.text_secondary);
            DrawTextW(hdc, i18n_tr(STR_SB_THUMBNAILS), -1, &r1, DT_CENTER | DT_VCENTER | DT_SINGLELINE);

            /* Empty bookmarks state message */
            if (sb->active_tab == 0 && sb->outline_loaded && !sb->has_outline_items) {
                RECT body_rc = { 0, tab_h, w - 1, rc.bottom };
                HBRUSH bbg = CreateSolidBrush(pal.sidebar_bg);
                FillRect(hdc, &body_rc, bbg);
                DeleteObject(bbg);
                RECT msg_rc = { 16, tab_h + 24, w - 17, rc.bottom - 16 };
                SetTextColor(hdc, pal.text_secondary);
                DrawTextW(hdc, i18n_tr(STR_SB_EMPTY_BOOKMARKS), -1, &msg_rc, DT_CENTER | DT_TOP | DT_WORDBREAK);
            }
            SelectObject(hdc, oldf);

            EndPaint(hwnd, &ps);
            return 0;
        }

        case WM_LBUTTONDOWN: {
            int mx = (short)LOWORD(lParam);
            int my = (short)HIWORD(lParam);
            RECT rc; GetClientRect(hwnd, &rc);
            int tab_h = (int)lround((double)SIDEBAR_TAB_H_LOGICAL * sb->dpi_scale);
            if (my < tab_h) {
                int new_tab = (mx < (rc.right - rc.left) / 2) ? 0 : 1;
                if (new_tab != sb->active_tab) {
                    sb->active_tab = new_tab;
                    if (new_tab == 0) {
                        clear_thumb_cache(sb); /* Free thumbnail HBITMAPs immediately */
                        ShowWindow(sb->thumbs, SW_HIDE);
                        ShowWindow(sb->tree, sb->has_outline_items ? SW_SHOW : SW_HIDE);
                    } else {
                        ShowWindow(sb->tree, SW_HIDE);
                        ShowWindow(sb->thumbs, SW_SHOW);
                        update_thumb_scrollbar(sb);
                        InvalidateRect(sb->thumbs, NULL, FALSE);
                    }
                    InvalidateRect(hwnd, NULL, FALSE);
                }
            }
            return 0;
        }

        case WM_NOTIFY:
            if (sidebar_handle_notify(sb, (NMHDR *)lParam))
                return 0;
            break;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

SidebarState *sidebar_create(HWND parent, HFONT font) {
    static bool registered = false;
    if (!registered) {
        INITCOMMONCONTROLSEX icc = { sizeof(icc), ICC_TREEVIEW_CLASSES };
        InitCommonControlsEx(&icc);

        WNDCLASSEXW wc;
        memset(&wc, 0, sizeof(wc));
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = SidebarHostProc;
        wc.hInstance = GetModuleHandleW(NULL);
        wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
        wc.lpszClassName = L"NiroSidebarHost";
        RegisterClassExW(&wc);

        wc.lpfnWndProc = ThumbsWndProc;
        wc.lpszClassName = L"NiroSidebarThumbs";
        RegisterClassExW(&wc);
        registered = true;
    }

    SidebarState *sb = (SidebarState *)calloc(1, sizeof(SidebarState));
    if (!sb) return NULL;
    sb->parent = parent;
    sb->font = font;
    sb->dpi_scale = 1.0;
    sb->width_px = 230;
    sb->active_tab = 0;
    for (int i = 0; i < MAX_THUMB_CACHE; i++) sb->cache[i].page_index = -1;

    g_sb_host_ctx = sb;
    sb->host = CreateWindowExW(0, L"NiroSidebarHost", L"", WS_CHILD | WS_CLIPCHILDREN, 0, 0, 10, 10, parent, NULL, GetModuleHandleW(NULL), NULL);
    SetWindowLongPtrW(sb->host, GWLP_USERDATA, (LONG_PTR)sb);

    sb->tree = CreateWindowExW(
        0, WC_TREEVIEWW, L"",
        WS_CHILD | WS_VISIBLE | TVS_HASBUTTONS | TVS_HASLINES | TVS_LINESATROOT | TVS_SHOWSELALWAYS,
        0, 0, 10, 10, sb->host, NULL, GetModuleHandleW(NULL), NULL);
    SendMessageW(sb->tree, WM_SETFONT, (WPARAM)font, TRUE);

    sb->thumbs = CreateWindowExW(
        0, L"NiroSidebarThumbs", L"",
        WS_CHILD | WS_VSCROLL,
        0, 0, 10, 10, sb->host, NULL, GetModuleHandleW(NULL), NULL);
    SetWindowLongPtrW(sb->thumbs, GWLP_USERDATA, (LONG_PTR)sb);

    g_sb_host_ctx = NULL;
    sidebar_apply_theme(sb, THEME_LIGHT);
    return sb;
}

void sidebar_destroy(SidebarState *sb) {
    if (!sb) return;
    clear_thumb_cache(sb);
    if (sb->host) DestroyWindow(sb->host);
    free(sb);
}

void sidebar_set_visible(SidebarState *sb, bool visible, PdfEngineState *eng, int32_t page_count, int32_t current_page) {
    if (!sb) return;
    sb->visible = visible;
    sb->page_count = page_count;
    sb->current_page = current_page;
    ShowWindow(sb->host, visible ? SW_SHOW : SW_HIDE);
    if (visible) {
        if (eng && pdf_engine_is_open(eng)) {
            ensure_outline_loaded(sb, eng);
        }
        ShowWindow(sb->tree, (sb->active_tab == 0 && sb->has_outline_items) ? SW_SHOW : SW_HIDE);
        ShowWindow(sb->thumbs, sb->active_tab == 1 ? SW_SHOW : SW_HIDE);
        if (sb->active_tab == 1) {
            update_thumb_scrollbar(sb);
            InvalidateRect(sb->thumbs, NULL, FALSE);
        }
    } else {
        clear_thumb_cache(sb);
    }
}

bool sidebar_is_visible(const SidebarState *sb) { return sb && sb->visible; }
int sidebar_width(const SidebarState *sb) { return sb ? sb->width_px : 0; }
void sidebar_set_width(SidebarState *sb, int width_px) {
    if (!sb) return;
    int min_w = (int)lround(170.0 * sb->dpi_scale);
    int max_w = (int)lround(440.0 * sb->dpi_scale);
    if (width_px < min_w) width_px = min_w;
    if (width_px > max_w) width_px = max_w;
    sb->width_px = width_px;
}

void sidebar_layout(SidebarState *sb, int x, int y, int w, int h, double dpi_scale) {
    if (!sb) return;
    sb->dpi_scale = dpi_scale;
    MoveWindow(sb->host, x, y, w, h, TRUE);
    int tab_h = (int)lround((double)SIDEBAR_TAB_H_LOGICAL * dpi_scale);
    int cw = w > 1 ? w - 1 : 1;
    int ch = h > tab_h ? h - tab_h : 1;
    MoveWindow(sb->tree, 0, tab_h, cw, ch, TRUE);
    MoveWindow(sb->thumbs, 0, tab_h, cw, ch, TRUE);
    if (sb->active_tab == 1) update_thumb_scrollbar(sb);
    InvalidateRect(sb->host, NULL, FALSE);
}

void sidebar_apply_theme(SidebarState *sb, ReadingTheme theme) {
    if (!sb) return;
    sb->theme = theme;
    ThemePalette pal = niro_get_palette(theme);
    TreeView_SetBkColor(sb->tree, pal.sidebar_bg);
    TreeView_SetTextColor(sb->tree, pal.text_primary);
    TreeView_SetLineColor(sb->tree, pal.border_line);
    ui_apply_dark_scrollbars(sb->tree, theme);
    ui_apply_dark_scrollbars(sb->thumbs, theme);
    clear_thumb_cache(sb);
    InvalidateRect(sb->host, NULL, TRUE);
    InvalidateRect(sb->tree, NULL, TRUE);
    InvalidateRect(sb->thumbs, NULL, TRUE);
}

void sidebar_set_document(SidebarState *sb, PdfEngineState *eng, int32_t page_count, int32_t current_page) {
    if (!sb) return;
    clear_thumb_cache(sb);
    sb->outline_loaded = false;
    sb->has_outline_items = false;
    sb->page_count = page_count;
    sb->current_page = current_page;
    sb->thumb_scroll_y = 0;
    TreeView_DeleteAllItems(sb->tree);
    if (sb->visible && eng && pdf_engine_is_open(eng)) {
        ensure_outline_loaded(sb, eng);
    }
    update_thumb_scrollbar(sb);
    InvalidateRect(sb->thumbs, NULL, FALSE);
}

void sidebar_clear_document(SidebarState *sb) {
    if (!sb) return;
    clear_thumb_cache(sb);
    sb->outline_loaded = false;
    sb->has_outline_items = false;
    sb->page_count = 0;
    sb->current_page = 0;
    sb->thumb_scroll_y = 0;
    TreeView_DeleteAllItems(sb->tree);
    update_thumb_scrollbar(sb);
    InvalidateRect(sb->thumbs, NULL, FALSE);
}

void sidebar_sync_page(SidebarState *sb, int32_t current_page) {
    if (!sb || sb->current_page == current_page) return;
    sb->current_page = current_page;
    if (sb->visible && sb->active_tab == 1) {
        RECT rc; GetClientRect(sb->thumbs, &rc);
        int vh = rc.bottom - rc.top;
        int item_h = (int)lround((double)THUMB_ITEM_H_LOGICAL * sb->dpi_scale);
        int top = current_page * item_h;
        if (top < sb->thumb_scroll_y || top + item_h > sb->thumb_scroll_y + vh) {
            sb->thumb_scroll_y = top - vh / 3;
            update_thumb_scrollbar(sb);
        }
        InvalidateRect(sb->thumbs, NULL, FALSE);
    }
}

void sidebar_on_thumb_timer(SidebarState *sb, PdfEngineState *eng, ReadingTheme theme) {
    if (!sb || !sb->visible || sb->active_tab != 1 || !eng || !pdf_engine_is_open(eng) || sb->page_count <= 0)
        return;

    RECT rc; GetClientRect(sb->thumbs, &rc);
    int vh = rc.bottom - rc.top;
    if (vh <= 0) return;
    int item_h = (int)lround((double)THUMB_ITEM_H_LOGICAL * sb->dpi_scale);
    int first = sb->thumb_scroll_y / item_h;
    int last = (sb->thumb_scroll_y + vh) / item_h;
    if (first < 0) first = 0;
    if (last >= sb->page_count) last = sb->page_count - 1;

    int max_w = (int)lround((double)THUMB_MAX_W_LOGICAL * sb->dpi_scale);
    int max_h = (int)lround((double)THUMB_MAX_H_LOGICAL * sb->dpi_scale);

    /* Render 1 missing visible thumbnail per tick to keep UI completely responsive */
    for (int32_t i = first; i <= last; i++) {
        if (!find_thumb(sb, i)) {
            int tw = 0, th = 0;
            HBITMAP bmp = pdf_engine_render_thumbnail(eng, i, max_w, max_h, theme, &tw, &th);
            if (bmp) {
                store_thumb(sb, i, bmp, tw, th);
                InvalidateRect(sb->thumbs, NULL, FALSE);
            }
            break;
        }
    }
}

void sidebar_invalidate_thumbs(SidebarState *sb) {
    if (!sb) return;
    clear_thumb_cache(sb);
    InvalidateRect(sb->thumbs, NULL, FALSE);
}

bool sidebar_handle_notify(SidebarState *sb, NMHDR *nm) {
    if (!sb || !nm || nm->hwndFrom != sb->tree) return false;
    if (nm->code == TVN_SELCHANGEDW) {
        NMTREEVIEWW *tv = (NMTREEVIEWW *)nm;
        int32_t page = (int32_t)tv->itemNew.lParam;
        if (page >= 0 && page < sb->page_count) {
            PostMessageW(sb->parent, WM_APP_SIDEBAR_GOTO, (WPARAM)page, 0);
        }
        return true;
    }
    return false;
}
