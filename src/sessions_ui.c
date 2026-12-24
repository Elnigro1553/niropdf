#include "sessions_ui.h"
#include "ui_chrome.h"
#include "i18n.h"
#include <commdlg.h>

#define IDC_SD_NAME   4001
#define IDC_SD_FILE   4002
#define IDC_SD_BROWSE 4003
#define IDC_SD_CLEAR  4004
#define IDC_SD_MINS   4005

typedef struct SessionDlgState {
    HWND hwnd, ed_name, ed_file, ed_mins;
    HFONT font;
    ReadingTheme theme;
    double dpi_scale;
    HBRUSH bg_br, in_br;
    bool accepted;
    bool done;
    ReadingSessionPlan result;
} SessionDlgState;

static void sd_apply_dwm(HWND hwnd, ReadingTheme theme) {
    ui_apply_dwm_titlebar(hwnd, theme);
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
        case WM_ERASEBKGND:
            return 1;
        case WM_PAINT: {
            PAINTSTRUCT ps;
            HDC hdc = BeginPaint(hwnd, &ps);
            RECT rc; GetClientRect(hwnd, &rc);
            FillRect(hdc, &rc, st->bg_br);
            ThemePalette pal = niro_get_palette(st->theme);
            HWND edits[3] = { st->ed_name, st->ed_file, st->ed_mins };
            int rad = (int)lround(6.0 * st->dpi_scale);
            for (int i = 0; i < 3; i++) {
                if (!edits[i]) continue;
                RECT er; GetWindowRect(edits[i], &er);
                MapWindowPoints(HWND_DESKTOP, hwnd, (LPPOINT)&er, 2);
                InflateRect(&er, 4, 4);
                ui_draw_input_box(hdc, er, pal, GetFocus() == edits[i], rad);
            }
            EndPaint(hwnd, &ps);
            return 0;
        }
        case WM_DRAWITEM: {
            const DRAWITEMSTRUCT *dis = (const DRAWITEMSTRUCT *)lParam;
            ThemePalette pal = niro_get_palette(st->theme);
            bool primary = (dis->CtlID == IDOK);
            bool pressed = (dis->itemState & ODS_SELECTED) != 0;
            bool hovered = ui_is_button_hovered(dis->hwndItem);
            wchar_t txt[32] = {0}; GetWindowTextW(dis->hwndItem, txt, 32);
            ui_draw_styled_button(dis->hDC, dis->rcItem, txt, st->font, pal, pal.surface_bg,
                                  hovered, pressed, primary, false, !primary, (int)lround(6.0 * st->dpi_scale));
            return TRUE;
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
            if (HIWORD(wParam) == EN_SETFOCUS || HIWORD(wParam) == EN_KILLFOCUS) {
                InvalidateRect(hwnd, NULL, FALSE);
                return 0;
            }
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
                    MessageBoxW(hwnd, i18n_tr(STR_SD_NAME_REQUIRED), L"NiroPDF", MB_OK | MB_ICONINFORMATION);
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
    st.font = font;
    st.dpi_scale = dpi_scale;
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
        existing ? i18n_tr(STR_SD_TITLE_EDIT) : i18n_tr(STR_SD_TITLE_NEW),
        WS_POPUP | WS_CAPTION | WS_SYSMENU, x, y, w, h,
        owner, NULL, GetModuleHandleW(NULL), &st);
    sd_apply_dwm(dlg, theme);

    int cy = pad;
    HWND l1 = CreateWindowW(L"STATIC", i18n_tr(STR_SD_NAME_LABEL), WS_CHILD | WS_VISIBLE, pad, cy, inner_w, (int)lround(18.0 * dpi_scale), dlg, NULL, NULL, NULL); cy += (int)lround(24.0 * dpi_scale);
    st.ed_name = CreateWindowExW(0, L"EDIT", st.result.name, WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL, pad + 4, cy + 2, inner_w - 8, (int)lround(18.0 * dpi_scale), dlg, (HMENU)IDC_SD_NAME, NULL, NULL); cy += (int)lround(36.0 * dpi_scale);

    HWND l2 = CreateWindowW(L"STATIC", i18n_tr(STR_SD_PDF_LABEL), WS_CHILD | WS_VISIBLE, pad, cy, inner_w, (int)lround(18.0 * dpi_scale), dlg, NULL, NULL, NULL); cy += (int)lround(24.0 * dpi_scale);
    int bw1 = (int)lround(80.0 * dpi_scale), bw2 = (int)lround(56.0 * dpi_scale);
    st.ed_file = CreateWindowExW(0, L"EDIT", st.result.file_path, WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL, pad + 4, cy + 2, inner_w - bw1 - bw2 - 22, (int)lround(18.0 * dpi_scale), dlg, (HMENU)IDC_SD_FILE, NULL, NULL);
    HWND bb = CreateWindowW(L"BUTTON", i18n_tr(STR_DLG_BROWSE), WS_CHILD | WS_VISIBLE | BS_OWNERDRAW, pad + inner_w - bw1 - bw2 - 6, cy - 2, bw1, (int)lround(26.0 * dpi_scale), dlg, (HMENU)IDC_SD_BROWSE, NULL, NULL);
    HWND bc = CreateWindowW(L"BUTTON", i18n_tr(STR_DLG_REMOVE), WS_CHILD | WS_VISIBLE | BS_OWNERDRAW, pad + inner_w - bw2, cy - 2, bw2, (int)lround(26.0 * dpi_scale), dlg, (HMENU)IDC_SD_CLEAR, NULL, NULL); cy += (int)lround(38.0 * dpi_scale);

    HWND l3 = CreateWindowW(L"STATIC", i18n_tr(STR_SD_TARGET_LABEL), WS_CHILD | WS_VISIBLE, pad, cy, (int)lround(200.0 * dpi_scale), (int)lround(18.0 * dpi_scale), dlg, NULL, NULL, NULL);
    wchar_t mbuf[16]; swprintf(mbuf, 16, L"%d", st.result.target_minutes);
    st.ed_mins = CreateWindowExW(0, L"EDIT", mbuf, WS_CHILD | WS_VISIBLE | ES_NUMBER | ES_CENTER, pad + (int)lround(210.0 * dpi_scale), cy, (int)lround(64.0 * dpi_scale), (int)lround(18.0 * dpi_scale), dlg, (HMENU)IDC_SD_MINS, NULL, NULL); cy += (int)lround(40.0 * dpi_scale);

    HWND okb = CreateWindowW(L"BUTTON", i18n_tr(STR_DLG_SAVE), WS_CHILD | WS_VISIBLE | BS_OWNERDRAW, pad + inner_w - (int)lround(176.0 * dpi_scale), cy, (int)lround(84.0 * dpi_scale), (int)lround(28.0 * dpi_scale), dlg, (HMENU)IDOK, NULL, NULL);
    HWND cnb = CreateWindowW(L"BUTTON", i18n_tr(STR_DLG_CANCEL), WS_CHILD | WS_VISIBLE | BS_OWNERDRAW, pad + inner_w - (int)lround(84.0 * dpi_scale), cy, (int)lround(84.0 * dpi_scale), (int)lround(28.0 * dpi_scale), dlg, (HMENU)IDCANCEL, NULL, NULL);
    ui_subclass_hover_button(bb);
    ui_subclass_hover_button(bc);
    ui_subclass_hover_button(okb);
    ui_subclass_hover_button(cnb);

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
