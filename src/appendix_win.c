#include "appendix_win.h"

#define IDC_AP_COMBO   3001
#define IDC_AP_PREV    3002
#define IDC_AP_PAGE    3003
#define IDC_AP_TOTAL   3004
#define IDC_AP_NEXT    3005
#define IDC_AP_ZOUT    3006
#define IDC_AP_FITW    3007
#define IDC_AP_ZIN     3008
#define IDC_AP_PIN     3009

#define AP_TOOLBAR_H   38

struct AppendixWindow {
    HWND hwnd;
    HWND owner;
    PdfEngineState *eng;
    HFONT font;
    ReadingTheme theme;
    double dpi_scale;
    HBRUSH edit_bg;

    HWND combo, btn_prev, edit_page, lbl_total, btn_next;
    HWND btn_zout, btn_fitw, btn_zin, btn_pin;

    AppendixEntry items[NIRO_MAX_APPENDICES];
    int32_t count;
    int32_t current_page;
    double zoom;
    bool fit_width;
    bool pinned;
    double scroll_x;
    double scroll_y;
    bool destroyed;
};

static void apply_dwm_theme(HWND hwnd, ReadingTheme theme) {
    HMODULE dwm = LoadLibraryW(L"dwmapi.dll");
    if (!dwm) return;
    typedef HRESULT(WINAPI *DwmSetAttrFn)(HWND, DWORD, LPCVOID, DWORD);
    DwmSetAttrFn fn = (DwmSetAttrFn)GetProcAddress(dwm, "DwmSetWindowAttribute");
    if (fn) {
        ThemePalette pal = niro_get_palette(theme);
        BOOL dark = (theme == THEME_DARK) ? TRUE : FALSE;
        COLORREF cap = pal.surface_bg;
        COLORREF txt = pal.text_primary;
        fn(hwnd, 20, &dark, sizeof(dark));
        fn(hwnd, 35, &cap, sizeof(cap));
        fn(hwnd, 36, &txt, sizeof(txt));
    }
    FreeLibrary(dwm);
}

static int ap_spx(const AppendixWindow *aw, int v) {
    return (int)lround((double)v * aw->dpi_scale);
}

static void ap_get_view(const AppendixWindow *aw, int *out_w, int *out_h) {
    RECT rc; GetClientRect(aw->hwnd, &rc);
    int w = rc.right - rc.left;
    int h = (rc.bottom - rc.top) - ap_spx(aw, AP_TOOLBAR_H);
    *out_w = w < 1 ? 1 : w;
    *out_h = h < 1 ? 1 : h;
}

static void ap_compute_zoom(AppendixWindow *aw) {
    if (!aw->fit_width || !aw->eng || !pdf_engine_is_open(aw->eng)) return;
    int vw = 0, vh = 0; ap_get_view(aw, &vw, &vh);
    float pw = 612.0f, ph = 792.0f;
    pdf_engine_get_page_size(aw->eng, aw->current_page, &pw, &ph);
    double avail_w = fmax(80.0, (double)vw - 36.0);
    double base_w = (double)pw * (96.0 / 72.0) * aw->dpi_scale;
    if (base_w > 1.0) {
        double z = avail_w / base_w;
        if (z < 0.25) z = 0.25;
        if (z > 4.0) z = 4.0;
        aw->zoom = z;
    }
}

static void ap_update_scrollbars(AppendixWindow *aw) {
    int vw = 0, vh = 0; ap_get_view(aw, &vw, &vh);
    float pw = 612.0f, ph = 792.0f;
    if (aw->eng && pdf_engine_is_open(aw->eng))
        pdf_engine_get_page_size(aw->eng, aw->current_page, &pw, &ph);
    double ppp = (96.0 / 72.0) * aw->zoom * aw->dpi_scale;
    double tw = (double)pw * ppp + 36.0;
    double th = (double)ph * ppp + 36.0;
    double mx = fmax(0.0, tw - (double)vw);
    double my = fmax(0.0, th - (double)vh);
    if (aw->scroll_x < 0.0) aw->scroll_x = 0.0;
    if (aw->scroll_x > mx) aw->scroll_x = mx;
    if (aw->scroll_y < 0.0) aw->scroll_y = 0.0;
    if (aw->scroll_y > my) aw->scroll_y = my;

    SCROLLINFO si; memset(&si, 0, sizeof(si)); si.cbSize = sizeof(si);
    si.fMask = SIF_RANGE | SIF_PAGE | SIF_POS;
    si.nMin = 0; si.nMax = (int)ceil(th); si.nPage = (UINT)vh; si.nPos = (int)lround(aw->scroll_y);
    SetScrollInfo(aw->hwnd, SB_VERT, &si, TRUE);
    si.nMin = 0; si.nMax = (int)ceil(tw); si.nPage = (UINT)vw; si.nPos = (int)lround(aw->scroll_x);
    SetScrollInfo(aw->hwnd, SB_HORZ, &si, TRUE);
}

static void ap_layout(AppendixWindow *aw) {
    RECT rc; GetClientRect(aw->hwnd, &rc);
    int w = rc.right - rc.left;
    int th = ap_spx(aw, AP_TOOLBAR_H);
    int bh = ap_spx(aw, 26);
    int by = (th - bh) / 2;
    int x = ap_spx(aw, 6);

    MoveWindow(aw->combo, x, by + 1, ap_spx(aw, 150), ap_spx(aw, 220), TRUE); x += ap_spx(aw, 156);
    MoveWindow(aw->btn_prev, x, by, ap_spx(aw, 26), bh, TRUE); x += ap_spx(aw, 29);
    MoveWindow(aw->edit_page, x, by + 1, ap_spx(aw, 42), bh - 2, TRUE); x += ap_spx(aw, 46);
    MoveWindow(aw->lbl_total, x, by + ap_spx(aw, 4), ap_spx(aw, 46), bh - 4, TRUE); x += ap_spx(aw, 48);
    MoveWindow(aw->btn_next, x, by, ap_spx(aw, 26), bh, TRUE);

    int rx = w - ap_spx(aw, 6);
    rx -= ap_spx(aw, 48); MoveWindow(aw->btn_pin, rx, by, ap_spx(aw, 48), bh, TRUE); rx -= ap_spx(aw, 4);
    rx -= ap_spx(aw, 26); MoveWindow(aw->btn_zin, rx, by, ap_spx(aw, 26), bh, TRUE); rx -= ap_spx(aw, 3);
    rx -= ap_spx(aw, 52); MoveWindow(aw->btn_fitw, rx, by, ap_spx(aw, 52), bh, TRUE); rx -= ap_spx(aw, 3);
    rx -= ap_spx(aw, 26); MoveWindow(aw->btn_zout, rx, by, ap_spx(aw, 26), bh, TRUE);
}

static void ap_sync_ui(AppendixWindow *aw) {
    wchar_t pbuf[32];
    swprintf(pbuf, 32, L"%d", aw->current_page + 1);
    SetWindowTextW(aw->edit_page, pbuf);
    SetWindowTextW(aw->btn_pin, aw->pinned ? L"Fijado" : L"Fijar");
    int pc = pdf_engine_page_count(aw->eng);
    swprintf(pbuf, 32, L"/ %d", pc);
    SetWindowTextW(aw->lbl_total, pbuf);
    InvalidateRect(aw->btn_fitw, NULL, FALSE);
    InvalidateRect(aw->btn_pin, NULL, FALSE);
}

static void ap_goto(AppendixWindow *aw, int32_t page, bool to_bottom) {
    int32_t pc = pdf_engine_page_count(aw->eng);
    if (pc <= 0) return;
    if (page < 0) page = 0;
    if (page >= pc) page = pc - 1;
    aw->current_page = page;
    ap_compute_zoom(aw);
    aw->scroll_x = 0.0;
    if (to_bottom) {
        int vw = 0, vh = 0; ap_get_view(aw, &vw, &vh);
        float pw = 612.0f, ph = 792.0f;
        pdf_engine_get_page_size(aw->eng, page, &pw, &ph);
        double th = (double)ph * (96.0 / 72.0) * aw->zoom * aw->dpi_scale + 36.0;
        aw->scroll_y = fmax(0.0, th - (double)vh);
    } else {
        aw->scroll_y = 0.0;
    }
    ap_update_scrollbars(aw);
    ap_sync_ui(aw);
    InvalidateRect(aw->hwnd, NULL, FALSE);
}

static LRESULT CALLBACK AppendixWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    AppendixWindow *aw = (AppendixWindow *)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    if (msg == WM_NCCREATE) {
        CREATESTRUCTW *cs = (CREATESTRUCTW *)lParam;
        aw = (AppendixWindow *)cs->lpCreateParams;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)aw);
        aw->hwnd = hwnd;
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }
    if (!aw) return DefWindowProcW(hwnd, msg, wParam, lParam);

    switch (msg) {
        case WM_CREATE: {
            aw->edit_bg = CreateSolidBrush(niro_get_palette(aw->theme).input_bg);
            aw->combo = CreateWindowW(L"COMBOBOX", L"", WS_CHILD | WS_VISIBLE | CBS_DROPDOWNLIST | WS_VSCROLL, 0, 0, 10, 10, hwnd, (HMENU)IDC_AP_COMBO, NULL, NULL);
            aw->btn_prev = CreateWindowW(L"BUTTON", L"◄", WS_CHILD | WS_VISIBLE | BS_OWNERDRAW, 0, 0, 10, 10, hwnd, (HMENU)IDC_AP_PREV, NULL, NULL);
            aw->edit_page = CreateWindowExW(0, L"EDIT", L"1", WS_CHILD | WS_VISIBLE | ES_NUMBER | ES_CENTER, 0, 0, 10, 10, hwnd, (HMENU)IDC_AP_PAGE, NULL, NULL);
            aw->lbl_total = CreateWindowW(L"STATIC", L"/ 0", WS_CHILD | WS_VISIBLE | SS_LEFT, 0, 0, 10, 10, hwnd, (HMENU)IDC_AP_TOTAL, NULL, NULL);
            aw->btn_next = CreateWindowW(L"BUTTON", L"►", WS_CHILD | WS_VISIBLE | BS_OWNERDRAW, 0, 0, 10, 10, hwnd, (HMENU)IDC_AP_NEXT, NULL, NULL);
            aw->btn_zout = CreateWindowW(L"BUTTON", L"-", WS_CHILD | WS_VISIBLE | BS_OWNERDRAW, 0, 0, 10, 10, hwnd, (HMENU)IDC_AP_ZOUT, NULL, NULL);
            aw->btn_fitw = CreateWindowW(L"BUTTON", L"Ancho", WS_CHILD | WS_VISIBLE | BS_OWNERDRAW, 0, 0, 10, 10, hwnd, (HMENU)IDC_AP_FITW, NULL, NULL);
            aw->btn_zin  = CreateWindowW(L"BUTTON", L"+", WS_CHILD | WS_VISIBLE | BS_OWNERDRAW, 0, 0, 10, 10, hwnd, (HMENU)IDC_AP_ZIN, NULL, NULL);
            aw->btn_pin  = CreateWindowW(L"BUTTON", L"Fijar", WS_CHILD | WS_VISIBLE | BS_OWNERDRAW, 0, 0, 10, 10, hwnd, (HMENU)IDC_AP_PIN, NULL, NULL);

            HWND ctrls[] = { aw->combo, aw->btn_prev, aw->edit_page, aw->lbl_total, aw->btn_next, aw->btn_zout, aw->btn_fitw, aw->btn_zin, aw->btn_pin };
            for (size_t i = 0; i < sizeof(ctrls) / sizeof(ctrls[0]); i++)
                SendMessageW(ctrls[i], WM_SETFONT, (WPARAM)aw->font, TRUE);

            apply_dwm_theme(hwnd, aw->theme);
            ap_layout(aw);
            return 0;
        }

        case WM_DRAWITEM: {
            const DRAWITEMSTRUCT *dis = (const DRAWITEMSTRUCT *)lParam;
            ThemePalette pal = niro_get_palette(aw->theme);
            HBRUSH bg_br = CreateSolidBrush(pal.surface_bg);
            FillRect(dis->hDC, &dis->rcItem, bg_br);
            DeleteObject(bg_br);

            int id = (int)dis->CtlID;
            bool active = (id == IDC_AP_FITW && aw->fit_width) || (id == IDC_AP_PIN && aw->pinned);
            bool pressed = (dis->itemState & ODS_SELECTED) != 0;
            COLORREF fill = active ? pal.btn_active_bg : (pressed ? pal.btn_hover : pal.surface_bg);
            COLORREF bdr  = active ? pal.btn_active_border : (pressed ? pal.border_line : pal.surface_bg);
            COLORREF fg   = active ? pal.btn_active_fg : pal.text_primary;

            HBRUSH br = CreateSolidBrush(fill);
            HPEN pen = CreatePen(PS_SOLID, 1, bdr);
            HGDIOBJ ob = SelectObject(dis->hDC, br);
            HGDIOBJ op = SelectObject(dis->hDC, pen);
            RoundRect(dis->hDC, dis->rcItem.left, dis->rcItem.top, dis->rcItem.right, dis->rcItem.bottom, ap_spx(aw, 6), ap_spx(aw, 6));
            SelectObject(dis->hDC, ob); SelectObject(dis->hDC, op);
            DeleteObject(br); DeleteObject(pen);

            wchar_t txt[32] = {0}; GetWindowTextW(dis->hwndItem, txt, 32);
            SetBkMode(dis->hDC, TRANSPARENT);
            SetTextColor(dis->hDC, fg);
            HFONT of = (HFONT)SelectObject(dis->hDC, aw->font);
            RECT r = dis->rcItem;
            DrawTextW(dis->hDC, txt, -1, &r, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
            SelectObject(dis->hDC, of);
            return TRUE;
        }

        case WM_CTLCOLOREDIT: {
            ThemePalette pal = niro_get_palette(aw->theme);
            SetTextColor((HDC)wParam, pal.text_primary);
            SetBkColor((HDC)wParam, pal.input_bg);
            return (LRESULT)aw->edit_bg;
        }

        case WM_CTLCOLORSTATIC: {
            ThemePalette pal = niro_get_palette(aw->theme);
            SetTextColor((HDC)wParam, pal.text_secondary);
            SetBkColor((HDC)wParam, pal.surface_bg);
            static HBRUSH sb = NULL; static COLORREF sc = 0;
            if (!sb || sc != pal.surface_bg) { if (sb) DeleteObject(sb); sc = pal.surface_bg; sb = CreateSolidBrush(sc); }
            return (LRESULT)sb;
        }

        case WM_SIZE:
            ap_layout(aw);
            ap_compute_zoom(aw);
            ap_update_scrollbars(aw);
            InvalidateRect(hwnd, NULL, FALSE);
            return 0;

        case WM_ERASEBKGND:
            return 1;

        case WM_PAINT: {
            PAINTSTRUCT ps;
            HDC hdc = BeginPaint(hwnd, &ps);
            RECT rc; GetClientRect(hwnd, &rc);
            int th = ap_spx(aw, AP_TOOLBAR_H);
            ThemePalette pal = niro_get_palette(aw->theme);

            RECT top_rc = { 0, 0, rc.right, th };
            HBRUSH br = CreateSolidBrush(pal.surface_bg);
            FillRect(hdc, &top_rc, br);
            DeleteObject(br);

            HPEN pen = CreatePen(PS_SOLID, 1, pal.border_line);
            HPEN op = (HPEN)SelectObject(hdc, pen);
            MoveToEx(hdc, 0, th - 1, NULL); LineTo(hdc, rc.right, th - 1);
            RECT er; GetWindowRect(aw->edit_page, &er);
            MapWindowPoints(HWND_DESKTOP, hwnd, (LPPOINT)&er, 2);
            InflateRect(&er, 1, 1);
            HBRUSH ebr = CreateSolidBrush(pal.input_bg);
            HGDIOBJ ob = SelectObject(hdc, ebr);
            Rectangle(hdc, er.left, er.top, er.right, er.bottom);
            SelectObject(hdc, ob); DeleteObject(ebr);
            SelectObject(hdc, op); DeleteObject(pen);

            int vw = 0, vh = 0; ap_get_view(aw, &vw, &vh);
            double ppp = (96.0 / 72.0) * aw->zoom * aw->dpi_scale;
            pdf_engine_render_page_to_hdc(aw->eng, hdc, th, vw, vh, aw->current_page, 0, aw->scroll_x, aw->scroll_y, ppp, aw->theme);
            EndPaint(hwnd, &ps);
            return 0;
        }

        case WM_COMMAND: {
            int id = LOWORD(wParam);
            if (id == IDC_AP_COMBO && HIWORD(wParam) == CBN_SELCHANGE) {
                int sel = (int)SendMessageW(aw->combo, CB_GETCURSEL, 0, 0);
                if (sel >= 0 && sel < aw->count) {
                    wchar_t title[256];
                    swprintf(title, 256, L"%s — Apéndice", aw->items[sel].name);
                    SetWindowTextW(hwnd, title);
                    ap_goto(aw, aw->items[sel].start_page_index, false);
                }
            } else if (id == IDC_AP_PREV) {
                ap_goto(aw, aw->current_page - 1, false);
            } else if (id == IDC_AP_NEXT) {
                ap_goto(aw, aw->current_page + 1, false);
            } else if (id == IDC_AP_ZOUT) {
                aw->fit_width = false;
                aw->zoom = fmax(0.25, aw->zoom / 1.15);
                ap_update_scrollbars(aw);
                InvalidateRect(hwnd, NULL, FALSE);
                InvalidateRect(aw->btn_fitw, NULL, FALSE);
            } else if (id == IDC_AP_ZIN) {
                aw->fit_width = false;
                aw->zoom = fmin(4.0, aw->zoom * 1.15);
                ap_update_scrollbars(aw);
                InvalidateRect(hwnd, NULL, FALSE);
                InvalidateRect(aw->btn_fitw, NULL, FALSE);
            } else if (id == IDC_AP_FITW) {
                aw->fit_width = true;
                ap_compute_zoom(aw);
                ap_update_scrollbars(aw);
                InvalidateRect(hwnd, NULL, FALSE);
                InvalidateRect(aw->btn_fitw, NULL, FALSE);
            } else if (id == IDC_AP_PIN) {
                aw->pinned = !aw->pinned;
                SetWindowPos(hwnd, aw->pinned ? HWND_TOPMOST : HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE);
                ap_sync_ui(aw);
            }
            return 0;
        }

        case WM_VSCROLL: {
            int vw = 0, vh = 0; ap_get_view(aw, &vw, &vh);
            SCROLLINFO si; memset(&si, 0, sizeof(si)); si.cbSize = sizeof(si); si.fMask = SIF_ALL;
            GetScrollInfo(hwnd, SB_VERT, &si);
            switch (LOWORD(wParam)) {
                case SB_LINEUP:   aw->scroll_y -= 48.0 * aw->dpi_scale; break;
                case SB_LINEDOWN: aw->scroll_y += 48.0 * aw->dpi_scale; break;
                case SB_PAGEUP:   aw->scroll_y -= (double)vh * 0.85; break;
                case SB_PAGEDOWN: aw->scroll_y += (double)vh * 0.85; break;
                case SB_THUMBTRACK:
                case SB_THUMBPOSITION: aw->scroll_y = (double)si.nTrackPos; break;
                default: return 0;
            }
            ap_update_scrollbars(aw);
            InvalidateRect(hwnd, NULL, FALSE);
            return 0;
        }

        case WM_HSCROLL: {
            SCROLLINFO si; memset(&si, 0, sizeof(si)); si.cbSize = sizeof(si); si.fMask = SIF_ALL;
            GetScrollInfo(hwnd, SB_HORZ, &si);
            switch (LOWORD(wParam)) {
                case SB_LINELEFT:  aw->scroll_x -= 40.0 * aw->dpi_scale; break;
                case SB_LINERIGHT: aw->scroll_x += 40.0 * aw->dpi_scale; break;
                case SB_THUMBTRACK:
                case SB_THUMBPOSITION: aw->scroll_x = (double)si.nTrackPos; break;
                default: return 0;
            }
            ap_update_scrollbars(aw);
            InvalidateRect(hwnd, NULL, FALSE);
            return 0;
        }

        case WM_MOUSEWHEEL: {
            short delta = GET_WHEEL_DELTA_WPARAM(wParam);
            if (GET_KEYSTATE_WPARAM(wParam) & MK_CONTROL) {
                aw->fit_width = false;
                aw->zoom *= (delta > 0 ? 1.15 : (1.0 / 1.15));
                if (aw->zoom < 0.25) aw->zoom = 0.25;
                if (aw->zoom > 4.0) aw->zoom = 4.0;
                ap_update_scrollbars(aw);
                InvalidateRect(hwnd, NULL, FALSE);
                InvalidateRect(aw->btn_fitw, NULL, FALSE);
                return 0;
            }
            int vw = 0, vh = 0; ap_get_view(aw, &vw, &vh);
            float pw = 612.0f, ph = 792.0f;
            pdf_engine_get_page_size(aw->eng, aw->current_page, &pw, &ph);
            double th = (double)ph * (96.0 / 72.0) * aw->zoom * aw->dpi_scale + 36.0;
            double max_y = fmax(0.0, th - (double)vh);
            if (delta < 0 && aw->scroll_y >= max_y - 1.0) {
                ap_goto(aw, aw->current_page + 1, false);
                return 0;
            }
            if (delta > 0 && aw->scroll_y <= 1.0) {
                ap_goto(aw, aw->current_page - 1, true);
                return 0;
            }
            aw->scroll_y -= (double)delta * 0.8 * aw->dpi_scale;
            ap_update_scrollbars(aw);
            InvalidateRect(hwnd, NULL, FALSE);
            return 0;
        }

        case WM_KEYDOWN:
            if (wParam == VK_ESCAPE) { DestroyWindow(hwnd); return 0; }
            if (wParam == VK_NEXT || wParam == VK_RIGHT) { ap_goto(aw, aw->current_page + 1, false); return 0; }
            if (wParam == VK_PRIOR || wParam == VK_LEFT) { ap_goto(aw, aw->current_page - 1, false); return 0; }
            break;

        case WM_DESTROY:
            aw->destroyed = true;
            aw->hwnd = NULL;
            if (aw->edit_bg) { DeleteObject(aw->edit_bg); aw->edit_bg = NULL; }
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

AppendixWindow *appendix_win_open(
    HWND owner,
    PdfEngineState *eng,
    const AppendixEntry *list,
    int32_t count,
    int32_t select_index,
    ReadingTheme theme,
    HFONT font,
    double dpi_scale)
{
    static bool registered = false;
    if (!registered) {
        WNDCLASSEXW wc; memset(&wc, 0, sizeof(wc));
        wc.cbSize = sizeof(wc);
        wc.style = CS_HREDRAW | CS_VREDRAW;
        wc.lpfnWndProc = AppendixWndProc;
        wc.hInstance = GetModuleHandleW(NULL);
        wc.hIcon = LoadIconW(wc.hInstance, MAKEINTRESOURCEW(1));
        wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
        wc.lpszClassName = L"NiroAppendixWnd";
        RegisterClassExW(&wc);
        registered = true;
    }

    AppendixWindow *aw = (AppendixWindow *)calloc(1, sizeof(AppendixWindow));
    if (!aw) return NULL;
    aw->owner = owner;
    aw->eng = eng;
    aw->theme = theme;
    aw->font = font;
    aw->dpi_scale = dpi_scale > 0.5 ? dpi_scale : 1.0;
    aw->fit_width = true;
    aw->zoom = 1.0;

    int w = (int)lround(560.0 * aw->dpi_scale);
    int h = (int)lround(680.0 * aw->dpi_scale);
    CreateWindowExW(
        0, L"NiroAppendixWnd", L"Apéndice — NiroPDF",
        WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN | WS_VSCROLL | WS_HSCROLL,
        CW_USEDEFAULT, CW_USEDEFAULT, w, h,
        owner, NULL, GetModuleHandleW(NULL), aw);

    if (!aw->hwnd) { free(aw); return NULL; }
    appendix_win_update(aw, list, count, select_index);
    ShowWindow(aw->hwnd, SW_SHOW);
    UpdateWindow(aw->hwnd);
    return aw;
}

void appendix_win_update(AppendixWindow *aw, const AppendixEntry *list, int32_t count, int32_t select_index) {
    if (!aw || aw->destroyed || !aw->hwnd) return;
    int32_t c = count > NIRO_MAX_APPENDICES ? NIRO_MAX_APPENDICES : (count < 0 ? 0 : count);
    aw->count = c;
    if (c > 0 && list) memcpy(aw->items, list, (size_t)c * sizeof(AppendixEntry));

    SendMessageW(aw->combo, CB_RESETCONTENT, 0, 0);
    for (int32_t i = 0; i < c; i++) {
        wchar_t label[160];
        swprintf(label, 160, L"%s (Pág. %d)", aw->items[i].name, aw->items[i].start_page_index + 1);
        SendMessageW(aw->combo, CB_ADDSTRING, 0, (LPARAM)label);
    }
    if (c > 0) {
        int32_t si = (select_index >= 0 && select_index < c) ? select_index : 0;
        SendMessageW(aw->combo, CB_SETCURSEL, (WPARAM)si, 0);
        wchar_t title[256];
        swprintf(title, 256, L"%s — Apéndice", aw->items[si].name);
        SetWindowTextW(aw->hwnd, title);
        ap_goto(aw, aw->items[si].start_page_index, false);
    }
}

void appendix_win_refresh_theme(AppendixWindow *aw, ReadingTheme theme) {
    if (!aw || aw->destroyed || !aw->hwnd) return;
    aw->theme = theme;
    if (aw->edit_bg) DeleteObject(aw->edit_bg);
    aw->edit_bg = CreateSolidBrush(niro_get_palette(theme).input_bg);
    apply_dwm_theme(aw->hwnd, theme);
    InvalidateRect(aw->hwnd, NULL, TRUE);
}

void appendix_win_close(AppendixWindow *aw) {
    if (!aw) return;
    if (aw->hwnd && !aw->destroyed) DestroyWindow(aw->hwnd);
    free(aw);
}

bool appendix_win_is_open(const AppendixWindow *aw) {
    return aw && !aw->destroyed && aw->hwnd != NULL && IsWindow(aw->hwnd);
}

/* --- Modal themed prompt dialog for naming a new appendix --- */

typedef struct PromptState {
    HWND hwnd, edit;
    HFONT font;
    ReadingTheme theme;
    HBRUSH bg_br, in_br;
    bool accepted;
    bool done;
    wchar_t result[128];
} PromptState;

static LRESULT CALLBACK PromptWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    PromptState *st = (PromptState *)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    if (msg == WM_NCCREATE) {
        st = (PromptState *)((CREATESTRUCTW *)lParam)->lpCreateParams;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)st);
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }
    if (!st) return DefWindowProcW(hwnd, msg, wParam, lParam);

    switch (msg) {
        case WM_CTLCOLORSTATIC: {
            ThemePalette pal = niro_get_palette(st->theme);
            SetTextColor((HDC)wParam, pal.text_primary);
            SetBkColor((HDC)wParam, pal.surface_bg);
            return (LRESULT)st->bg_br;
        }
        case WM_CTLCOLOREDIT: {
            ThemePalette pal = niro_get_palette(st->theme);
            SetTextColor((HDC)wParam, pal.text_primary);
            SetBkColor((HDC)wParam, pal.input_bg);
            return (LRESULT)st->in_br;
        }
        case WM_ERASEBKGND: {
            RECT rc; GetClientRect(hwnd, &rc);
            FillRect((HDC)wParam, &rc, st->bg_br);
            return 1;
        }
        case WM_COMMAND:
            if (LOWORD(wParam) == IDOK) {
                GetWindowTextW(st->edit, st->result, 128);
                st->accepted = (st->result[0] != L'\0');
                st->done = true;
                DestroyWindow(hwnd);
                return 0;
            } else if (LOWORD(wParam) == IDCANCEL) {
                st->accepted = false;
                st->done = true;
                DestroyWindow(hwnd);
                return 0;
            }
            break;
        case WM_CLOSE:
            st->done = true;
            DestroyWindow(hwnd);
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

bool appendix_prompt_name(
    HWND owner,
    int32_t page_number,
    const wchar_t *default_name,
    wchar_t *out_name,
    size_t out_cap,
    ReadingTheme theme,
    HFONT font,
    double dpi_scale)
{
    static bool reg = false;
    if (!reg) {
        WNDCLASSEXW wc; memset(&wc, 0, sizeof(wc));
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = PromptWndProc;
        wc.hInstance = GetModuleHandleW(NULL);
        wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
        wc.lpszClassName = L"NiroAppendixPrompt";
        RegisterClassExW(&wc);
        reg = true;
    }

    ThemePalette pal = niro_get_palette(theme);
    PromptState st; memset(&st, 0, sizeof(st));
    st.theme = theme;
    st.font = font;
    st.bg_br = CreateSolidBrush(pal.surface_bg);
    st.in_br = CreateSolidBrush(pal.input_bg);

    int w = (int)lround(360.0 * dpi_scale);
    int h = (int)lround(156.0 * dpi_scale);
    RECT orc; GetWindowRect(owner, &orc);
    int x = orc.left + ((orc.right - orc.left) - w) / 2;
    int y = orc.top + ((orc.bottom - orc.top) - h) / 2;

    HWND dlg = CreateWindowExW(
        WS_EX_DLGMODALFRAME, L"NiroAppendixPrompt", L"Marcar apéndice",
        WS_POPUP | WS_CAPTION | WS_SYSMENU, x, y, w, h,
        owner, NULL, GetModuleHandleW(NULL), &st);
    apply_dwm_theme(dlg, theme);

    wchar_t label[128];
    swprintf(label, 128, L"Nombre del apéndice (inicia en pág. %d):", page_number);
    int pad = (int)lround(16.0 * dpi_scale);
    HWND lbl = CreateWindowW(L"STATIC", label, WS_CHILD | WS_VISIBLE, pad, pad, w - pad * 2 - 16, (int)lround(20.0 * dpi_scale), dlg, NULL, NULL, NULL);
    st.edit = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", default_name, WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL | WS_TABSTOP, pad, pad + (int)lround(26.0 * dpi_scale), w - pad * 2 - 16, (int)lround(26.0 * dpi_scale), dlg, NULL, NULL, NULL);
    HWND okb = CreateWindowW(L"BUTTON", L"Guardar", WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON | WS_TABSTOP, w - pad - (int)lround(186.0 * dpi_scale), pad + (int)lround(64.0 * dpi_scale), (int)lround(84.0 * dpi_scale), (int)lround(28.0 * dpi_scale), dlg, (HMENU)IDOK, NULL, NULL);
    HWND cnb = CreateWindowW(L"BUTTON", L"Cancelar", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON | WS_TABSTOP, w - pad - (int)lround(96.0 * dpi_scale), pad + (int)lround(64.0 * dpi_scale), (int)lround(84.0 * dpi_scale), (int)lround(28.0 * dpi_scale), dlg, (HMENU)IDCANCEL, NULL, NULL);

    SendMessageW(lbl, WM_SETFONT, (WPARAM)font, TRUE);
    SendMessageW(st.edit, WM_SETFONT, (WPARAM)font, TRUE);
    SendMessageW(okb, WM_SETFONT, (WPARAM)font, TRUE);
    SendMessageW(cnb, WM_SETFONT, (WPARAM)font, TRUE);

    EnableWindow(owner, FALSE);
    ShowWindow(dlg, SW_SHOW);
    SetFocus(st.edit);
    SendMessageW(st.edit, EM_SETSEL, 0, -1);

    MSG msg;
    while (!st.done && GetMessageW(&msg, NULL, 0, 0) > 0) {
        if (msg.message == WM_KEYDOWN && msg.wParam == VK_RETURN) {
            SendMessageW(dlg, WM_COMMAND, IDOK, 0);
            continue;
        }
        if (msg.message == WM_KEYDOWN && msg.wParam == VK_ESCAPE) {
            SendMessageW(dlg, WM_COMMAND, IDCANCEL, 0);
            continue;
        }
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    EnableWindow(owner, TRUE);
    SetForegroundWindow(owner);
    DeleteObject(st.bg_br);
    DeleteObject(st.in_br);

    if (st.accepted && out_name && out_cap > 0) {
        wcsncpy_s(out_name, out_cap, st.result, _TRUNCATE);
        return true;
    }
    return false;
}
