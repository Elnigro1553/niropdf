#include "common.h"
#include "viewport.h"
#include "pdf_engine.h"
#include "search_ipc.h"
#include <commdlg.h>
#include <shellapi.h>

/* Control IDs */
#define IDC_BTN_OPEN       1001
#define IDC_BTN_ZOOM_OUT   1002
#define IDC_BTN_ZOOM_IN    1003
#define IDC_BTN_FIT_WIDTH  1004
#define IDC_EDIT_PAGE      1005
#define IDC_STATIC_TOTAL   1006
#define IDC_BTN_THEME      1007
#define IDC_BTN_SEARCH     1008
#define IDC_EDIT_SEARCH    1009
#define IDC_BTN_PREV_MATCH 1010
#define IDC_BTN_NEXT_MATCH 1011
#define IDC_STATIC_MATCH   1012
#define IDC_BTN_CLOSE_SCH  1013

#define IDT_DEFERRED_PAINT 2001
#define IDT_STATUS_MEM     2002

#define TOOLBAR_H 38
#define SEARCHBAR_H 34
#define STATUSBAR_H 24

typedef struct AppState {
    HWND hwnd;
    HFONT ui_font;

    /* Controls */
    HWND btn_open, btn_zoom_out, btn_zoom_in, btn_fit_width;
    HWND edit_page, lbl_total;
    HWND btn_theme, btn_search;
    HWND edit_search, btn_prev_match, btn_next_match, lbl_match, btn_close_search;

    PdfEngineState *engine;
    ViewportLayout viewport;
    SearchClient *search;

    ReadingTheme theme;
    double dpi_scale;
    double zoom;          /* 1.0 = 100% (96/72 px per pt) */
    bool fit_width;
    double scroll_x;
    double scroll_y;
    bool is_thumb_tracking;
    bool search_bar_visible;
    int32_t active_match;
    bool jumped_to_first_match;
    int32_t last_displayed_page;
} AppState;

static AppState *g_app = NULL;

static void enable_dpi_awareness(void) {
    HMODULE user32 = GetModuleHandleW(L"user32.dll");
    if (!user32) return;
    typedef BOOL(WINAPI *SetDpiCtxFn)(DPI_AWARENESS_CONTEXT);
    SetDpiCtxFn fn = (SetDpiCtxFn)GetProcAddress(user32, "SetProcessDpiAwarenessContext");
    if (fn) {
        fn(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    }
}

static int spx(const AppState *app, int logical) {
    return (int)lround((double)logical * app->dpi_scale);
}

static int top_chrome_h(const AppState *app) {
    return spx(app, TOOLBAR_H + (app->search_bar_visible ? SEARCHBAR_H : 0));
}

static int status_h(const AppState *app) {
    return spx(app, STATUSBAR_H);
}

static double current_px_per_pt(const AppState *app) {
    return (96.0 / 72.0) * app->zoom * app->dpi_scale;
}

static void get_viewport_size(const AppState *app, int *out_w, int *out_h) {
    RECT rc;
    GetClientRect(app->hwnd, &rc);
    int w = rc.right - rc.left;
    int h = (rc.bottom - rc.top) - top_chrome_h(app) - status_h(app);
    if (w < 1) w = 1;
    if (h < 1) h = 1;
    *out_w = w;
    *out_h = h;
}

static void compute_fit_width_zoom(AppState *app) {
    if (!app->fit_width || !pdf_engine_is_open(app->engine) || app->viewport.page_count <= 0)
        return;
    int vw = 0, vh = 0;
    get_viewport_size(app, &vw, &vh);
    double pad = 28.0 * app->dpi_scale;
    double avail_w = (double)vw - pad;
    if (avail_w < 100.0) avail_w = 100.0;
    double base_w = (double)app->viewport.max_w_pts * (96.0 / 72.0) * app->dpi_scale;
    if (base_w > 1.0) {
        double z = avail_w / base_w;
        if (z < 0.25) z = 0.25;
        if (z > 6.0) z = 6.0;
        app->zoom = z;
    }
}

static void update_scrollbars(AppState *app) {
    int vw = 0, vh = 0;
    get_viewport_size(app, &vw, &vh);
    double ppp = current_px_per_pt(app);

    double total_h = pdf_engine_is_open(app->engine) ? viewport_total_height_px(&app->viewport, ppp) : 0.0;
    double total_w = pdf_engine_is_open(app->engine) ? viewport_max_width_px(&app->viewport, ppp) : 0.0;

    double max_y = total_h > (double)vh ? total_h - (double)vh : 0.0;
    double max_x = total_w > (double)vw ? total_w - (double)vw : 0.0;

    if (app->scroll_y < 0.0) app->scroll_y = 0.0;
    if (app->scroll_y > max_y) app->scroll_y = max_y;
    if (app->scroll_x < 0.0) app->scroll_x = 0.0;
    if (app->scroll_x > max_x) app->scroll_x = max_x;

    /* Scale virtual scroll range into 32-bit int (Win32 SCROLLINFO limit) */
    const double MAX_SI = 100000000.0;
    SCROLLINFO si;
    memset(&si, 0, sizeof(si));
    si.cbSize = sizeof(si);
    si.fMask = SIF_RANGE | SIF_PAGE | SIF_POS;
    if (total_h > MAX_SI && total_h > 0.0) {
        double ratio = MAX_SI / total_h;
        si.nMin = 0;
        si.nMax = (int)MAX_SI;
        si.nPage = (UINT)((double)vh * ratio);
        si.nPos = (int)(app->scroll_y * ratio);
    } else {
        si.nMin = 0;
        si.nMax = (int)ceil(total_h);
        si.nPage = (UINT)vh;
        si.nPos = (int)lround(app->scroll_y);
    }
    SetScrollInfo(app->hwnd, SB_VERT, &si, TRUE);

    si.nMin = 0;
    si.nMax = (int)ceil(total_w);
    si.nPage = (UINT)vw;
    si.nPos = (int)lround(app->scroll_x);
    SetScrollInfo(app->hwnd, SB_HORZ, &si, TRUE);
}

static void invalidate_viewport(AppState *app) {
    RECT rc;
    GetClientRect(app->hwnd, &rc);
    rc.top = top_chrome_h(app);
    rc.bottom -= status_h(app);
    InvalidateRect(app->hwnd, &rc, FALSE);
}

static void invalidate_statusbar(AppState *app) {
    RECT rc;
    GetClientRect(app->hwnd, &rc);
    rc.top = rc.bottom - status_h(app);
    InvalidateRect(app->hwnd, &rc, FALSE);
}

static void sync_page_box(AppState *app) {
    if (!pdf_engine_is_open(app->engine)) return;
    double ppp = current_px_per_pt(app);
    int32_t cur = viewport_page_at_y_pts(&app->viewport, (float)((app->scroll_y + 20.0) / ppp));
    if (cur != app->last_displayed_page) {
        app->last_displayed_page = cur;
        wchar_t buf[32];
        swprintf(buf, 32, L"%d", cur + 1);
        SetWindowTextW(app->edit_page, buf);
    }
}

static void update_search_label(AppState *app) {
    int32_t total = search_client_match_count(app->search);
    bool running = search_client_is_running(app->search);
    wchar_t buf[64];
    if (running) {
        int32_t done = search_client_pages_done(app->search);
        if (total > 0)
            swprintf(buf, 64, L"%d / %d+ (p.%d)", app->active_match + 1, total, done);
        else
            swprintf(buf, 64, L"Buscando... p.%d", done);
    } else if (total == 0) {
        wcscpy_s(buf, 64, L"0 / 0");
    } else {
        swprintf(buf, 64, L"%d / %d", app->active_match + 1, total);
    }
    SetWindowTextW(app->lbl_match, buf);
}

static void layout_controls(AppState *app) {
    RECT rc;
    GetClientRect(app->hwnd, &rc);
    int w = rc.right - rc.left;
    int th = spx(app, TOOLBAR_H);
    int sh = spx(app, SEARCHBAR_H);
    int pad = spx(app, 6);
    int bh = spx(app, 26);
    int by = (th - bh) / 2;

    int x = pad;
    MoveWindow(app->btn_open, x, by, spx(app, 64), bh, TRUE); x += spx(app, 70);
    MoveWindow(app->btn_zoom_out, x, by, spx(app, 28), bh, TRUE); x += spx(app, 32);
    MoveWindow(app->btn_zoom_in, x, by, spx(app, 28), bh, TRUE); x += spx(app, 32);
    MoveWindow(app->btn_fit_width, x, by, spx(app, 86), bh, TRUE); x += spx(app, 96);
    MoveWindow(app->edit_page, x, by + 1, spx(app, 54), bh - 2, TRUE); x += spx(app, 58);
    MoveWindow(app->lbl_total, x, by + spx(app, 4), spx(app, 66), bh - 4, TRUE);

    int rx = w - pad;
    rx -= spx(app, 72); MoveWindow(app->btn_search, rx, by, spx(app, 72), bh, TRUE);
    rx -= spx(app, 84); MoveWindow(app->btn_theme, rx, by, spx(app, 78), bh, TRUE);

    int sw_cmd = app->search_bar_visible ? SW_SHOW : SW_HIDE;
    int sy = th + (sh - bh) / 2;
    int sx = pad;
    MoveWindow(app->edit_search, sx, sy + 1, spx(app, 220), bh - 2, TRUE); sx += spx(app, 226);
    MoveWindow(app->btn_prev_match, sx, sy, spx(app, 28), bh, TRUE); sx += spx(app, 32);
    MoveWindow(app->btn_next_match, sx, sy, spx(app, 28), bh, TRUE); sx += spx(app, 34);
    MoveWindow(app->lbl_match, sx, sy + spx(app, 4), spx(app, 140), bh - 4, TRUE); sx += spx(app, 146);
    MoveWindow(app->btn_close_search, sx, sy, spx(app, 28), bh, TRUE);

    ShowWindow(app->edit_search, sw_cmd);
    ShowWindow(app->btn_prev_match, sw_cmd);
    ShowWindow(app->btn_next_match, sw_cmd);
    ShowWindow(app->lbl_match, sw_cmd);
    ShowWindow(app->btn_close_search, sw_cmd);
}

static void scroll_to_page(AppState *app, int32_t page_index) {
    if (!pdf_engine_is_open(app->engine)) return;
    if (page_index < 0) page_index = 0;
    if (page_index >= app->viewport.page_count) page_index = app->viewport.page_count - 1;
    double ppp = current_px_per_pt(app);
    app->scroll_y = viewport_get_page_y_px(&app->viewport, page_index, ppp) - 8.0 * app->dpi_scale;
    update_scrollbars(app);
    sync_page_box(app);
    invalidate_viewport(app);
    invalidate_statusbar(app);
}

static void jump_to_match(AppState *app, int32_t index) {
    int32_t count = 0;
    const SearchMatch *matches = search_client_lock_matches(app->search, &count);
    if (count > 0 && matches) {
        if (index < 0) index = count - 1;
        if (index >= count) index = 0;
        SearchMatch m = matches[index];
        search_client_unlock_matches(app->search);

        app->active_match = index;
        double ppp = current_px_per_pt(app);
        int vw = 0, vh = 0;
        get_viewport_size(app, &vw, &vh);
        double page_y = viewport_get_page_y_px(&app->viewport, m.page_index, ppp);
        app->scroll_y = page_y + (double)m.y0 * ppp - (double)vh * 0.35;
        update_scrollbars(app);
        sync_page_box(app);
        update_search_label(app);
        invalidate_viewport(app);
        invalidate_statusbar(app);
    } else {
        search_client_unlock_matches(app->search);
    }
}

static void open_pdf_path(AppState *app, const wchar_t *path_w) {
    search_client_clear(app->search);
    app->active_match = -1;
    app->jumped_to_first_match = false;
    SetWindowTextW(app->lbl_match, L"");

    int32_t page_count = 0;
    float p0w = 612.0f, p0h = 792.0f;
    wchar_t err[256] = {0};
    if (!pdf_engine_open(app->engine, path_w, &page_count, &p0w, &p0h, err, 256)) {
        MessageBoxW(app->hwnd, err[0] ? err : L"No se pudo abrir el archivo PDF.", NIRO_APP_NAME, MB_OK | MB_ICONWARNING);
        return;
    }

    viewport_free(&app->viewport);
    viewport_init(&app->viewport, page_count, p0w, p0h);

    app->scroll_x = 0.0;
    app->scroll_y = 0.0;
    app->last_displayed_page = -1;
    compute_fit_width_zoom(app);
    update_scrollbars(app);
    sync_page_box(app);

    wchar_t total_buf[32];
    swprintf(total_buf, 32, L"/ %d", page_count);
    SetWindowTextW(app->lbl_total, total_buf);

    const wchar_t *fname = wcsrchr(path_w, L'\\');
    fname = fname ? fname + 1 : path_w;
    wchar_t title[MAX_PATH + 64];
    swprintf(title, MAX_PATH + 64, L"%s — %s", fname, NIRO_APP_NAME);
    SetWindowTextW(app->hwnd, title);

    invalidate_viewport(app);
    invalidate_statusbar(app);
}

static void prompt_open_pdf(AppState *app) {
    wchar_t file_buf[MAX_PATH * 2] = {0};
    OPENFILENAMEW ofn;
    memset(&ofn, 0, sizeof(ofn));
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = app->hwnd;
    ofn.lpstrFilter = L"Documentos PDF (*.pdf)\0*.pdf\0Todos los archivos (*.*)\0*.*\0";
    ofn.lpstrFile = file_buf;
    ofn.nMaxFile = MAX_PATH * 2;
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST;
    if (GetOpenFileNameW(&ofn)) {
        open_pdf_path(app, file_buf);
    }
}

static void toggle_search_bar(AppState *app, bool show) {
    app->search_bar_visible = show;
    layout_controls(app);
    if (show) {
        SetFocus(app->edit_search);
        SendMessageW(app->edit_search, EM_SETSEL, 0, -1);
    } else {
        search_client_clear(app->search);
        app->active_match = -1;
        app->jumped_to_first_match = false;
        SetWindowTextW(app->lbl_match, L"");
        SetFocus(app->hwnd);
    }
    compute_fit_width_zoom(app);
    update_scrollbars(app);
    invalidate_viewport(app);
    invalidate_statusbar(app);
}

static void execute_search(AppState *app) {
    if (!pdf_engine_is_open(app->engine)) return;
    wchar_t q[256] = {0};
    GetWindowTextW(app->edit_search, q, 256);
    if (!q[0]) {
        search_client_clear(app->search);
        app->active_match = -1;
        SetWindowTextW(app->lbl_match, L"");
        invalidate_viewport(app);
        return;
    }

    double ppp = current_px_per_pt(app);
    int32_t cur_page = viewport_page_at_y_pts(&app->viewport, (float)((app->scroll_y + 20.0) / ppp));
    app->active_match = 0;
    app->jumped_to_first_match = false;
    search_client_start(app->search, pdf_engine_path(app->engine), q, cur_page, false);
    update_search_label(app);
}

static void cycle_theme(AppState *app) {
    app->theme = (ReadingTheme)(((int)app->theme + 1) % 3);
    wchar_t label[32];
    swprintf(label, 32, L"%s", niro_theme_name(app->theme));
    SetWindowTextW(app->btn_theme, label);
    invalidate_viewport(app);
    invalidate_statusbar(app);
}

static void paint_statusbar(AppState *app, HDC hdc) {
    RECT rc;
    GetClientRect(app->hwnd, &rc);
    rc.top = rc.bottom - status_h(app);

    HBRUSH bg = CreateSolidBrush(app->theme == THEME_DARK ? RGB(0x1E, 0x20, 0x26) : RGB(0xF3, 0xF4, 0xF6));
    FillRect(hdc, &rc, bg);
    DeleteObject(bg);

    HPEN pen = CreatePen(PS_SOLID, 1, app->theme == THEME_DARK ? RGB(0x32, 0x36, 0x40) : RGB(0xD1, 0xD5, 0xDB));
    HPEN old_pen = (HPEN)SelectObject(hdc, pen);
    MoveToEx(hdc, rc.left, rc.top, NULL);
    LineTo(hdc, rc.right, rc.top);
    SelectObject(hdc, old_pen);
    DeleteObject(pen);

    size_t ws_kb = 0, priv_kb = 0;
    niro_get_process_memory_kb(&ws_kb, &priv_kb);

    wchar_t status[256];
    if (pdf_engine_is_open(app->engine)) {
        swprintf(status, 256,
            L"  Pág %d / %d  |  Zoom %.0f%%  |  %s  |  RAM: %.1f MB (Priv %.1f MB)  |  Store: 2 MB  |  %s",
            app->last_displayed_page >= 0 ? app->last_displayed_page + 1 : 1,
            app->viewport.page_count,
            app->zoom * 100.0,
            niro_theme_name(app->theme),
            (double)ws_kb / 1024.0,
            (double)priv_kb / 1024.0,
            search_client_is_running(app->search) ? L"Buscando (worker)..." : L"Listo");
    } else {
        swprintf(status, 256,
            L"  Listo — Ctrl+O o arrastra un PDF  |  RAM: %.1f MB (Priv %.1f MB)",
            (double)ws_kb / 1024.0,
            (double)priv_kb / 1024.0);
    }

    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, app->theme == THEME_DARK ? RGB(0xD1, 0xD5, 0xDB) : RGB(0x37, 0x41, 0x51));
    HFONT old_font = (HFONT)SelectObject(hdc, app->ui_font);
    DrawTextW(hdc, status, -1, &rc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
    SelectObject(hdc, old_font);
}

static LRESULT CALLBACK MainWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    AppState *app = g_app;
    if (!app) return DefWindowProcW(hwnd, msg, wParam, lParam);

    switch (msg) {
        case WM_CREATE: {
            app->hwnd = hwnd;
            HMODULE user32 = GetModuleHandleW(L"user32.dll");
            UINT dpi = 96;
            if (user32) {
                typedef UINT(WINAPI *GetDpiFn)(HWND);
                GetDpiFn fn = (GetDpiFn)GetProcAddress(user32, "GetDpiForWindow");
                if (fn) dpi = fn(hwnd);
            }
            app->dpi_scale = (double)dpi / 96.0;
            app->zoom = 1.0;
            app->fit_width = true;
            app->theme = THEME_LIGHT;
            app->active_match = -1;
            app->last_displayed_page = -1;

            app->ui_font = CreateFontW(
                -spx(app, 12), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                DEFAULT_PITCH | FF_SWISS, L"Segoe UI");

            app->btn_open = CreateWindowW(L"BUTTON", L"Abrir", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, 0, 0, 10, 10, hwnd, (HMENU)IDC_BTN_OPEN, NULL, NULL);
            app->btn_zoom_out = CreateWindowW(L"BUTTON", L"-", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, 0, 0, 10, 10, hwnd, (HMENU)IDC_BTN_ZOOM_OUT, NULL, NULL);
            app->btn_zoom_in = CreateWindowW(L"BUTTON", L"+", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, 0, 0, 10, 10, hwnd, (HMENU)IDC_BTN_ZOOM_IN, NULL, NULL);
            app->btn_fit_width = CreateWindowW(L"BUTTON", L"Ajustar ancho", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, 0, 0, 10, 10, hwnd, (HMENU)IDC_BTN_FIT_WIDTH, NULL, NULL);
            app->edit_page = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"0", WS_CHILD | WS_VISIBLE | ES_NUMBER | ES_CENTER, 0, 0, 10, 10, hwnd, (HMENU)IDC_EDIT_PAGE, NULL, NULL);
            app->lbl_total = CreateWindowW(L"STATIC", L"/ 0", WS_CHILD | WS_VISIBLE | SS_LEFT, 0, 0, 10, 10, hwnd, (HMENU)IDC_STATIC_TOTAL, NULL, NULL);
            app->btn_theme = CreateWindowW(L"BUTTON", L"Claro", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, 0, 0, 10, 10, hwnd, (HMENU)IDC_BTN_THEME, NULL, NULL);
            app->btn_search = CreateWindowW(L"BUTTON", L"Buscar", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, 0, 0, 10, 10, hwnd, (HMENU)IDC_BTN_SEARCH, NULL, NULL);

            app->edit_search = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"", WS_CHILD | ES_AUTOHSCROLL, 0, 0, 10, 10, hwnd, (HMENU)IDC_EDIT_SEARCH, NULL, NULL);
            app->btn_prev_match = CreateWindowW(L"BUTTON", L"<", WS_CHILD | BS_PUSHBUTTON, 0, 0, 10, 10, hwnd, (HMENU)IDC_BTN_PREV_MATCH, NULL, NULL);
            app->btn_next_match = CreateWindowW(L"BUTTON", L">", WS_CHILD | BS_PUSHBUTTON, 0, 0, 10, 10, hwnd, (HMENU)IDC_BTN_NEXT_MATCH, NULL, NULL);
            app->lbl_match = CreateWindowW(L"STATIC", L"", WS_CHILD | SS_LEFT, 0, 0, 10, 10, hwnd, (HMENU)IDC_STATIC_MATCH, NULL, NULL);
            app->btn_close_search = CreateWindowW(L"BUTTON", L"X", WS_CHILD | BS_PUSHBUTTON, 0, 0, 10, 10, hwnd, (HMENU)IDC_BTN_CLOSE_SCH, NULL, NULL);

            HWND ctrls[] = {
                app->btn_open, app->btn_zoom_out, app->btn_zoom_in, app->btn_fit_width,
                app->edit_page, app->lbl_total, app->btn_theme, app->btn_search,
                app->edit_search, app->btn_prev_match, app->btn_next_match, app->lbl_match, app->btn_close_search
            };
            for (size_t i = 0; i < sizeof(ctrls) / sizeof(ctrls[0]); i++) {
                SendMessageW(ctrls[i], WM_SETFONT, (WPARAM)app->ui_font, TRUE);
            }

            app->engine = pdf_engine_create(NIRO_MUPDF_STORE_BYTES);
            app->search = search_client_create(hwnd);

            DragAcceptFiles(hwnd, TRUE);
            SetTimer(hwnd, IDT_STATUS_MEM, 500, NULL);
            layout_controls(app);
            return 0;
        }

        case WM_SIZE:
            layout_controls(app);
            compute_fit_width_zoom(app);
            update_scrollbars(app);
            invalidate_viewport(app);
            invalidate_statusbar(app);
            return 0;

        case WM_ERASEBKGND:
            return 1; /* zero flicker with banded DIBSection blitting */

        case WM_PAINT: {
            PAINTSTRUCT ps;
            HDC hdc = BeginPaint(hwnd, &ps);

            RECT rc;
            GetClientRect(hwnd, &rc);
            int top_h = top_chrome_h(app);
            RECT chrome_rc = { 0, 0, rc.right, top_h };
            HBRUSH chrome_br = CreateSolidBrush(RGB(0xF3, 0xF4, 0xF6));
            FillRect(hdc, &chrome_rc, chrome_br);
            DeleteObject(chrome_br);

            int vw = 0, vh = 0;
            get_viewport_size(app, &vw, &vh);

            int32_t m_count = 0;
            const SearchMatch *matches = search_client_lock_matches(app->search, &m_count);
            pdf_engine_paint_viewport(
                app->engine,
                hdc,
                top_h,
                vw,
                vh,
                &app->viewport,
                app->scroll_x,
                app->scroll_y,
                current_px_per_pt(app),
                app->theme,
                app->is_thumb_tracking,
                matches,
                m_count,
                app->active_match);
            search_client_unlock_matches(app->search);

            paint_statusbar(app, hdc);
            EndPaint(hwnd, &ps);
            return 0;
        }

        case WM_VSCROLL: {
            if (!pdf_engine_is_open(app->engine)) return 0;
            int vw = 0, vh = 0;
            get_viewport_size(app, &vw, &vh);
            double ppp = current_px_per_pt(app);
            double total_h = viewport_total_height_px(&app->viewport, ppp);
            const double MAX_SI = 100000000.0;

            SCROLLINFO si;
            memset(&si, 0, sizeof(si));
            si.cbSize = sizeof(si);
            si.fMask = SIF_ALL;
            GetScrollInfo(hwnd, SB_VERT, &si);

            int code = LOWORD(wParam);
            double new_y = app->scroll_y;
            switch (code) {
                case SB_LINEUP:      new_y -= 60.0 * app->dpi_scale; break;
                case SB_LINEDOWN:    new_y += 60.0 * app->dpi_scale; break;
                case SB_PAGEUP:      new_y -= (double)vh * 0.9; break;
                case SB_PAGEDOWN:    new_y += (double)vh * 0.9; break;
                case SB_TOP:         new_y = 0.0; break;
                case SB_BOTTOM:      new_y = total_h; break;
                case SB_THUMBTRACK:
                    new_y = (total_h > MAX_SI) ? ((double)si.nTrackPos * (total_h / MAX_SI)) : (double)si.nTrackPos;
                    app->is_thumb_tracking = true;
                    KillTimer(hwnd, IDT_DEFERRED_PAINT);
                    SetTimer(hwnd, IDT_DEFERRED_PAINT, 45, NULL);
                    break;
                case SB_THUMBPOSITION:
                case SB_ENDSCROLL:
                    if (app->is_thumb_tracking) {
                        app->is_thumb_tracking = false;
                        KillTimer(hwnd, IDT_DEFERRED_PAINT);
                        invalidate_viewport(app);
                    }
                    break;
                default:
                    return 0;
            }
            app->scroll_y = new_y;
            update_scrollbars(app);
            sync_page_box(app);
            invalidate_viewport(app);
            invalidate_statusbar(app);
            return 0;
        }

        case WM_HSCROLL: {
            if (!pdf_engine_is_open(app->engine)) return 0;
            int vw = 0, vh = 0;
            get_viewport_size(app, &vw, &vh);
            SCROLLINFO si;
            memset(&si, 0, sizeof(si));
            si.cbSize = sizeof(si);
            si.fMask = SIF_ALL;
            GetScrollInfo(hwnd, SB_HORZ, &si);
            double new_x = app->scroll_x;
            switch (LOWORD(wParam)) {
                case SB_LINELEFT:    new_x -= 48.0 * app->dpi_scale; break;
                case SB_LINERIGHT:   new_x += 48.0 * app->dpi_scale; break;
                case SB_PAGELEFT:    new_x -= (double)vw * 0.8; break;
                case SB_PAGERIGHT:   new_x += (double)vw * 0.8; break;
                case SB_THUMBTRACK:
                case SB_THUMBPOSITION: new_x = (double)si.nTrackPos; break;
                default: return 0;
            }
            app->scroll_x = new_x;
            update_scrollbars(app);
            invalidate_viewport(app);
            return 0;
        }

        case WM_MOUSEWHEEL: {
            if (!pdf_engine_is_open(app->engine)) return 0;
            short delta = GET_WHEEL_DELTA_WPARAM(wParam);
            if (GET_KEYSTATE_WPARAM(wParam) & MK_CONTROL) {
                app->fit_width = false;
                double old_ppp = current_px_per_pt(app);
                double factor = delta > 0 ? 1.15 : (1.0 / 1.15);
                app->zoom *= factor;
                if (app->zoom < 0.25) app->zoom = 0.25;
                if (app->zoom > 6.0) app->zoom = 6.0;
                double new_ppp = current_px_per_pt(app);
                if (old_ppp > 0.0) app->scroll_y *= (new_ppp / old_ppp);
                update_scrollbars(app);
                invalidate_viewport(app);
                invalidate_statusbar(app);
                return 0;
            }
            app->scroll_y -= (double)delta * 0.9 * app->dpi_scale;
            update_scrollbars(app);
            sync_page_box(app);
            invalidate_viewport(app);
            invalidate_statusbar(app);
            return 0;
        }

        case WM_TIMER:
            if (wParam == IDT_DEFERRED_PAINT) {
                KillTimer(hwnd, IDT_DEFERRED_PAINT);
                app->is_thumb_tracking = false;
                invalidate_viewport(app);
            } else if (wParam == IDT_STATUS_MEM) {
                invalidate_statusbar(app);
            }
            return 0;

        case WM_COMMAND: {
            int id = LOWORD(wParam);
            switch (id) {
                case IDC_BTN_OPEN: prompt_open_pdf(app); break;
                case IDC_BTN_ZOOM_OUT:
                    app->fit_width = false;
                    app->zoom = fmax(0.25, app->zoom / 1.15);
                    update_scrollbars(app);
                    invalidate_viewport(app);
                    invalidate_statusbar(app);
                    break;
                case IDC_BTN_ZOOM_IN:
                    app->fit_width = false;
                    app->zoom = fmin(6.0, app->zoom * 1.15);
                    update_scrollbars(app);
                    invalidate_viewport(app);
                    invalidate_statusbar(app);
                    break;
                case IDC_BTN_FIT_WIDTH:
                    app->fit_width = true;
                    compute_fit_width_zoom(app);
                    update_scrollbars(app);
                    invalidate_viewport(app);
                    invalidate_statusbar(app);
                    break;
                case IDC_BTN_THEME: cycle_theme(app); break;
                case IDC_BTN_SEARCH: toggle_search_bar(app, !app->search_bar_visible); break;
                case IDC_BTN_CLOSE_SCH: toggle_search_bar(app, false); break;
                case IDC_BTN_PREV_MATCH: jump_to_match(app, app->active_match - 1); break;
                case IDC_BTN_NEXT_MATCH: jump_to_match(app, app->active_match + 1); break;
            }
            return 0;
        }

        case WM_DROPFILES: {
            HDROP drop = (HDROP)wParam;
            wchar_t path[MAX_PATH * 2];
            if (DragQueryFileW(drop, 0, path, MAX_PATH * 2) > 0) {
                open_pdf_path(app, path);
            }
            DragFinish(drop);
            return 0;
        }

        case WM_APP_SEARCH_PROGRESS:
            update_search_label(app);
            if (!app->jumped_to_first_match && search_client_match_count(app->search) > 0) {
                app->jumped_to_first_match = true;
                jump_to_match(app, 0);
            }
            return 0;

        case WM_APP_SEARCH_DONE:
            update_search_label(app);
            if (!app->jumped_to_first_match && search_client_match_count(app->search) > 0) {
                app->jumped_to_first_match = true;
                jump_to_match(app, 0);
            }
            invalidate_statusbar(app);
            invalidate_viewport(app);
            return 0;

        case WM_DESTROY:
            KillTimer(hwnd, IDT_DEFERRED_PAINT);
            KillTimer(hwnd, IDT_STATUS_MEM);
            search_client_destroy(app->search);
            app->search = NULL;
            pdf_engine_destroy(app->engine);
            app->engine = NULL;
            viewport_free(&app->viewport);
            if (app->ui_font) { DeleteObject(app->ui_font); app->ui_font = NULL; }
            PostQuitMessage(0);
            return 0;
    }

    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

/* --- Reproducible headless benchmark (--bench <pdf> <query> [out_file]) --- */
static int run_benchmark(const wchar_t *pdf_path, const wchar_t *query_w, const wchar_t *out_path) {
    HANDLE h_file = INVALID_HANDLE_VALUE;
    if (out_path && *out_path) {
        h_file = CreateFileW(out_path, GENERIC_WRITE, FILE_SHARE_READ, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    }
    AttachConsole(ATTACH_PARENT_PROCESS);
    HANDLE h_out = GetStdHandle(STD_OUTPUT_HANDLE);
    char line[512];
    DWORD wr = 0;

#define BENCH_LOG(...) do { \
    int _n = snprintf(line, sizeof(line), __VA_ARGS__); \
    if (_n > 0) { \
        if (h_file != INVALID_HANDLE_VALUE) WriteFile(h_file, line, (DWORD)_n, &wr, NULL); \
        else if (h_out && h_out != INVALID_HANDLE_VALUE) WriteFile(h_out, line, (DWORD)_n, &wr, NULL); \
    } \
} while (0)

    size_t ws0 = 0, priv0 = 0;
    niro_get_process_memory_kb(&ws0, &priv0);

    PdfEngineState *eng = pdf_engine_create(NIRO_MUPDF_STORE_BYTES);
    if (!eng) { BENCH_LOG("ERROR: pdf_engine_create failed\n"); return 1; }

    double t0 = niro_now_ms();
    int32_t page_count = 0;
    float p0w = 0, p0h = 0;
    wchar_t err[256] = {0};
    if (!pdf_engine_open(eng, pdf_path, &page_count, &p0w, &p0h, err, 256)) {
        BENCH_LOG("ERROR: open failed\n");
        pdf_engine_destroy(eng);
        return 1;
    }
    ViewportLayout vp;
    viewport_init(&vp, page_count, p0w, p0h);
    double open_ms = niro_now_ms() - t0;

    size_t ws_open = 0, priv_open = 0;
    niro_get_process_memory_kb(&ws_open, &priv_open);

    /* Render page 0 and page 2500 (if available) via banded 128px DIBSection into offscreen DC */
    HDC screen_dc = GetDC(NULL);
    int view_w = 1024, view_h = 768;
    HDC mem_dc = CreateCompatibleDC(screen_dc);
    HBITMAP mem_bmp = CreateCompatibleBitmap(screen_dc, view_w, view_h);
    SelectObject(mem_dc, mem_bmp);

    double ppp = 96.0 / 72.0;
    double r0_start = niro_now_ms();
    pdf_engine_paint_viewport(eng, mem_dc, 0, view_w, view_h, &vp, 0.0, 0.0, ppp, THEME_LIGHT, false, NULL, 0, -1);
    double r0_ms = niro_now_ms() - r0_start;

    size_t ws_p0 = 0, priv_p0 = 0;
    niro_get_process_memory_kb(&ws_p0, &priv_p0);

    int32_t deep_page = page_count > 2500 ? 2500 : page_count - 1;
    double deep_y = viewport_get_page_y_px(&vp, deep_page, ppp);
    double r1_start = niro_now_ms();
    pdf_engine_paint_viewport(eng, mem_dc, 0, view_w, view_h, &vp, 0.0, deep_y, ppp, THEME_LIGHT, false, NULL, 0, -1);
    double r1_ms = niro_now_ms() - r1_start;

    double rdark_start = niro_now_ms();
    pdf_engine_paint_viewport(eng, mem_dc, 0, view_w, view_h, &vp, 0.0, deep_y, ppp, THEME_DARK, false, NULL, 0, -1);
    double rdark_ms = niro_now_ms() - rdark_start;

    pdf_engine_trim_memory(eng);
    size_t ws_idle = 0, priv_idle = 0;
    niro_get_process_memory_kb(&ws_idle, &priv_idle);

    /* Launch ephemeral search worker */
    SearchClient *sc = search_client_create(NULL);
    search_client_start(sc, pdf_path, query_w, 0, false);

    size_t peak_ui_ws = ws_idle, peak_ui_priv = priv_idle;
    while (search_client_is_running(sc)) {
        size_t wu = 0, pu = 0;
        niro_get_process_memory_kb(&wu, &pu);
        if (wu > peak_ui_ws) peak_ui_ws = wu;
        if (pu > peak_ui_priv) peak_ui_priv = pu;
        Sleep(20);
    }
    search_client_wait(sc);

    int32_t matches = search_client_match_count(sc);
    double first_ms = search_client_first_match_ms(sc);
    double total_ms = search_client_total_ms(sc);
    size_t wkr_ws = 0, wkr_priv = 0;
    search_client_peak_worker_mem_kb(sc, &wkr_ws, &wkr_priv);

    Sleep(300);
    pdf_engine_trim_memory(eng);
    size_t ws_after = 0, priv_after = 0;
    niro_get_process_memory_kb(&ws_after, &priv_after);

    BENCH_LOG("=== NIROPDF C NATIVE BENCHMARK (MuPDF 1.28.7 stripped, 2 MB store, 128px bands) ===\n");
    BENCH_LOG("Pages:              %d\n", page_count);
    BENCH_LOG("Open time:          %.2f ms\n", open_ms);
    BENCH_LOG("Render p.1 (Light): %.2f ms\n", r0_ms);
    BENCH_LOG("Render p.%d (Light): %.2f ms\n", deep_page + 1, r1_ms);
    BENCH_LOG("Render p.%d (Dark):  %.2f ms\n", deep_page + 1, rdark_ms);
    BENCH_LOG("Startup RAM:        WS %.2f MB | Private %.2f MB\n", ws0 / 1024.0, priv0 / 1024.0);
    BENCH_LOG("After Open RAM:     WS %.2f MB | Private %.2f MB\n", ws_open / 1024.0, priv_open / 1024.0);
    BENCH_LOG("After Render p.1:   WS %.2f MB | Private %.2f MB\n", ws_p0 / 1024.0, priv_p0 / 1024.0);
    BENCH_LOG("Idle RAM (trimmed): WS %.2f MB | Private %.2f MB\n", ws_idle / 1024.0, priv_idle / 1024.0);
    BENCH_LOG("Search matches:     %d\n", matches);
    BENCH_LOG("Search 1st match:   %.2f ms\n", first_ms);
    BENCH_LOG("Search total time:  %.2f ms\n", total_ms);
    BENCH_LOG("UI Peak (search):   WS %.2f MB | Private %.2f MB\n", peak_ui_ws / 1024.0, peak_ui_priv / 1024.0);
    BENCH_LOG("Worker Peak:        WS %.2f MB | Private %.2f MB\n", wkr_ws / 1024.0, wkr_priv / 1024.0);
    BENCH_LOG("UI After Search:    WS %.2f MB | Private %.2f MB\n", ws_after / 1024.0, priv_after / 1024.0);
    BENCH_LOG("Matches array RAM:  %.2f KB (%d x 20 bytes)\n", (matches * 20.0) / 1024.0, matches);
    BENCH_LOG("Viewport array RAM: %.2f KB (%d x 12 bytes)\n", (page_count * 12.0) / 1024.0, page_count);

    search_client_destroy(sc);
    DeleteObject(mem_bmp);
    DeleteDC(mem_dc);
    ReleaseDC(NULL, screen_dc);
    viewport_free(&vp);
    pdf_engine_destroy(eng);
    if (h_file != INVALID_HANDLE_VALUE) CloseHandle(h_file);
#undef BENCH_LOG
    return 0;
}

int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE hPrevInstance, LPWSTR lpCmdLine, int nCmdShow) {
    (void)hPrevInstance;
    (void)lpCmdLine;

    int argc = 0;
    wchar_t **argv = CommandLineToArgvW(GetCommandLineW(), &argc);

    if (argv && argc >= 2 && wcscmp(argv[1], L"--search-worker") == 0) {
        int code = run_search_worker(argc, argv);
        LocalFree(argv);
        return code;
    }

    if (argv && argc >= 4 && wcscmp(argv[1], L"--bench") == 0) {
        const wchar_t *out_file = argc >= 5 ? argv[4] : NULL;
        int code = run_benchmark(argv[2], argv[3], out_file);
        LocalFree(argv);
        return code;
    }

    enable_dpi_awareness();

    AppState app;
    memset(&app, 0, sizeof(app));
    g_app = &app;

    WNDCLASSEXW wc;
    memset(&wc, 0, sizeof(wc));
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = MainWndProc;
    wc.hInstance = hInstance;
    wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
    wc.hbrBackground = NULL;
    wc.lpszClassName = L"NiroPdfNativeWnd";
    RegisterClassExW(&wc);

    HWND hwnd = CreateWindowExW(
        0,
        L"NiroPdfNativeWnd",
        NIRO_APP_NAME,
        WS_OVERLAPPEDWINDOW,
        CW_USEDEFAULT, CW_USEDEFAULT, 1080, 760,
        NULL, NULL, hInstance, NULL);

    if (!hwnd) {
        if (argv) LocalFree(argv);
        return 1;
    }

    ShowWindow(hwnd, nCmdShow);
    UpdateWindow(hwnd);

    if (argv && argc >= 2 && GetFileAttributesW(argv[1]) != INVALID_FILE_ATTRIBUTES) {
        open_pdf_path(&app, argv[1]);
    }
    if (argv) LocalFree(argv);

    MSG msg;
    while (GetMessageW(&msg, NULL, 0, 0) > 0) {
        if (msg.message == WM_KEYDOWN) {
            bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
            bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
            HWND focus = GetFocus();

            if (ctrl && msg.wParam == 'O') { prompt_open_pdf(&app); continue; }
            if (ctrl && msg.wParam == 'F') { toggle_search_bar(&app, true); continue; }
            if (ctrl && msg.wParam == 'T') { cycle_theme(&app); continue; }

            if (msg.wParam == VK_ESCAPE && app.search_bar_visible) {
                toggle_search_bar(&app, false);
                continue;
            }
            if (msg.wParam == VK_RETURN && focus == app.edit_page) {
                wchar_t buf[32] = {0};
                GetWindowTextW(app.edit_page, buf, 32);
                int p = _wtoi(buf);
                if (p >= 1) scroll_to_page(&app, p - 1);
                SetFocus(hwnd);
                continue;
            }
            if (msg.wParam == VK_RETURN && focus == app.edit_search) {
                if (search_client_match_count(app.search) > 0 && !search_client_is_running(app.search)) {
                    jump_to_match(&app, app.active_match + (shift ? -1 : 1));
                } else {
                    execute_search(&app);
                }
                continue;
            }
            if (focus != app.edit_page && focus != app.edit_search) {
                if (msg.wParam == VK_NEXT || msg.wParam == VK_SPACE) {
                    SendMessageW(hwnd, WM_VSCROLL, SB_PAGEDOWN, 0);
                    continue;
                }
                if (msg.wParam == VK_PRIOR) {
                    SendMessageW(hwnd, WM_VSCROLL, SB_PAGEUP, 0);
                    continue;
                }
                if (msg.wParam == VK_HOME) { SendMessageW(hwnd, WM_VSCROLL, SB_TOP, 0); continue; }
                if (msg.wParam == VK_END)  { SendMessageW(hwnd, WM_VSCROLL, SB_BOTTOM, 0); continue; }
            }
        }
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    return (int)msg.wParam;
}
