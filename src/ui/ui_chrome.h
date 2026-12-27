#ifndef NIRO_UI_CHROME_H
#define NIRO_UI_CHROME_H

#include "common.h"

void ui_subclass_hover_button(HWND btn);
bool ui_is_button_hovered(HWND btn);

void ui_draw_round_rect(HDC hdc, RECT rc, int radius, COLORREF fill, COLORREF border);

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
    int radius);

void ui_draw_input_box(HDC hdc, RECT outer_rc, ThemePalette pal, bool focused, int radius);

void ui_apply_dark_scrollbars(HWND hwnd, ReadingTheme theme);
void ui_apply_dwm_titlebar(HWND hwnd, ReadingTheme theme);

HWND ui_create_tooltip(HWND parent);
void ui_add_tooltip(HWND tip, HWND ctrl, const wchar_t *text);
bool ui_register_pdf_association(wchar_t *out_msg, size_t cap);

bool ui_prompt_password(
    HWND owner,
    const wchar_t *file_name,
    bool wrong_attempt,
    wchar_t *out_pass,
    size_t out_cap,
    ReadingTheme theme,
    HFONT font,
    double dpi_scale);

#endif /* NIRO_UI_CHROME_H */
