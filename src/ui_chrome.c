#include "ui_chrome.h"
#include <commctrl.h>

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
