#include "sidebar_internal.h"

SidebarState *g_sb_host_ctx = NULL;
int sb_spx(const SidebarState *sb, int logical) {
    return (int)lround((double)logical * sb->dpi_scale);
}


/* --- Sidebar Host Window --- */

static void switch_sidebar_tab(SidebarState *sb, int new_tab) {
    if (new_tab < 0 || new_tab > 3 || new_tab == sb->active_tab) return;
    sb->active_tab = new_tab;
    if (new_tab != 1) sb_clear_thumb_cache(sb);
    sb_update_tab0_visibility(sb);
    ShowWindow(sb->thumbs, new_tab == 1 ? SW_SHOW : SW_HIDE);
    ShowWindow(sb->results, new_tab == 2 ? SW_SHOW : SW_HIDE);
    ShowWindow(sb->notes_wnd, new_tab == 3 ? SW_SHOW : SW_HIDE);
    if (new_tab == 1) { sb_update_thumb_scrollbar(sb); InvalidateRect(sb->thumbs, NULL, FALSE); }
    else if (new_tab == 2) { sb_update_results_scrollbar(sb); InvalidateRect(sb->results, NULL, FALSE); }
    else if (new_tab == 3) { sb_update_notes_scrollbar(sb); InvalidateRect(sb->notes_wnd, NULL, FALSE); }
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
            int t0 = w / 4, t1 = w / 2, t2 = (w * 3) / 4;
            RECT tr[4] = { { 0, 0, t0, tab_h }, { t0, 0, t1, tab_h }, { t1, 0, t2, tab_h }, { t2, 0, w - 1, tab_h } };
            const wchar_t *labels[4] = { i18n_tr(STR_SB_BOOKMARKS), i18n_tr(STR_SB_THUMBNAILS), i18n_tr(STR_SB_RESULTS), i18n_tr(STR_SB_NOTES) };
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
            for (int i = 0; i < 4; i++) {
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
            if (my < tab_h && w > 0) switch_sidebar_tab(sb, (mx * 4) / w);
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
            if (wParam == IDT_SB_FILTER) { KillTimer(hwnd, IDT_SB_FILTER); sb_rebuild_outline_tree(sb); return 0; }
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
        wc.lpfnWndProc = sb_OutlineWndProc;   wc.lpszClassName = L"NiroSidebarOutline"; RegisterClassExW(&wc);
        wc.lpfnWndProc = sb_ThumbsWndProc;    wc.lpszClassName = L"NiroSidebarThumbs";  RegisterClassExW(&wc);
        wc.lpfnWndProc = sb_ResultsWndProc;   wc.lpszClassName = L"NiroSidebarResults"; RegisterClassExW(&wc);
        wc.lpfnWndProc = sb_NotesWndProc;     wc.lpszClassName = L"NiroSidebarNotes";   RegisterClassExW(&wc);
        registered = true;
    }

    SidebarState *sb = (SidebarState *)calloc(1, sizeof(SidebarState));
    if (!sb) return NULL;
    sb->parent = parent; sb->font = font; sb->dpi_scale = 1.0; sb->width_px = 248;
    sb->active_tab = 0; sb->active_match = -1; sb->selected_row = -1; sb->hover_row = -1; sb->hover_note = -1;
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

    sb->notes_wnd = CreateWindowExW(0, L"NiroSidebarNotes", L"", WS_CHILD | WS_VSCROLL | WS_CLIPCHILDREN, 0, 0, 10, 10, sb->host, NULL, GetModuleHandleW(NULL), NULL);
    SetWindowLongPtrW(sb->notes_wnd, GWLP_USERDATA, (LONG_PTR)sb);
    sb->note_filter_edit = CreateWindowExW(0, L"EDIT", L"", WS_CHILD | ES_AUTOHSCROLL, 0, 0, 10, 10, sb->notes_wnd, (HMENU)IDC_SB_NOTE_FILTER, NULL, NULL);
    SendMessageW(sb->note_filter_edit, WM_SETFONT, (WPARAM)font, TRUE);
    sb_notes_refresh_lang(sb);

    g_sb_host_ctx = NULL;
    sidebar_apply_theme(sb, THEME_LIGHT);
    return sb;
}

void sidebar_destroy(SidebarState *sb) {
    if (!sb) return;
    sb_clear_thumb_cache(sb);
    free(sb->rows);
    sb_exp_free(&sb->expanded);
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
        if (eng && pdf_engine_is_open(eng)) sb_ensure_outline_loaded(sb, eng);
        sb_update_tab0_visibility(sb);
        ShowWindow(sb->thumbs, sb->active_tab == 1 ? SW_SHOW : SW_HIDE);
        ShowWindow(sb->results, sb->active_tab == 2 ? SW_SHOW : SW_HIDE);
        ShowWindow(sb->notes_wnd, sb->active_tab == 3 ? SW_SHOW : SW_HIDE);
        if (sb->active_tab == 0) { sb_update_outline_scrollbar(sb); InvalidateRect(sb->tree, NULL, FALSE); }
        else if (sb->active_tab == 1) { sb_update_thumb_scrollbar(sb); InvalidateRect(sb->thumbs, NULL, FALSE); }
        else if (sb->active_tab == 2) { sb_update_results_scrollbar(sb); InvalidateRect(sb->results, NULL, FALSE); }
        else if (sb->active_tab == 3) { sb_update_notes_scrollbar(sb); InvalidateRect(sb->notes_wnd, NULL, FALSE); }
    } else {
        sb_clear_thumb_cache(sb);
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
    MoveWindow(sb->notes_wnd, 0, tab_h, cw, ch, TRUE);
    if (sb->active_tab == 0) sb_update_outline_scrollbar(sb);
    if (sb->active_tab == 1) sb_update_thumb_scrollbar(sb);
    if (sb->active_tab == 2) sb_update_results_scrollbar(sb);
    if (sb->active_tab == 3) sb_update_notes_scrollbar(sb);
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
    ui_apply_dark_scrollbars(sb->notes_wnd, theme);
    sb_clear_thumb_cache(sb);
    InvalidateRect(sb->host, NULL, TRUE);
    InvalidateRect(sb->filter_edit, NULL, TRUE);
    InvalidateRect(sb->tree, NULL, FALSE);
    InvalidateRect(sb->thumbs, NULL, FALSE);
    InvalidateRect(sb->results, NULL, FALSE);
    InvalidateRect(sb->notes_wnd, NULL, FALSE);
}

void sidebar_refresh_lang(SidebarState *sb) {
    if (!sb) return;
    SendMessageW(sb->filter_edit, EM_SETCUEBANNER, FALSE, (LPARAM)i18n_tr(STR_SB_FILTER_PLACEHOLDER));
    sb_notes_refresh_lang(sb);
    InvalidateRect(sb->host, NULL, FALSE);
    InvalidateRect(sb->results, NULL, FALSE);
    InvalidateRect(sb->notes_wnd, NULL, FALSE);
}

void sidebar_set_document(SidebarState *sb, PdfEngineState *eng, int32_t page_count, int32_t current_page) {
    if (!sb) return;
    sb_clear_thumb_cache(sb);
    if (sb->outline_root) { pdf_engine_free_outline(sb->outline_root); sb->outline_root = NULL; }
    sb->outline_loaded = false; sb->has_outline_items = false; sb->has_filtered_items = false; sb->filter_has_text = false;
    sb->row_count = 0; sb->outline_scroll_y = 0; sb->selected_row = -1; sb->hover_row = -1;
    sb_exp_clear(&sb->expanded);
    sb->page_count = page_count; sb->current_page = current_page;
    sb->thumb_scroll_y = 0; sb->results_scroll_y = 0; sb->active_match = -1;
    KillTimer(sb->host, IDT_SB_FILTER);
    SetWindowTextW(sb->filter_edit, L"");
    if (sb->visible && eng && pdf_engine_is_open(eng)) sb_ensure_outline_loaded(sb, eng);
    sb_update_tab0_visibility(sb);
    sb_update_outline_scrollbar(sb); sb_update_thumb_scrollbar(sb); sb_update_results_scrollbar(sb);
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
            sb_update_thumb_scrollbar(sb);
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
        if (!sb_find_thumb(sb, i)) {
            int tw = 0, th = 0;
            HBITMAP bmp = pdf_engine_render_thumbnail(eng, i, max_w, max_h, theme, &tw, &th);
            if (bmp) { sb_store_thumb(sb, i, bmp, tw, th); InvalidateRect(sb->thumbs, NULL, FALSE); }
            else { sb_store_thumb(sb, i, NULL, 0, 0); } /* avoid infinite retry loop on failed page */
            break;
        }
    }
}

void sidebar_invalidate_thumbs(SidebarState *sb) {
    if (!sb) return;
    sb_clear_thumb_cache(sb);
    InvalidateRect(sb->thumbs, NULL, FALSE);
}

void sidebar_set_search_client(SidebarState *sb, SearchClient *sc) {
    if (!sb) return;
    sb->search = sc;
    sb_update_results_scrollbar(sb);
}

void sidebar_refresh_results(SidebarState *sb, int32_t active_match) {
    if (!sb) return;
    sb->active_match = active_match;
    sb_update_results_scrollbar(sb);
    if (sb->visible && sb->active_tab == 2) {
        if (active_match >= 0) {
            RECT rc; GetClientRect(sb->results, &rc);
            int hdr_h = sb_spx(sb, RESULT_HDR_H_LOGICAL);
            int vh = (rc.bottom - rc.top) - hdr_h;
            if (vh < 1) vh = 1;
            int item_h = sb_spx(sb, RESULT_ITEM_H_LOGICAL), top = active_match * item_h;
            if (top < sb->results_scroll_y || top + item_h > sb->results_scroll_y + vh) {
                sb->results_scroll_y = top - vh / 3;
                sb_update_results_scrollbar(sb);
            }
        }
        InvalidateRect(sb->results, NULL, FALSE);
    }
}

void sidebar_open_results_tab(SidebarState *sb, PdfEngineState *eng, int32_t page_count, int32_t current_page) {
    if (!sb) return;
    if (!sb->visible) sidebar_set_visible(sb, true, eng, page_count, current_page);
    switch_sidebar_tab(sb, 2);
    sb_update_results_scrollbar(sb);
    InvalidateRect(sb->results, NULL, FALSE);
}

void sidebar_set_notes(SidebarState *sb, const StudyNote *notes, int32_t count) {
    if (!sb) return;
    sb->notes_ptr = (count > 0) ? notes : NULL;
    sb->note_count = (count > 0 && notes) ? count : 0;
    sb->hover_note = -1;
    sb_update_notes_scrollbar(sb);
    if (sb->notes_wnd) InvalidateRect(sb->notes_wnd, NULL, FALSE);
}

HWND sidebar_get_filter_edit(const SidebarState *sb) { return sb ? sb->filter_edit : NULL; }
bool sidebar_handle_notify(SidebarState *sb, NMHDR *nm) { (void)sb; (void)nm; return false; }
