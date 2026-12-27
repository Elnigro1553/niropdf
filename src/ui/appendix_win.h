#ifndef NIRO_APPENDIX_WIN_H
#define NIRO_APPENDIX_WIN_H

#include "common.h"
#include "pdf_engine.h"
#include "storage.h"

typedef struct AppendixWindow AppendixWindow;

AppendixWindow *appendix_win_open(
    HWND owner,
    PdfEngineState *eng,
    const AppendixEntry *list,
    int32_t count,
    int32_t select_index,
    ReadingTheme theme,
    HFONT font,
    double dpi_scale);

void appendix_win_update(AppendixWindow *aw, const AppendixEntry *list, int32_t count, int32_t select_index);
void appendix_win_refresh_theme(AppendixWindow *aw, ReadingTheme theme);
void appendix_win_close(AppendixWindow *aw);
bool appendix_win_is_open(const AppendixWindow *aw);

/* Modal themed prompt to name a new appendix mark */
bool appendix_prompt_name(
    HWND owner,
    int32_t page_number,
    const wchar_t *default_name,
    wchar_t *out_name,
    size_t out_cap,
    ReadingTheme theme,
    HFONT font,
    double dpi_scale);

/* Modal themed prompt to create/edit a study note with 4-color swatch picker */
bool ui_prompt_note_dialog(
    HWND owner,
    int32_t page_number,
    const wchar_t *default_text,
    uint8_t default_color,
    wchar_t *out_text,
    size_t out_cap,
    uint8_t *out_color,
    ReadingTheme theme,
    HFONT font,
    double dpi_scale);

#endif /* NIRO_APPENDIX_WIN_H */
