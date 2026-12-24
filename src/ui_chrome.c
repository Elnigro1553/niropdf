#include "ui_chrome.h"
#include <commctrl.h>
#include <shlobj.h>

#define NIRO_HOVER_PROP L"NiroHover"
#define NIRO_SUBCLASS_ID 101

static LRESULT CALLBACK HoverBtnSubclassProc(
    HWND hwnd,
    UINT msg,
    WPARAM wParam,
    LPARAM lParam,
    UINT_PTR uIdSubclass,
    DWORD_PTR dwRefData)
{
    (void)dwRefData;
    switch (msg) {
        case WM_MOUSEMOVE:
            if (!GetPropW(hwnd, NIRO_HOVER_PROP)) {
                SetPropW(hwnd, NIRO_HOVER_PROP, (HANDLE)(INT_PTR)1);
                TRACKMOUSEEVENT tme;
                memset(&tme, 0, sizeof(tme));
                tme.cbSize = sizeof(tme);
                tme.dwFlags = TME_LEAVE;
                tme.hwndTrack = hwnd;
                TrackMouseEvent(&tme);
                InvalidateRect(hwnd, NULL, FALSE);
            }
            break;

        case WM_MOUSELEAVE:
            if (GetPropW(hwnd, NIRO_HOVER_PROP)) {
                RemovePropW(hwnd, NIRO_HOVER_PROP);
                InvalidateRect(hwnd, NULL, FALSE);
            }
            break;

        case WM_ENABLE:
            if (!wParam && GetPropW(hwnd, NIRO_HOVER_PROP)) {
                RemovePropW(hwnd, NIRO_HOVER_PROP);
            }
            InvalidateRect(hwnd, NULL, FALSE);
            break;

        case WM_NCDESTROY:
            RemovePropW(hwnd, NIRO_HOVER_PROP);
            RemoveWindowSubclass(hwnd, HoverBtnSubclassProc, uIdSubclass);
            break;
    }
    return DefSubclassProc(hwnd, msg, wParam, lParam);
}

void ui_subclass_hover_button(HWND btn) {
    if (!btn) return;
    SetWindowSubclass(btn, HoverBtnSubclassProc, NIRO_SUBCLASS_ID, 0);
}

bool ui_is_button_hovered(HWND btn) {
    if (!btn) return false;
    return GetPropW(btn, NIRO_HOVER_PROP) != NULL;
}

void ui_draw_round_rect(HDC hdc, RECT rc, int radius, COLORREF fill, COLORREF border) {
    HBRUSH br = CreateSolidBrush(fill);
    HPEN pen = CreatePen(PS_SOLID, 1, border);
    HGDIOBJ ob = SelectObject(hdc, br);
    HGDIOBJ op = SelectObject(hdc, pen);
    RoundRect(hdc, rc.left, rc.top, rc.right, rc.bottom, radius, radius);
    SelectObject(hdc, ob);
    SelectObject(hdc, op);
    DeleteObject(br);
    DeleteObject(pen);
}

void ui_draw_styled_button(
    HDC hdc,
    RECT rc,
    const wchar_t *text,
    HFONT font,
    ThemePalette pal,
    COLORREF parent_bg,
    bool hovered,
    bool pressed,
    bool active,
    bool disabled,
    bool bordered,
    int radius)
{
    HBRUSH bg_br = CreateSolidBrush(parent_bg);
    FillRect(hdc, &rc, bg_br);
    DeleteObject(bg_br);

    COLORREF fill = bordered ? pal.card_bg : parent_bg;
    COLORREF bdr  = bordered ? pal.border_line : parent_bg;
    COLORREF fg   = pal.text_primary;

    if (disabled) {
        fill = bordered ? pal.surface_bg : parent_bg;
        bdr  = bordered ? pal.border_line : parent_bg;
        fg   = pal.border_line;
    } else if (active) {
        fill = pal.btn_active_bg;
        bdr  = pal.btn_active_border;
        fg   = pal.btn_active_fg;
    } else if (pressed) {
        fill = pal.btn_hover;
        bdr  = pal.btn_active_border;
    } else if (hovered) {
        fill = pal.btn_hover;
        bdr  = pal.border_line;
    }

    if (fill != parent_bg || bdr != parent_bg) {
        ui_draw_round_rect(hdc, rc, radius, fill, bdr);
    }

    if (text && text[0]) {
        SetBkMode(hdc, TRANSPARENT);
        SetTextColor(hdc, fg);
        HFONT oldf = font ? (HFONT)SelectObject(hdc, font) : NULL;
        DrawTextW(hdc, text, -1, &rc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        if (oldf) SelectObject(hdc, oldf);
    }
}

void ui_draw_input_box(HDC hdc, RECT outer_rc, ThemePalette pal, bool focused, int radius) {
    COLORREF bdr = focused ? pal.btn_active_border : pal.border_line;
    ui_draw_round_rect(hdc, outer_rc, radius, pal.input_bg, bdr);
}

void ui_apply_dark_scrollbars(HWND hwnd, ReadingTheme theme) {
    if (!hwnd) return;
    HMODULE uxt = LoadLibraryW(L"uxtheme.dll");
    if (!uxt) return;
    typedef HRESULT(WINAPI *SetWindowThemeFn)(HWND, LPCWSTR, LPCWSTR);
    SetWindowThemeFn fn = (SetWindowThemeFn)GetProcAddress(uxt, "SetWindowTheme");
    if (fn) {
        fn(hwnd, (theme == THEME_DARK) ? L"DarkMode_Explorer" : L"Explorer", NULL);
    }
    FreeLibrary(uxt);
}

void ui_apply_dwm_titlebar(HWND hwnd, ReadingTheme theme) {
    if (!hwnd) return;
    HMODULE dwm = LoadLibraryW(L"dwmapi.dll");
    if (!dwm) return;
    typedef HRESULT(WINAPI *DwmSetAttrFn)(HWND, DWORD, LPCVOID, DWORD);
    DwmSetAttrFn fn = (DwmSetAttrFn)GetProcAddress(dwm, "DwmSetWindowAttribute");
    if (fn) {
        ThemePalette pal = niro_get_palette(theme);
        BOOL dark = (theme == THEME_DARK) ? TRUE : FALSE;
        COLORREF caption = pal.surface_bg;
        COLORREF text = pal.text_primary;
        fn(hwnd, 20 /* DWMWA_USE_IMMERSIVE_DARK_MODE */, &dark, sizeof(dark));
        fn(hwnd, 35 /* DWMWA_CAPTION_COLOR */, &caption, sizeof(caption));
        fn(hwnd, 36 /* DWMWA_TEXT_COLOR */, &text, sizeof(text));
    }
    FreeLibrary(dwm);
}

HWND ui_create_tooltip(HWND parent) {
    if (!parent) return NULL;
    HWND tip = CreateWindowExW(
        WS_EX_TOPMOST, TOOLTIPS_CLASSW, NULL,
        WS_POPUP | TTS_NOPREFIX | TTS_ALWAYSTIP,
        CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT,
        parent, NULL, GetModuleHandleW(NULL), NULL);
    if (tip) {
        SendMessageW(tip, TTM_SETMAXTIPWIDTH, 0, 320);
        SendMessageW(tip, TTM_SETDELAYTIME, TTDT_INITIAL, 450);
    }
    return tip;
}

void ui_add_tooltip(HWND tip, HWND ctrl, const wchar_t *text) {
    if (!tip || !ctrl || !text || !text[0]) return;
    TTTOOLINFOW ti;
    memset(&ti, 0, sizeof(ti));
    ti.cbSize = sizeof(ti);
    ti.uFlags = TTF_IDISHWND | TTF_SUBCLASS;
    ti.hwnd = GetParent(ctrl);
    ti.uId = (UINT_PTR)ctrl;
    ti.lpszText = (LPWSTR)text;
    SendMessageW(tip, TTM_ADDTOOLW, 0, (LPARAM)&ti);
}

static bool reg_set_str_hkcu(const wchar_t *subkey, const wchar_t *val_name, const wchar_t *data) {
    HKEY hk = NULL;
    LONG rc = RegCreateKeyExW(HKEY_CURRENT_USER, subkey, 0, NULL, REG_OPTION_NON_VOLATILE, KEY_SET_VALUE, NULL, &hk, NULL);
    if (rc != ERROR_SUCCESS || !hk) return false;
    DWORD bytes = (DWORD)((wcslen(data) + 1) * sizeof(wchar_t));
    rc = RegSetValueExW(hk, val_name, 0, REG_SZ, (const BYTE *)data, bytes);
    RegCloseKey(hk);
    return rc == ERROR_SUCCESS;
}

bool ui_register_pdf_association(wchar_t *out_msg, size_t cap) {
    wchar_t exe[MAX_PATH] = {0};
    if (GetModuleFileNameW(NULL, exe, MAX_PATH) == 0) {
        if (out_msg && cap) swprintf(out_msg, cap, L"No se pudo obtener la ruta del ejecutable.");
        return false;
    }

    wchar_t icon_val[MAX_PATH + 16];
    wchar_t cmd_val[MAX_PATH + 32];
    swprintf(icon_val, MAX_PATH + 16, L"\"%s\",0", exe);
    swprintf(cmd_val, MAX_PATH + 32, L"\"%s\" \"%%1\"", exe);

    bool ok = true;
    ok &= reg_set_str_hkcu(L"Software\\Classes\\NiroPDF.Native.Document", NULL, L"Documento PDF (NiroPDF)");
    ok &= reg_set_str_hkcu(L"Software\\Classes\\NiroPDF.Native.Document\\DefaultIcon", NULL, icon_val);
    ok &= reg_set_str_hkcu(L"Software\\Classes\\NiroPDF.Native.Document\\shell\\open\\command", NULL, cmd_val);
    ok &= reg_set_str_hkcu(L"Software\\Classes\\.pdf\\OpenWithProgids", L"NiroPDF.Native.Document", L"");

    if (ok) {
        SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, NULL, NULL);
        if (out_msg && cap) {
            swprintf(out_msg, cap,
                L"NiroPDF quedó registrado para abrir archivos .pdf (sin requerir administrador).\n\n"
                L"Ruta registrada:\n%s", exe);
        }
    } else {
        if (out_msg && cap) swprintf(out_msg, cap, L"No se pudo escribir la asociación en el registro de usuario.");
    }
    return ok;
}

/* --- Themed modal password prompt for encrypted PDFs --- */

typedef struct PasswordPromptState {
    HWND hwnd, edit;
    HFONT font;
    ReadingTheme theme;
    double dpi_scale;
    HBRUSH bg_br, in_br;
    bool accepted;
    bool done;
    wchar_t result[256];
} PasswordPromptState;

static LRESULT CALLBACK PasswordPromptProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    PasswordPromptState *st = (PasswordPromptState *)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    if (msg == WM_NCCREATE) {
        st = (PasswordPromptState *)((CREATESTRUCTW *)lParam)->lpCreateParams;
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
            if (st->edit) {
                ThemePalette pal = niro_get_palette(st->theme);
                RECT er; GetWindowRect(st->edit, &er);
                MapWindowPoints(HWND_DESKTOP, hwnd, (LPPOINT)&er, 2);
                InflateRect(&er, 4, 4);
                ui_draw_input_box(hdc, er, pal, GetFocus() == st->edit, (int)lround(6.0 * st->dpi_scale));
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
        case WM_COMMAND:
            if (HIWORD(wParam) == EN_SETFOCUS || HIWORD(wParam) == EN_KILLFOCUS) {
                InvalidateRect(hwnd, NULL, FALSE);
                return 0;
            }
            if (LOWORD(wParam) == IDOK) {
                GetWindowTextW(st->edit, st->result, 256);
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

bool ui_prompt_password(
    HWND owner,
    const wchar_t *file_name,
    bool wrong_attempt,
    wchar_t *out_pass,
    size_t out_cap,
    ReadingTheme theme,
    HFONT font,
    double dpi_scale)
{
    static bool reg = false;
    if (!reg) {
        WNDCLASSEXW wc; memset(&wc, 0, sizeof(wc));
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = PasswordPromptProc;
        wc.hInstance = GetModuleHandleW(NULL);
        wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
        wc.lpszClassName = L"NiroPasswordPrompt";
        RegisterClassExW(&wc);
        reg = true;
    }

    ThemePalette pal = niro_get_palette(theme);
    PasswordPromptState st; memset(&st, 0, sizeof(st));
    st.theme = theme;
    st.font = font;
    st.dpi_scale = dpi_scale > 0.5 ? dpi_scale : 1.0;
    st.bg_br = CreateSolidBrush(pal.surface_bg);
    st.in_br = CreateSolidBrush(pal.input_bg);

    int w = (int)lround(380.0 * st.dpi_scale);
    int h = (int)lround(176.0 * st.dpi_scale);
    RECT orc; GetWindowRect(owner, &orc);
    int x = orc.left + ((orc.right - orc.left) - w) / 2;
    int y = orc.top + ((orc.bottom - orc.top) - h) / 2;

    HWND dlg = CreateWindowExW(
        WS_EX_DLGMODALFRAME, L"NiroPasswordPrompt", L"PDF protegido con contraseña",
        WS_POPUP | WS_CAPTION | WS_SYSMENU, x, y, w, h,
        owner, NULL, GetModuleHandleW(NULL), &st);
    ui_apply_dwm_titlebar(dlg, theme);

    int pad = (int)lround(16.0 * st.dpi_scale);
    int inner_w = w - pad * 2 - 16;
    wchar_t label[320];
    if (wrong_attempt) {
        swprintf(label, 320, L"Contraseña incorrecta. Intenta de nuevo para:\n%s", file_name ? file_name : L"documento.pdf");
    } else {
        swprintf(label, 320, L"Introduce la contraseña para abrir:\n%s", file_name ? file_name : L"documento.pdf");
    }

    HWND lbl = CreateWindowW(L"STATIC", label, WS_CHILD | WS_VISIBLE, pad, pad, inner_w, (int)lround(34.0 * st.dpi_scale), dlg, NULL, NULL, NULL);
    st.edit = CreateWindowExW(0, L"EDIT", L"", WS_CHILD | WS_VISIBLE | ES_PASSWORD | ES_AUTOHSCROLL | WS_TABSTOP, pad + 4, pad + (int)lround(44.0 * st.dpi_scale), inner_w - 8, (int)lround(18.0 * st.dpi_scale), dlg, NULL, NULL, NULL);
    HWND okb = CreateWindowW(L"BUTTON", L"Abrir", WS_CHILD | WS_VISIBLE | BS_OWNERDRAW | WS_TABSTOP, w - pad - (int)lround(186.0 * st.dpi_scale), pad + (int)lround(80.0 * st.dpi_scale), (int)lround(84.0 * st.dpi_scale), (int)lround(28.0 * st.dpi_scale), dlg, (HMENU)IDOK, NULL, NULL);
    HWND cnb = CreateWindowW(L"BUTTON", L"Cancelar", WS_CHILD | WS_VISIBLE | BS_OWNERDRAW | WS_TABSTOP, w - pad - (int)lround(96.0 * st.dpi_scale), pad + (int)lround(80.0 * st.dpi_scale), (int)lround(84.0 * st.dpi_scale), (int)lround(28.0 * st.dpi_scale), dlg, (HMENU)IDCANCEL, NULL, NULL);
    ui_subclass_hover_button(okb);
    ui_subclass_hover_button(cnb);

    SendMessageW(lbl, WM_SETFONT, (WPARAM)font, TRUE);
    SendMessageW(st.edit, WM_SETFONT, (WPARAM)font, TRUE);
    SendMessageW(okb, WM_SETFONT, (WPARAM)font, TRUE);
    SendMessageW(cnb, WM_SETFONT, (WPARAM)font, TRUE);

    EnableWindow(owner, FALSE);
    ShowWindow(dlg, SW_SHOW);
    SetFocus(st.edit);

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

    bool ok = false;
    if (st.accepted && out_pass && out_cap > 0) {
        wcsncpy_s(out_pass, out_cap, st.result, _TRUNCATE);
        ok = true;
    }
    SecureZeroMemory(st.result, sizeof(st.result));
    return ok;
}
