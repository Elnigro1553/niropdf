#ifndef NIRO_SESSIONS_UI_H
#define NIRO_SESSIONS_UI_H

#include "common.h"
#include "storage.h"

bool session_dialog_show(
    HWND owner,
    const ReadingSessionPlan *existing,
    const wchar_t *suggested_pdf,
    ReadingSessionPlan *out_plan,
    ReadingTheme theme,
    HFONT font,
    double dpi_scale);

#endif /* NIRO_SESSIONS_UI_H */
