#ifndef NIRO_UPDATER_H
#define NIRO_UPDATER_H

#include "common.h"
#include "version.h"

#define WM_APP_UPDATE_RESULT       (WM_APP + 20)
#define WM_APP_UPDATE_APPLY_STATUS (WM_APP + 21)
#define WM_APP_UPDATE_PROGRESS     (WM_APP + 22)

typedef struct UpdateCheckResult {
    bool ok;
    bool has_update;
    bool is_repair;
    bool is_installer_asset;
    wchar_t latest_tag[32];
    wchar_t release_url[512];
    wchar_t asset_name[128];
    wchar_t asset_url[512];
    wchar_t sha256_url[512];
    wchar_t release_notes[384];
    wchar_t error_msg[256];
} UpdateCheckResult;

typedef struct UpdateApplyResult {
    bool ok;
    bool should_exit;
    bool cancelled;
    wchar_t error_msg[256];
} UpdateApplyResult;

void updater_check_async(HWND notify_hwnd);
void updater_download_and_apply_async(HWND notify_hwnd, const UpdateCheckResult *info);
void updater_cancel_download(void);

/* Testable helpers (used by --selftest) */
void updater_recover_leftovers_in_dir(const wchar_t *app_dir_or_null);
bool updater_is_install_complete_in_dir(const wchar_t *app_dir_or_null, int exp_maj, int exp_min, int exp_pat);
bool updater_is_allowed_download_host(const wchar_t *host);
bool updater_compute_sha256_hex(const uint8_t *data, size_t len, char out_hex[65]);
bool updater_verify_sha256_in_sums(const char *sums_txt, const char *asset_name, const char *actual_hex);
bool updater_parse_release_assets_json(const char *json, bool prefer_setup,
                                       char *out_name, size_t name_cap,
                                       char *out_url, size_t url_cap,
                                       char *out_sha_url, size_t sha_cap);

#endif /* NIRO_UPDATER_H */
