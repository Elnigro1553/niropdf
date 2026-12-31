#include "settings_ui.h"
#include "ui_chrome.h"
#include "i18n.h"
#include "version.h"

#define IDC_CFG_THEME      4201
#define IDC_CFG_VIEW       4202
#define IDC_CFG_LANG       4203
#define IDC_CFG_AUTOCROP   4204
#define IDC_CFG_SMARTDARK  4205
#define IDC_CFG_AUTOCHECK  4206
#define IDC_CFG_CHECK_NOW  4207

typedef struct CfgDlgState {
    HWND hwnd;
    HWND cb_theme, cb_view, cb_lang;
    HWND chk_crop, chk_dark, chk_upd;
    HFONT font;
    ReadingTheme theme;
    double dpi_scale;
    HBRUSH bg_br, in_br;
    bool accepted;
    bool check_update;
    bool done;
    AppSettings result;
} CfgDlgState;

static int cpx(const CfgDlgState *st, int logical) {
    return (int)lround((double)logical * st->dpi_scale);
}

static LRESULT CALLBACK SettingsDlgProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    CfgDlgState *st = (CfgDlgState *)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    if (msg == WM_NCCREATE) {
        st = (CfgDlgState *)((CREATESTRUCTW *)lParam)->lpCreateParams;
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
            EndPaint(hwnd, &ps);
            return 0;
        }
        case WM_DRAWITEM: {
            const DRAWITEMSTRUCT *dis = (const DRAWITEMSTRUCT *)lParam;
            ThemePalette pal = niro_get_palette(st->theme);
            bool primary = (dis->CtlID == IDOK);
            bool pressed = (dis->itemState & ODS_SELECTED) != 0;
            bool hovered = ui_is_button_hovered(dis->hwndItem);
            wchar_t txt[64] = {0}; GetWindowTextW(dis->hwndItem, txt, 64);
            ui_draw_styled_button(dis->hDC, dis->rcItem, txt, st->font, pal, pal.surface_bg,
                                  hovered, pressed, primary, false, !primary, cpx(st, 6));
            return TRUE;
        }
        case WM_CTLCOLORSTATIC: {
            ThemePalette pal = niro_get_palette(st->theme);
            SetTextColor((HDC)wParam, pal.text_primary);
            SetBkColor((HDC)wParam, pal.surface_bg);
            return (LRESULT)st->bg_br;
        }
        case WM_CTLCOLORBTN: {
            ThemePalette pal = niro_get_palette(st->theme);
            SetTextColor((HDC)wParam, pal.text_primary);
            SetBkColor((HDC)wParam, pal.surface_bg);
            return (LRESULT)st->bg_br;
        }
        case WM_CTLCOLORLISTBOX:
        case WM_CTLCOLOREDIT: {
            ThemePalette pal = niro_get_palette(st->theme);
            SetTextColor((HDC)wParam, pal.text_primary);
            SetBkColor((HDC)wParam, pal.input_bg);
            return (LRESULT)st->in_br;
        }
        case WM_COMMAND: {
            int id = LOWORD(wParam);
            if (id == IDOK || id == IDC_CFG_CHECK_NOW) {
                int ti = (int)SendMessageW(st->cb_theme, CB_GETCURSEL, 0, 0);
                int vi = (int)SendMessageW(st->cb_view, CB_GETCURSEL, 0, 0);
                int li = (int)SendMessageW(st->cb_lang, CB_GETCURSEL, 0, 0);
                if (ti < 0 || ti > 2) ti = 0;
                if (vi < 0 || vi > 2) vi = 0;
                if (li < 0 || li > 2) li = 0;
                st->result.theme = (ReadingTheme)ti;
                st->result.view_mode = (ViewMode)vi;
                st->result.language = (AppLanguage)li;
                st->result.auto_crop = (SendMessageW(st->chk_crop, BM_GETCHECK, 0, 0) == BST_CHECKED);
                st->result.smart_dark_mode = (SendMessageW(st->chk_dark, BM_GETCHECK, 0, 0) == BST_CHECKED);
                st->result.auto_check_updates = (SendMessageW(st->chk_upd, BM_GETCHECK, 0, 0) == BST_CHECKED);
                st->accepted = true;
                st->check_update = (id == IDC_CFG_CHECK_NOW);
                st->done = true;
                return 0;
            }
            if (id == IDCANCEL) {
                st->accepted = false;
                st->done = true;
                return 0;
            }
            break;
        }
        case WM_CLOSE:
            st->accepted = false;
            st->done = true;
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

static HWND make_cfg_lbl(HWND p, const wchar_t *t, int x, int y, int w, int h, HFONT f) {
    HWND hw = CreateWindowW(L"STATIC", t, WS_CHILD | WS_VISIBLE | SS_LEFT, x, y, w, h, p, NULL, NULL, NULL);
    SendMessageW(hw, WM_SETFONT, (WPARAM)f, TRUE);
    return hw;
}

static HWND make_cfg_chk(HWND p, const wchar_t *t, int id, int x, int y, int w, int h, bool on, HFONT f) {
    HWND hw = CreateWindowW(L"BUTTON", t, WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX,
                            x, y, w, h, p, (HMENU)(INT_PTR)id, NULL, NULL);
    SendMessageW(hw, WM_SETFONT, (WPARAM)f, TRUE);
    SendMessageW(hw, BM_SETCHECK, on ? BST_CHECKED : BST_UNCHECKED, 0);
    return hw;
}

bool settings_dialog_show(HWND parent, AppSettings *io_settings,
                          const wchar_t *available_update_tag, bool checking_update,
                          bool update_checked_once,
                          HFONT font, double dpi_scale, bool *out_check_update)
{
    if (out_check_update) *out_check_update = false;
    if (!io_settings) return false;

    static bool reg = false;
    if (!reg) {
        WNDCLASSEXW wc; memset(&wc, 0, sizeof(wc));
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = SettingsDlgProc;
        wc.hInstance = GetModuleHandleW(NULL);
        wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
        wc.lpszClassName = L"NiroSettingsDlg";
        RegisterClassExW(&wc);
        reg = true;
    }

    ThemePalette pal = niro_get_palette(io_settings->theme);
    CfgDlgState st; memset(&st, 0, sizeof(st));
    st.font = font;
    st.theme = io_settings->theme;
    st.dpi_scale = dpi_scale > 0.5 ? dpi_scale : 1.0;
    st.bg_br = CreateSolidBrush(pal.surface_bg);
    st.in_br = CreateSolidBrush(pal.input_bg);
    st.result = *io_settings;

    int dw = cpx(&st, 430), dh = cpx(&st, 326);
    RECT prc = { 0, 0, 800, 600 };
    if (parent) GetWindowRect(parent, &prc);
    int dx = prc.left + ((prc.right - prc.left) - dw) / 2;
    int dy = prc.top  + ((prc.bottom - prc.top) - dh) / 2;

    HWND dlg = CreateWindowExW(WS_EX_DLGMODALFRAME, L"NiroSettingsDlg", i18n_tr(STR_CFG_TITLE),
                               WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_CLIPCHILDREN,
                               dx, dy, dw, dh, parent, NULL, GetModuleHandleW(NULL), &st);
    st.hwnd = dlg;
    ui_apply_dwm_titlebar(dlg, st.theme);

    int pad = cpx(&st, 18), lbl_w = cpx(&st, 150), ctl_x = pad + lbl_w + cpx(&st, 8);
    int ctl_w = cpx(&st, 224), y = cpx(&st, 16), row_h = cpx(&st, 34);

    make_cfg_lbl(dlg, i18n_tr(STR_CFG_THEME), pad, y + cpx(&st, 4), lbl_w, cpx(&st, 22), font);
    st.cb_theme = CreateWindowW(L"COMBOBOX", NULL, WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST,
                                ctl_x, y, ctl_w, cpx(&st, 140), dlg, (HMENU)(INT_PTR)IDC_CFG_THEME, NULL, NULL);
    SendMessageW(st.cb_theme, WM_SETFONT, (WPARAM)font, TRUE);
    SendMessageW(st.cb_theme, CB_ADDSTRING, 0, (LPARAM)i18n_tr(STR_TB_THEME_LIGHT));
    SendMessageW(st.cb_theme, CB_ADDSTRING, 0, (LPARAM)i18n_tr(STR_TB_THEME_SEPIA));
    SendMessageW(st.cb_theme, CB_ADDSTRING, 0, (LPARAM)i18n_tr(STR_TB_THEME_DARK));
    SendMessageW(st.cb_theme, CB_SETCURSEL, (WPARAM)io_settings->theme, 0);
    y += row_h;

    make_cfg_lbl(dlg, i18n_tr(STR_CFG_VIEW), pad, y + cpx(&st, 4), lbl_w, cpx(&st, 22), font);
    st.cb_view = CreateWindowW(L"COMBOBOX", NULL, WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST,
                               ctl_x, y, ctl_w, cpx(&st, 140), dlg, (HMENU)(INT_PTR)IDC_CFG_VIEW, NULL, NULL);
    SendMessageW(st.cb_view, WM_SETFONT, (WPARAM)font, TRUE);
    SendMessageW(st.cb_view, CB_ADDSTRING, 0, (LPARAM)i18n_tr(STR_TB_SINGLE));
    SendMessageW(st.cb_view, CB_ADDSTRING, 0, (LPARAM)i18n_tr(STR_TB_CONTINUOUS));
    SendMessageW(st.cb_view, CB_ADDSTRING, 0, (LPARAM)i18n_tr(STR_TB_TWO_PAGE));
    SendMessageW(st.cb_view, CB_SETCURSEL, (WPARAM)io_settings->view_mode, 0);
    y += row_h;

    make_cfg_lbl(dlg, i18n_tr(STR_CFG_LANG), pad, y + cpx(&st, 4), lbl_w, cpx(&st, 22), font);
    st.cb_lang = CreateWindowW(L"COMBOBOX", NULL, WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST,
                               ctl_x, y, ctl_w, cpx(&st, 140), dlg, (HMENU)(INT_PTR)IDC_CFG_LANG, NULL, NULL);
    SendMessageW(st.cb_lang, WM_SETFONT, (WPARAM)font, TRUE);
    SendMessageW(st.cb_lang, CB_ADDSTRING, 0, (LPARAM)i18n_tr(STR_CFG_LANG_AUTO));
    SendMessageW(st.cb_lang, CB_ADDSTRING, 0, (LPARAM)L"Español");
    SendMessageW(st.cb_lang, CB_ADDSTRING, 0, (LPARAM)L"English");
    SendMessageW(st.cb_lang, CB_SETCURSEL, (WPARAM)io_settings->language, 0);
    y += row_h + cpx(&st, 6);

    int chk_w = dw - pad * 2 - cpx(&st, 16);
    st.chk_crop = make_cfg_chk(dlg, i18n_tr(STR_CFG_AUTO_CROP), IDC_CFG_AUTOCROP, pad, y, chk_w, cpx(&st, 24), io_settings->auto_crop, font);
    y += cpx(&st, 26);
    st.chk_dark = make_cfg_chk(dlg, i18n_tr(STR_CFG_SMART_DARK), IDC_CFG_SMARTDARK, pad, y, chk_w, cpx(&st, 24), io_settings->smart_dark_mode, font);
    y += cpx(&st, 26);
    st.chk_upd = make_cfg_chk(dlg, i18n_tr(STR_CFG_AUTO_CHECK_UPD), IDC_CFG_AUTOCHECK, pad, y, chk_w, cpx(&st, 24), io_settings->auto_check_updates, font);
    y += cpx(&st, 34);

    wchar_t upd_txt[96];
    if (checking_update) {
        swprintf_s(upd_txt, 96, L"v%s — %s", NIRO_VERSION_STR, i18n_tr(STR_HOME_CHECKING));
    } else if (available_update_tag && available_update_tag[0]) {
        wchar_t av[64];
        swprintf_s(av, 64, i18n_tr(STR_CFG_UPD_AVAIL_FMT), available_update_tag);
        swprintf_s(upd_txt, 96, L"v%s — %s", NIRO_VERSION_STR, av);
    } else {
        swprintf_s(upd_txt, 96, L"v%s — %s", NIRO_VERSION_STR,
                   update_checked_once ? i18n_tr(STR_CFG_UPD_UPTODATE) : i18n_tr(STR_CFG_UPD_UNCHECKED));
    }
    make_cfg_lbl(dlg, upd_txt, pad, y + cpx(&st, 5), cpx(&st, 224), cpx(&st, 22), font);

    HWND b_chk = CreateWindowW(L"BUTTON", i18n_tr(STR_HOME_CHECK_UPDATE), WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW,
                               ctl_x + cpx(&st, 66), y, cpx(&st, 158), cpx(&st, 28), dlg, (HMENU)(INT_PTR)IDC_CFG_CHECK_NOW, NULL, NULL);
    ui_subclass_hover_button(b_chk);

    int by = cpx(&st, 250);
    HWND b_ok = CreateWindowW(L"BUTTON", i18n_tr(STR_DLG_SAVE), WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW,
                              ctl_x + cpx(&st, 42), by, cpx(&st, 88), cpx(&st, 30), dlg, (HMENU)(INT_PTR)IDOK, NULL, NULL);
    HWND b_ca = CreateWindowW(L"BUTTON", i18n_tr(STR_DLG_CANCEL), WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW,
                              ctl_x + cpx(&st, 136), by, cpx(&st, 88), cpx(&st, 30), dlg, (HMENU)(INT_PTR)IDCANCEL, NULL, NULL);
    ui_subclass_hover_button(b_ok);
    ui_subclass_hover_button(b_ca);

    if (parent) EnableWindow(parent, FALSE);
    ShowWindow(dlg, SW_SHOW);
    UpdateWindow(dlg);

    MSG msg;
    while (!st.done && GetMessageW(&msg, NULL, 0, 0) > 0) {
        if (msg.message == WM_KEYDOWN && msg.wParam == VK_ESCAPE) { st.accepted = false; st.done = true; break; }
        if (msg.message == WM_KEYDOWN && msg.wParam == VK_RETURN) { SendMessageW(dlg, WM_COMMAND, IDOK, 0); continue; }
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    if (parent) { EnableWindow(parent, TRUE); SetActiveWindow(parent); }
    DestroyWindow(dlg);
    DeleteObject(st.bg_br);
    DeleteObject(st.in_br);

    if (st.accepted) {
        *io_settings = st.result;
        if (out_check_update) *out_check_update = st.check_update;
        return true;
    }
    return false;
}
