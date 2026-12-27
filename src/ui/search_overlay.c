#include "search_overlay.h"
#include "ui_chrome.h"
#include "i18n.h"
#include <commctrl.h>

#define SEARCH_OV_W 454
#define SEARCH_OV_H  42

struct SearchOverlay {
    HWND owner;
    HWND hwnd;
    HWND edit;
    HWND lbl;
    HWND btn_prev;
    HWND btn_next;
    HWND btn_case;
    HWND btn_word;
    HWND btn_results;
    HWND btn_close;
    HWND tooltip;
    HFONT font;
    ReadingTheme theme;
    double dpi_scale;
    bool match_case;
    bool whole_word;
    HBRUSH edit_bg;
    HBRUSH card_bg;
};

static int so_spx(const SearchOverlay *ov, int v) {
    return (int)lround((double)v * ov->dpi_scale);
}

static void so_rebuild_tooltips(SearchOverlay *ov) {
    if (!ov->tooltip) return;
    DestroyWindow(ov->tooltip);
    ov->tooltip = ui_create_tooltip(ov->hwnd);
    if (!ov->tooltip) return;
    ui_add_tooltip(ov->tooltip, ov->btn_prev,    i18n_tr(STR_TIP_PREV_MATCH));
    ui_add_tooltip(ov->tooltip, ov->btn_next,    i18n_tr(STR_TIP_NEXT_MATCH));
    ui_add_tooltip(ov->tooltip, ov->btn_case,    i18n_tr(STR_TIP_MATCH_CASE));
    ui_add_tooltip(ov->tooltip, ov->btn_word,    i18n_tr(STR_TIP_WHOLE_WORD));
    ui_add_tooltip(ov->tooltip, ov->btn_results, i18n_tr(STR_TIP_SEARCH_RESULTS));
    ui_add_tooltip(ov->tooltip, ov->btn_close,   i18n_tr(STR_TIP_CLOSE_SEARCH));
}

static LRESULT CALLBACK SearchOverlayWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    SearchOverlay *ov = (SearchOverlay *)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    if (msg == WM_NCCREATE) {
        ov = (SearchOverlay *)((CREATESTRUCTW *)lParam)->lpCreateParams;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)ov);
        if (ov) ov->hwnd = hwnd;
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }
    if (!ov) return DefWindowProcW(hwnd, msg, wParam, lParam);

    switch (msg) {
        case WM_ERASEBKGND:
            return 1;

        case WM_PAINT: {
            PAINTSTRUCT ps;
            HDC hdc = BeginPaint(hwnd, &ps);
            RECT rc; GetClientRect(hwnd, &rc);
            ThemePalette pal = niro_get_palette(ov->theme);

            HBRUSH bg = CreateSolidBrush(pal.card_bg);
            FillRect(hdc, &rc, bg);
            DeleteObject(bg);

            HPEN bpen = CreatePen(PS_SOLID, 1, pal.border_line);
            HPEN op = (HPEN)SelectObject(hdc, bpen);
            SelectObject(hdc, GetStockObject(NULL_BRUSH));
            int r = so_spx(ov, 12);
            RoundRect(hdc, 0, 0, rc.right, rc.bottom, r, r);
            SelectObject(hdc, op);
            DeleteObject(bpen);

            RECT er; GetWindowRect(ov->edit, &er);
            MapWindowPoints(HWND_DESKTOP, hwnd, (LPPOINT)&er, 2);
            RECT ibox = { so_spx(ov, 8), so_spx(ov, 7), er.right + so_spx(ov, 6), rc.bottom - so_spx(ov, 7) };
            ui_draw_input_box(hdc, ibox, pal, GetFocus() == ov->edit, so_spx(ov, 8));

            HPEN ipen = CreatePen(PS_SOLID, 1, pal.text_secondary);
            HPEN oip = (HPEN)SelectObject(hdc, ipen);
            SelectObject(hdc, GetStockObject(NULL_BRUSH));
            int cx = so_spx(ov, 19);
            int cy = rc.bottom / 2 - so_spx(ov, 1);
            int rad = so_spx(ov, 4);
            Ellipse(hdc, cx - rad, cy - rad, cx + rad + 1, cy + rad + 1);
            MoveToEx(hdc, cx + rad - 1, cy + rad - 1, NULL);
            LineTo(hdc, cx + rad + so_spx(ov, 4), cy + rad + so_spx(ov, 4));
            SelectObject(hdc, oip);
            DeleteObject(ipen);

            EndPaint(hwnd, &ps);
            return 0;
        }

        case WM_DRAWITEM: {
            const DRAWITEMSTRUCT *dis = (const DRAWITEMSTRUCT *)lParam;
            ThemePalette pal = niro_get_palette(ov->theme);
            int id = (int)dis->CtlID;
            bool disabled = (dis->itemState & ODS_DISABLED) != 0;
            bool pressed  = (dis->itemState & ODS_SELECTED) != 0;
            bool hovered  = ui_is_button_hovered(dis->hwndItem);
            bool active   = (id == IDC_SO_MATCH_CASE && ov->match_case) ||
                              (id == IDC_SO_WHOLE_WORD && ov->whole_word);
            wchar_t txt[16] = {0};
            GetWindowTextW(dis->hwndItem, txt, 16);
            ui_draw_styled_button(dis->hDC, dis->rcItem, txt, ov->font, pal, pal.card_bg,
                                  hovered, pressed, active, disabled, false, so_spx(ov, 6));
            return TRUE;
        }

        case WM_CTLCOLOREDIT: {
            ThemePalette pal = niro_get_palette(ov->theme);
            SetTextColor((HDC)wParam, pal.text_primary);
            SetBkColor((HDC)wParam, pal.input_bg);
            return (LRESULT)ov->edit_bg;
        }

        case WM_CTLCOLORSTATIC: {
            ThemePalette pal = niro_get_palette(ov->theme);
            SetTextColor((HDC)wParam, pal.text_secondary);
            SetBkColor((HDC)wParam, pal.card_bg);
            return (LRESULT)ov->card_bg;
        }

        case WM_COMMAND: {
            int id = LOWORD(wParam);
            int code = HIWORD(wParam);
            if (id == IDC_SO_EDIT) {
                if (code == EN_CHANGE) {
                    PostMessageW(ov->owner, WM_APP_SEARCH_TEXT_CHANGED, 0, 0);
                    return 0;
                }
                if (code == EN_SETFOCUS || code == EN_KILLFOCUS) {
                    InvalidateRect(hwnd, NULL, FALSE);
                    return 0;
                }
            }
            return SendMessageW(ov->owner, WM_COMMAND, wParam, lParam);
        }
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

static HWND make_so_btn(HWND parent, const wchar_t *text, int id) {
    HWND b = CreateWindowW(L"BUTTON", text, WS_CHILD | WS_VISIBLE | BS_OWNERDRAW, 0, 0, 10, 10, parent, (HMENU)(INT_PTR)id, NULL, NULL);
    ui_subclass_hover_button(b);
    return b;
}

SearchOverlay *search_overlay_create(HWND owner, HFONT font, ReadingTheme theme, double dpi_scale) {
    static bool registered = false;
    if (!registered) {
        WNDCLASSEXW wc; memset(&wc, 0, sizeof(wc));
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = SearchOverlayWndProc;
        wc.hInstance = GetModuleHandleW(NULL);
        wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
        wc.lpszClassName = L"NiroSearchOverlay";
        RegisterClassExW(&wc);
        registered = true;
    }

    SearchOverlay *ov = (SearchOverlay *)calloc(1, sizeof(SearchOverlay));
    if (!ov) return NULL;
    ov->owner = owner;
    ov->font = font;
    ov->theme = theme;
    ov->dpi_scale = dpi_scale > 0.5 ? dpi_scale : 1.0;

    ThemePalette pal = niro_get_palette(theme);
    ov->edit_bg = CreateSolidBrush(pal.input_bg);
    ov->card_bg = CreateSolidBrush(pal.card_bg);

    CreateWindowExW(0, L"NiroSearchOverlay", L"", WS_CHILD | WS_CLIPCHILDREN, 0, 0, 10, 10, owner, NULL, GetModuleHandleW(NULL), ov);
    if (!ov->hwnd) {
        DeleteObject(ov->edit_bg);
        DeleteObject(ov->card_bg);
        free(ov);
        return NULL;
    }

    ov->edit        = CreateWindowExW(0, L"EDIT", L"", WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL, 0, 0, 10, 10, ov->hwnd, (HMENU)IDC_SO_EDIT, NULL, NULL);
    ov->lbl         = CreateWindowW(L"STATIC", L"", WS_CHILD | WS_VISIBLE | SS_RIGHT, 0, 0, 10, 10, ov->hwnd, (HMENU)IDC_SO_LABEL, NULL, NULL);
    ov->btn_prev    = make_so_btn(ov->hwnd, L"▲", IDC_SO_PREV);
    ov->btn_next    = make_so_btn(ov->hwnd, L"▼", IDC_SO_NEXT);
    ov->btn_case    = make_so_btn(ov->hwnd, L"Aa", IDC_SO_MATCH_CASE);
    ov->btn_word    = make_so_btn(ov->hwnd, L"W",  IDC_SO_WHOLE_WORD);
    ov->btn_results = make_so_btn(ov->hwnd, L"≡", IDC_SO_RESULTS);
    ov->btn_close   = make_so_btn(ov->hwnd, L"✕", IDC_SO_CLOSE);

    SendMessageW(ov->edit, WM_SETFONT, (WPARAM)font, TRUE);
    SendMessageW(ov->lbl,  WM_SETFONT, (WPARAM)font, TRUE);
    SendMessageW(ov->edit, EM_SETCUEBANNER, FALSE, (LPARAM)i18n_tr(STR_SEARCH_PLACEHOLDER));
    ov->tooltip = ui_create_tooltip(ov->hwnd);
    so_rebuild_tooltips(ov);
    return ov;
}

void search_overlay_destroy(SearchOverlay *ov) {
    if (!ov) return;
    if (ov->tooltip) DestroyWindow(ov->tooltip);
    if (ov->hwnd) DestroyWindow(ov->hwnd);
    if (ov->edit_bg) DeleteObject(ov->edit_bg);
    if (ov->card_bg) DeleteObject(ov->card_bg);
    free(ov);
}

void search_overlay_layout(SearchOverlay *ov, RECT vr, bool visible) {
    if (!ov || !ov->hwnd) return;
    if (!visible) {
        ShowWindow(ov->hwnd, SW_HIDE);
        return;
    }
    int vw = vr.right - vr.left;
    int ow = so_spx(ov, SEARCH_OV_W);
    if (ow > vw - so_spx(ov, 24)) ow = vw - so_spx(ov, 24);
    if (ow < so_spx(ov, 240)) ow = so_spx(ov, 240);
    int oh = so_spx(ov, SEARCH_OV_H);
    int ox = vr.right - ow - so_spx(ov, 24);
    int oy = vr.top + so_spx(ov, 12);
    if (ox < vr.left + so_spx(ov, 8)) ox = vr.left + so_spx(ov, 8);

    SetWindowPos(ov->hwnd, HWND_TOP, ox, oy, ow, oh, SWP_SHOWWINDOW | SWP_NOACTIVATE);
    int r = so_spx(ov, 12);
    SetWindowRgn(ov->hwnd, CreateRoundRectRgn(0, 0, ow + 1, oh + 1, r, r), TRUE);

    int obh = so_spx(ov, 26);
    int oby = (oh - obh) / 2;
    int rx = ow - so_spx(ov, 8);
    rx -= so_spx(ov, 24); MoveWindow(ov->btn_close,   rx, oby, so_spx(ov, 24), obh, TRUE); rx -= so_spx(ov, 3);
    rx -= so_spx(ov, 26); MoveWindow(ov->btn_results, rx, oby, so_spx(ov, 26), obh, TRUE); rx -= so_spx(ov, 3);
    rx -= so_spx(ov, 24); MoveWindow(ov->btn_word,    rx, oby, so_spx(ov, 24), obh, TRUE); rx -= so_spx(ov, 3);
    rx -= so_spx(ov, 28); MoveWindow(ov->btn_case,    rx, oby, so_spx(ov, 28), obh, TRUE); rx -= so_spx(ov, 3);
    rx -= so_spx(ov, 24); MoveWindow(ov->btn_next,    rx, oby, so_spx(ov, 24), obh, TRUE); rx -= so_spx(ov, 2);
    rx -= so_spx(ov, 24); MoveWindow(ov->btn_prev,    rx, oby, so_spx(ov, 24), obh, TRUE); rx -= so_spx(ov, 6);
    int lw = so_spx(ov, 68);
    MoveWindow(ov->lbl, rx - lw, oby + so_spx(ov, 5), lw, obh - so_spx(ov, 6), TRUE);
    int ex0 = so_spx(ov, 32);
    int ew = (rx - lw - so_spx(ov, 10)) - ex0;
    if (ew < so_spx(ov, 60)) ew = so_spx(ov, 60);
    MoveWindow(ov->edit, ex0, (oh - so_spx(ov, 18)) / 2 + 1, ew, so_spx(ov, 18), TRUE);
    InvalidateRect(ov->hwnd, NULL, FALSE);
}

void search_overlay_apply_theme(SearchOverlay *ov, ReadingTheme theme) {
    if (!ov) return;
    ov->theme = theme;
    ThemePalette pal = niro_get_palette(theme);
    if (ov->edit_bg) DeleteObject(ov->edit_bg);
    if (ov->card_bg) DeleteObject(ov->card_bg);
    ov->edit_bg = CreateSolidBrush(pal.input_bg);
    ov->card_bg = CreateSolidBrush(pal.card_bg);
    if (ov->hwnd) {
        InvalidateRect(ov->hwnd, NULL, TRUE);
        InvalidateRect(ov->edit, NULL, TRUE);
        InvalidateRect(ov->lbl, NULL, TRUE);
        InvalidateRect(ov->btn_prev, NULL, FALSE);
        InvalidateRect(ov->btn_next, NULL, FALSE);
        InvalidateRect(ov->btn_case, NULL, FALSE);
        InvalidateRect(ov->btn_word, NULL, FALSE);
        InvalidateRect(ov->btn_results, NULL, FALSE);
        InvalidateRect(ov->btn_close, NULL, FALSE);
    }
}

void search_overlay_refresh_lang(SearchOverlay *ov) {
    if (!ov) return;
    SendMessageW(ov->edit, EM_SETCUEBANNER, FALSE, (LPARAM)i18n_tr(STR_SEARCH_PLACEHOLDER));
    so_rebuild_tooltips(ov);
}

void search_overlay_set_match_case(SearchOverlay *ov, bool match_case) {
    if (!ov) return;
    ov->match_case = match_case;
    InvalidateRect(ov->btn_case, NULL, FALSE);
}

void search_overlay_set_whole_word(SearchOverlay *ov, bool whole_word) {
    if (!ov) return;
    ov->whole_word = whole_word;
    InvalidateRect(ov->btn_word, NULL, FALSE);
}

void search_overlay_set_status(SearchOverlay *ov, const wchar_t *text) {
    if (!ov || !ov->lbl) return;
    SetWindowTextW(ov->lbl, text ? text : L"");
}

HWND search_overlay_get_edit(const SearchOverlay *ov) {
    return ov ? ov->edit : NULL;
}

void search_overlay_focus_edit(SearchOverlay *ov) {
    if (!ov || !ov->edit) return;
    SetFocus(ov->edit);
    SendMessageW(ov->edit, EM_SETSEL, 0, -1);
}
