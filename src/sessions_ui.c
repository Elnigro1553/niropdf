#include "sessions_ui.h"
#include <commdlg.h>

#define IDC_SD_NAME   4001
#define IDC_SD_FILE   4002
#define IDC_SD_BROWSE 4003
#define IDC_SD_CLEAR  4004
#define IDC_SD_MINS   4005

typedef struct SessionDlgState {
    HWND hwnd, ed_name, ed_file, ed_mins;
    ReadingTheme theme;
    HBRUSH bg_br, in_br;
    bool accepted;
    bool done;
    ReadingSessionPlan result;
} SessionDlgState;

static void sd_apply_dwm(HWND hwnd, ReadingTheme theme) {
    HMODULE dwm = LoadLibraryW(L"dwmapi.dll");
    if (!dwm) return;
    typedef HRESULT(WINAPI *DwmSetAttrFn)(HWND, DWORD, LPCVOID, DWORD);
    DwmSetAttrFn fn = (DwmSetAttrFn)GetProcAddress(dwm, "DwmSetWindowAttribute");
    if (fn) {
        ThemePalette pal = niro_get_palette(theme);
        BOOL dark = (theme == THEME_DARK) ? TRUE : FALSE;
        COLORREF cap = pal.surface_bg, txt = pal.text_primary;
        fn(hwnd, 20, &dark, sizeof(dark));
        fn(hwnd, 35, &cap, sizeof(cap));
        fn(hwnd, 36, &txt, sizeof(txt));
    }
    FreeLibrary(dwm);
}

static LRESULT CALLBACK SessionDlgProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    SessionDlgState *st = (SessionDlgState *)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    if (msg == WM_NCCREATE) {
        st = (SessionDlgState *)((CREATESTRUCTW *)lParam)->lpCreateParams;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)st);
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }
    if (!st) return DefWindowProcW(hwnd, msg, wParam, lParam);

    switch (msg) {
        case WM_ERASEBKGND: {
            RECT rc; GetClientRect(hwnd, &rc);
            FillRect((HDC)wParam, &rc, st->bg_br);
            return 1;
        }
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
        case WM_COMMAND: {
            int id = LOWORD(wParam);
            if (id == IDC_SD_BROWSE) {
                wchar_t fb[MAX_PATH * 2] = {0};
                OPENFILENAMEW ofn; memset(&ofn, 0, sizeof(ofn));
                ofn.lStructSize = sizeof(ofn);
                ofn.hwndOwner = hwnd;
                ofn.lpstrFilter = L"Documentos PDF (*.pdf)\0*.pdf\0Todos los archivos (*.*)\0*.*\0";
                ofn.lpstrFile = fb;
                ofn.nMaxFile = MAX_PATH * 2;
                ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST;
                if (GetOpenFileNameW(&ofn)) SetWindowTextW(st->ed_file, fb);
                return 0;
            } else if (id == IDC_SD_CLEAR) {
                SetWindowTextW(st->ed_file, L"");
                return 0;
            } else if (id == IDOK) {
                GetWindowTextW(st->ed_name, st->result.name, 128);
                GetWindowTextW(st->ed_file, st->result.file_path, MAX_PATH * 2);
                wchar_t mbuf[16] = {0};
                GetWindowTextW(st->ed_mins, mbuf, 16);
                int mins = _wtoi(mbuf);
                if (mins < 1) mins = 30;
                if (mins > 1440) mins = 1440;
                st->result.target_minutes = mins;
                if (!st->result.name[0]) {
                    MessageBoxW(hwnd, L"Escribe un nombre para la sesión.", L"NiroPDF", MB_OK | MB_ICONINFORMATION);
                    SetFocus(st->ed_name);
                    return 0;
                }
                st->accepted = true;
                st->done = true;
                DestroyWindow(hwnd);
                return 0;
            } else if (id == IDCANCEL) {
                st->accepted = false;
                st->done = true;
                DestroyWindow(hwnd);
                return 0;
            }
            break;
        }
        case WM_CLOSE:
            st->done = true;
            DestroyWindow(hwnd);
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

bool session_dialog_show(
    HWND owner,
    const ReadingSessionPlan *existing,
    const wchar_t *suggested_pdf,
    ReadingSessionPlan *out_plan,
    ReadingTheme theme,
    HFONT font,
    double dpi_scale)
{
    static bool reg = false;
    if (!reg) {
        WNDCLASSEXW wc; memset(&wc, 0, sizeof(wc));
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = SessionDlgProc;
        wc.hInstance = GetModuleHandleW(NULL);
        wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
        wc.lpszClassName = L"NiroSessionDlg";
        RegisterClassExW(&wc);
        reg = true;
    }

    ThemePalette pal = niro_get_palette(theme);
    SessionDlgState st; memset(&st, 0, sizeof(st));
    st.theme = theme;
    st.bg_br = CreateSolidBrush(pal.surface_bg);
    st.in_br = CreateSolidBrush(pal.input_bg);
    if (existing) st.result = *existing;
    else {
        session_generate_id(st.result.id);
        st.result.target_minutes = 30;
        if (suggested_pdf && suggested_pdf[0])
            wcsncpy_s(st.result.file_path, MAX_PATH * 2, suggested_pdf, _TRUNCATE);
    }

    int w = (int)lround(440.0 * dpi_scale);
    int h = (int)lround(268.0 * dpi_scale);
    int pad = (int)lround(16.0 * dpi_scale);
    int inner_w = w - pad * 2 - 16;
    RECT orc; GetWindowRect(owner, &orc);
    int x = orc.left + ((orc.right - orc.left) - w) / 2;
    int y = orc.top + ((orc.bottom - orc.top) - h) / 2;

    HWND dlg = CreateWindowExW(
        WS_EX_DLGMODALFRAME, L"NiroSessionDlg",
        existing ? L"Editar sesión de lectura" : L"Nueva sesión de lectura",
        WS_POPUP | WS_CAPTION | WS_SYSMENU, x, y, w, h,
        owner, NULL, GetModuleHandleW(NULL), &st);
    sd_apply_dwm(dlg, theme);

    int cy = pad;
    HWND l1 = CreateWindowW(L"STATIC", L"Nombre de la sesión:", WS_CHILD | WS_VISIBLE, pad, cy, inner_w, (int)lround(18.0 * dpi_scale), dlg, NULL, NULL, NULL); cy += (int)lround(22.0 * dpi_scale);
    st.ed_name = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", st.result.name, WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL, pad, cy, inner_w, (int)lround(26.0 * dpi_scale), dlg, (HMENU)IDC_SD_NAME, NULL, NULL); cy += (int)lround(36.0 * dpi_scale);

    HWND l2 = CreateWindowW(L"STATIC", L"PDF vinculado (opcional):", WS_CHILD | WS_VISIBLE, pad, cy, inner_w, (int)lround(18.0 * dpi_scale), dlg, NULL, NULL, NULL); cy += (int)lround(22.0 * dpi_scale);
    int bw1 = (int)lround(76.0 * dpi_scale), bw2 = (int)lround(56.0 * dpi_scale);
    st.ed_file = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", st.result.file_path, WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL, pad, cy, inner_w - bw1 - bw2 - 12, (int)lround(26.0 * dpi_scale), dlg, (HMENU)IDC_SD_FILE, NULL, NULL);
    HWND bb = CreateWindowW(L"BUTTON", L"Examinar...", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, pad + inner_w - bw1 - bw2 - 6, cy, bw1, (int)lround(26.0 * dpi_scale), dlg, (HMENU)IDC_SD_BROWSE, NULL, NULL);
    HWND bc = CreateWindowW(L"BUTTON", L"Quitar", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, pad + inner_w - bw2, cy, bw2, (int)lround(26.0 * dpi_scale), dlg, (HMENU)IDC_SD_CLEAR, NULL, NULL); cy += (int)lround(36.0 * dpi_scale);

    HWND l3 = CreateWindowW(L"STATIC", L"Meta diaria (minutos, 1–1440):", WS_CHILD | WS_VISIBLE, pad, cy, (int)lround(200.0 * dpi_scale), (int)lround(18.0 * dpi_scale), dlg, NULL, NULL, NULL);
    wchar_t mbuf[16]; swprintf(mbuf, 16, L"%d", st.result.target_minutes);
    st.ed_mins = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", mbuf, WS_CHILD | WS_VISIBLE | ES_NUMBER | ES_CENTER, pad + (int)lround(206.0 * dpi_scale), cy - 2, (int)lround(72.0 * dpi_scale), (int)lround(24.0 * dpi_scale), dlg, (HMENU)IDC_SD_MINS, NULL, NULL); cy += (int)lround(40.0 * dpi_scale);

    HWND okb = CreateWindowW(L"BUTTON", L"Guardar", WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON, pad + inner_w - (int)lround(176.0 * dpi_scale), cy, (int)lround(84.0 * dpi_scale), (int)lround(28.0 * dpi_scale), dlg, (HMENU)IDOK, NULL, NULL);
    HWND cnb = CreateWindowW(L"BUTTON", L"Cancelar", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, pad + inner_w - (int)lround(84.0 * dpi_scale), cy, (int)lround(84.0 * dpi_scale), (int)lround(28.0 * dpi_scale), dlg, (HMENU)IDCANCEL, NULL, NULL);

    HWND all[] = { l1, st.ed_name, l2, st.ed_file, bb, bc, l3, st.ed_mins, okb, cnb };
    for (size_t i = 0; i < sizeof(all) / sizeof(all[0]); i++) SendMessageW(all[i], WM_SETFONT, (WPARAM)font, TRUE);

    EnableWindow(owner, FALSE);
    ShowWindow(dlg, SW_SHOW);
    SetFocus(st.ed_name);

    MSG msg;
    while (!st.done && GetMessageW(&msg, NULL, 0, 0) > 0) {
        if (msg.message == WM_KEYDOWN && msg.wParam == VK_RETURN) { SendMessageW(dlg, WM_COMMAND, IDOK, 0); continue; }
        if (msg.message == WM_KEYDOWN && msg.wParam == VK_ESCAPE) { SendMessageW(dlg, WM_COMMAND, IDCANCEL, 0); continue; }
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    EnableWindow(owner, TRUE);
    SetForegroundWindow(owner);
    DeleteObject(st.bg_br);
    DeleteObject(st.in_br);

    if (st.accepted && out_plan) {
        *out_plan = st.result;
        return true;
    }
    return false;
}
