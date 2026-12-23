#ifndef NIRO_UPDATER_H
#define NIRO_UPDATER_H

#include "common.h"

#define NIRO_VERSION_STR     L"2.0.0"
#define WM_APP_UPDATE_RESULT (WM_APP + 20)

typedef struct UpdateCheckResult {
    bool ok;
    bool has_update;
    wchar_t latest_tag[32];
    wchar_t release_url[512];
    wchar_t error_msg[256];
} UpdateCheckResult;

void updater_check_async(HWND notify_hwnd);

#endif /* NIRO_UPDATER_H */
