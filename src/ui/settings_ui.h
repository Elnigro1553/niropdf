#ifndef NIRO_SETTINGS_UI_H
#define NIRO_SETTINGS_UI_H

#include "common.h"
#include "storage.h"

/* Shows a compact theme-aware Settings modal dialog.
 * Returns true if the user clicked Save (updating *io_settings).
 * If *out_check_update is set to true, caller should trigger an update check. */
bool settings_dialog_show(HWND parent, AppSettings *io_settings,
                          const wchar_t *available_update_tag, bool checking_update,
                          bool update_checked_once,
                          HFONT font, double dpi_scale, bool *out_check_update);

#endif /* NIRO_SETTINGS_UI_H */
