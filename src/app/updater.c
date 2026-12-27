#include "updater.h"
#include "i18n.h"
#include <shellapi.h>

typedef void *HINTERNET;
typedef WORD INTERNET_PORT;

#define WINHTTP_ACCESS_TYPE_DEFAULT_PROXY   0
#define WINHTTP_NO_PROXY_NAME               NULL
#define WINHTTP_NO_PROXY_BYPASS             NULL
#define WINHTTP_NO_REFERER                  NULL
#define WINHTTP_DEFAULT_ACCEPT_TYPES        NULL
#define WINHTTP_FLAG_SECURE                 0x00800000
#define WINHTTP_NO_ADDITIONAL_HEADERS       NULL
#define WINHTTP_NO_REQUEST_DATA             NULL
#define WINHTTP_QUERY_CONTENT_LENGTH        5
#define WINHTTP_QUERY_STATUS_CODE           19
#define WINHTTP_QUERY_FLAG_NUMBER           0x20000000
#define WINHTTP_QUERY_LOCATION              33
#define WINHTTP_HEADER_NAME_BY_INDEX        NULL
#define WINHTTP_NO_HEADER_INDEX             NULL
#define WINHTTP_OPTION_REDIRECT_POLICY      88
#define WINHTTP_OPTION_REDIRECT_POLICY_NEVER 0
#define INTERNET_DEFAULT_HTTPS_PORT         443

typedef HINTERNET(WINAPI *WinHttpOpenFn)(LPCWSTR, DWORD, LPCWSTR, LPCWSTR, DWORD);
typedef HINTERNET(WINAPI *WinHttpConnectFn)(HINTERNET, LPCWSTR, INTERNET_PORT, DWORD);
typedef HINTERNET(WINAPI *WinHttpOpenRequestFn)(HINTERNET, LPCWSTR, LPCWSTR, LPCWSTR, LPCWSTR, LPCWSTR *, DWORD);
typedef BOOL(WINAPI *WinHttpSendRequestFn)(HINTERNET, LPCWSTR, DWORD, LPVOID, DWORD, DWORD, DWORD_PTR);
typedef BOOL(WINAPI *WinHttpReceiveResponseFn)(HINTERNET, LPVOID);
typedef BOOL(WINAPI *WinHttpQueryHeadersFn)(HINTERNET, DWORD, LPCWSTR, LPVOID, LPDWORD, LPDWORD);
typedef BOOL(WINAPI *WinHttpQueryDataAvailableFn)(HINTERNET, LPDWORD);
typedef BOOL(WINAPI *WinHttpReadDataFn)(HINTERNET, LPVOID, DWORD, LPDWORD);
typedef BOOL(WINAPI *WinHttpSetTimeoutsFn)(HINTERNET, int, int, int, int);
typedef BOOL(WINAPI *WinHttpSetOptionFn)(HINTERNET, DWORD, LPVOID, DWORD);
typedef BOOL(WINAPI *WinHttpCloseHandleFn)(HINTERNET);

/* Minimal Win32 BCrypt dynamic prototypes (0 static DLL imports!) */
typedef LONG NTSTATUS_U;
typedef PVOID BCRYPT_ALG_HANDLE_U;
typedef PVOID BCRYPT_HASH_HANDLE_U;
typedef NTSTATUS_U(WINAPI *BCryptOpenAlgFn)(BCRYPT_ALG_HANDLE_U *, LPCWSTR, LPCWSTR, ULONG);
typedef NTSTATUS_U(WINAPI *BCryptCloseAlgFn)(BCRYPT_ALG_HANDLE_U, ULONG);
typedef NTSTATUS_U(WINAPI *BCryptCreateHashFn)(BCRYPT_ALG_HANDLE_U, BCRYPT_HASH_HANDLE_U *, PUCHAR, ULONG, PUCHAR, ULONG, ULONG);
typedef NTSTATUS_U(WINAPI *BCryptHashDataFn)(BCRYPT_HASH_HANDLE_U, PUCHAR, ULONG, ULONG);
typedef NTSTATUS_U(WINAPI *BCryptFinishHashFn)(BCRYPT_HASH_HANDLE_U, PUCHAR, ULONG, ULONG);
typedef NTSTATUS_U(WINAPI *BCryptDestroyHashFn)(BCRYPT_HASH_HANDLE_U);

static const char *upd_skip_ws(const char *p) {
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
    return p;
}

static const char *upd_skip_string(const char *p) {
    if (*p != '"') return p;
    p++;
    while (*p) {
        if (*p == '\\' && *(p + 1)) { p += 2; continue; }
        if (*p == '"') return p + 1;
        p++;
    }
    return p;
}

static const char *upd_skip_value(const char *p) {
    p = upd_skip_ws(p);
    if (*p == '"') return upd_skip_string(p);
    if (*p == '{' || *p == '[') {
        char open_ch = *p;
        char close_ch = (open_ch == '{') ? '}' : ']';
        int depth = 1;
        p++;
        while (*p && depth > 0) {
            if (*p == '"') { p = upd_skip_string(p); continue; }
            if (*p == open_ch) depth++;
            else if (*p == close_ch) depth--;
            p++;
        }
        return p;
    }
    while (*p && *p != ',' && *p != '}' && *p != ']' && *p != ' ' && *p != '\t' && *p != '\r' && *p != '\n') p++;
    return p;
}

static bool extract_json_string_span(const char *json, const char *end, const char *key, char *out, size_t cap) {
    if (!json || !key || !out || cap == 0) return false;
    const char *p = upd_skip_ws(json);
    if (p >= end || *p != '{') return false;
    p++;
    size_t klen = strlen(key);
    while (p < end) {
        p = upd_skip_ws(p);
        if (p >= end || *p == '}' || !*p) return false;
        if (*p == ',') { p++; continue; }
        if (*p != '"') return false;
        const char *ks = p + 1;
        const char *ke = upd_skip_string(p);
        if (ke <= ks || ke > end || *(ke - 1) != '"') return false;
        size_t cur_len = (size_t)((ke - 1) - ks);
        bool match = (cur_len == klen && memcmp(ks, key, klen) == 0);
        p = upd_skip_ws(ke);
        if (p >= end || *p != ':') return false;
        p = upd_skip_ws(p + 1);
        if (match) {
            if (p >= end || *p != '"') return false;
            p++;
            size_t n = 0;
            while (p < end && *p && *p != '"' && n + 1 < cap) {
                if (*p == '\\' && p + 1 < end && *(p + 1)) {
                    p++;
                    if (*p == 'n') { out[n++] = '\n'; p++; }
                    else if (*p == 'r') { out[n++] = '\r'; p++; }
                    else if (*p == 't') { out[n++] = '\t'; p++; }
                    else if (*p == 'u' && p + 4 < end && p[1] && p[2] && p[3] && p[4]) {
                        unsigned int cp = 0;
                        if (sscanf(p + 1, "%4x", &cp) == 1) {
                            p += 5;
                            if (cp < 0x80 && n + 1 < cap) out[n++] = (char)cp;
                            else if (cp < 0x800 && n + 2 < cap) {
                                out[n++] = (char)(0xC0 | (cp >> 6));
                                out[n++] = (char)(0x80 | (cp & 0x3F));
                            } else if (cp <= 0xFFFF && n + 3 < cap) {
                                out[n++] = (char)(0xE0 | (cp >> 12));
                                out[n++] = (char)(0x80 | ((cp >> 6) & 0x3F));
                                out[n++] = (char)(0x80 | (cp & 0x3F));
                            }
                        } else out[n++] = *p++;
                    } else out[n++] = *p++;
                } else out[n++] = *p++;
            }
            out[n] = '\0';
            return true;
        }
        p = upd_skip_value(p);
    }
    return false;
}

static bool extract_json_string(const char *json, const char *key, char *out, size_t cap) {
    return extract_json_string_span(json, json + strlen(json), key, out, cap);
}

bool updater_parse_release_assets_json(const char *json, bool prefer_setup,
                                       char *out_name, size_t name_cap,
                                       char *out_url, size_t url_cap,
                                       char *out_sha_url, size_t sha_cap) {
    if (out_name && name_cap) out_name[0] = '\0';
    if (out_url && url_cap) out_url[0] = '\0';
    if (out_sha_url && sha_cap) out_sha_url[0] = '\0';
    if (!json) return false;

    const char *end = json + strlen(json);
    const char *p = upd_skip_ws(json);
    if (*p != '{') return false;
    p++;
    const char *arr = NULL;
    while (p < end) {
        p = upd_skip_ws(p);
        if (p >= end || *p == '}') break;
        if (*p == ',') { p++; continue; }
        if (*p != '"') break;
        const char *ks = p + 1, *ke = upd_skip_string(p);
        if (ke <= ks || *(ke - 1) != '"') break;
        bool is_assets = (((size_t)((ke - 1) - ks) == 6) && memcmp(ks, "assets", 6) == 0);
        p = upd_skip_ws(ke);
        if (p >= end || *p != ':') break;
        p = upd_skip_ws(p + 1);
        if (is_assets && *p == '[') { arr = p; break; }
        p = upd_skip_value(p);
    }
    if (!arr) return false;

    const char *arr_end = upd_skip_value(arr);
    p = arr + 1;
    char setup_name[128] = {0}, setup_url[512] = {0};
    char port_name[128] = {0}, port_url[512] = {0};
    while (p < arr_end) {
        p = upd_skip_ws(p);
        if (p >= arr_end || *p == ']') break;
        if (*p == ',') { p++; continue; }
        if (*p != '{') break;
        const char *oe = upd_skip_value(p);
        char aname[128] = {0}, aurl[512] = {0};
        if (extract_json_string_span(p, oe, "name", aname, sizeof(aname)) &&
            extract_json_string_span(p, oe, "browser_download_url", aurl, sizeof(aurl))) {
            if (_stricmp(aname, "SHA256SUMS.txt") == 0 && out_sha_url && sha_cap) {
                strncpy_s(out_sha_url, sha_cap, aurl, _TRUNCATE);
            } else if (_strnicmp(aname, "NiroPdf-Native-Setup-", 21) == 0 && strstr(aname, ".zip")) {
                strncpy_s(setup_name, sizeof(setup_name), aname, _TRUNCATE);
                strncpy_s(setup_url, sizeof(setup_url), aurl, _TRUNCATE);
            } else if (_stricmp(aname, "NiroPdf-Native-win-x64.zip") == 0) {
                strncpy_s(port_name, sizeof(port_name), aname, _TRUNCATE);
                strncpy_s(port_url, sizeof(port_url), aurl, _TRUNCATE);
            }
        }
        p = oe;
    }

    const char *chosen_n = prefer_setup ? (setup_name[0] ? setup_name : port_name) : (port_name[0] ? port_name : setup_name);
    const char *chosen_u = prefer_setup ? (setup_url[0] ? setup_url : port_url) : (port_url[0] ? port_url : setup_url);
    if (!chosen_u[0]) return false;
    if (out_name && name_cap) strncpy_s(out_name, name_cap, chosen_n, _TRUNCATE);
    if (out_url && url_cap) strncpy_s(out_url, url_cap, chosen_u, _TRUNCATE);
    return true;
}

bool updater_is_allowed_download_host(const wchar_t *host) {
    if (!host || !host[0]) return false;
    static const wchar_t *const k_hosts[] = {
        L"api.github.com",
        L"github.com",
        L"objects.githubusercontent.com",
        L"release-assets.githubusercontent.com"
    };
    for (size_t i = 0; i < sizeof(k_hosts) / sizeof(k_hosts[0]); i++) {
        if (_wcsicmp(host, k_hosts[i]) == 0) return true;
    }
    return false;
}

bool updater_compute_sha256_hex(const uint8_t *data, size_t len, char out_hex[65]) {
    if (!out_hex) return false;
    out_hex[0] = '\0';
    HMODULE bc = LoadLibraryW(L"bcrypt.dll");
    if (!bc) return false;
    BCryptOpenAlgFn pOpenAlg = (BCryptOpenAlgFn)GetProcAddress(bc, "BCryptOpenAlgorithmProvider");
    BCryptCloseAlgFn pCloseAlg = (BCryptCloseAlgFn)GetProcAddress(bc, "BCryptCloseAlgorithmProvider");
    BCryptCreateHashFn pCreate = (BCryptCreateHashFn)GetProcAddress(bc, "BCryptCreateHash");
    BCryptHashDataFn pHash = (BCryptHashDataFn)GetProcAddress(bc, "BCryptHashData");
    BCryptFinishHashFn pFinish = (BCryptFinishHashFn)GetProcAddress(bc, "BCryptFinishHash");
    BCryptDestroyHashFn pDestroy = (BCryptDestroyHashFn)GetProcAddress(bc, "BCryptDestroyHash");
    bool ok = false;
    BCRYPT_ALG_HANDLE_U alg = NULL;
    BCRYPT_HASH_HANDLE_U hh = NULL;
    if (pOpenAlg && pCloseAlg && pCreate && pHash && pFinish && pDestroy &&
        pOpenAlg(&alg, L"SHA256", NULL, 0) == 0 &&
        pCreate(alg, &hh, NULL, 0, NULL, 0, 0) == 0) {
        ok = true;
        size_t pos = 0;
        while (pos < len) {
            ULONG chunk = (ULONG)((len - pos) > 0x40000000ULL ? 0x40000000U : (len - pos));
            if (pHash(hh, (PUCHAR)(data + pos), chunk, 0) != 0) { ok = false; break; }
            pos += chunk;
        }
        uint8_t digest[32] = {0};
        if (ok && pFinish(hh, digest, 32, 0) == 0) {
            static const char hx[] = "0123456789abcdef";
            for (int i = 0; i < 32; i++) {
                out_hex[i * 2]     = hx[(digest[i] >> 4) & 0xF];
                out_hex[i * 2 + 1] = hx[digest[i] & 0xF];
            }
            out_hex[64] = '\0';
        } else {
            ok = false;
        }
    }
    if (hh && pDestroy) pDestroy(hh);
    if (alg && pCloseAlg) pCloseAlg(alg, 0);
    FreeLibrary(bc);
    return ok;
}

bool updater_verify_sha256_in_sums(const char *sums_txt, const char *asset_name, const char *actual_hex) {
    if (!sums_txt || !asset_name || !asset_name[0] || !actual_hex || strlen(actual_hex) != 64) return false;
    const char *p = sums_txt;
    while (*p) {
        while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
        if (!*p) break;
        const char *ls = p;
        while (*p && *p != '\r' && *p != '\n') p++;
        size_t llen = (size_t)(p - ls);
        if (llen > 66) {
            const char *fn = ls + 64;
            while (fn < p && (*fn == ' ' || *fn == '\t' || *fn == '*')) fn++;
            size_t flen = (size_t)(p - fn);
            while (flen > 0 && (fn[flen - 1] == ' ' || fn[flen - 1] == '\t')) flen--;
            if (flen == strlen(asset_name) && _strnicmp(fn, asset_name, flen) == 0) {
                return (_strnicmp(ls, actual_hex, 64) == 0);
            }
        }
    }
    return false;
}

static bool split_https_url(const wchar_t *url, wchar_t *host, size_t host_cap, wchar_t *path, size_t path_cap) {
    if (!url || _wcsnicmp(url, L"https://", 8) != 0) return false;
    const wchar_t *hs = url + 8;
    const wchar_t *sl = wcschr(hs, L'/');
    size_t hlen = sl ? (size_t)(sl - hs) : wcslen(hs);
    if (hlen == 0 || hlen >= host_cap) return false;
    memcpy(host, hs, hlen * sizeof(wchar_t));
    host[hlen] = L'\0';
    if (sl) wcsncpy_s(path, path_cap, sl, _TRUNCATE);
    else wcscpy_s(path, path_cap, L"/");
    return true;
}

static bool is_installed_copy(void) {
    wchar_t exe[MAX_PATH * 2] = {0};
    DWORD n = GetModuleFileNameW(NULL, exe, MAX_PATH * 2);
    if (n == 0 || n >= MAX_PATH * 2) return false;
    wchar_t *sl = wcsrchr(exe, L'\\');
    if (!sl) return false;
    wcscpy_s(sl + 1, (size_t)(MAX_PATH * 2 - (sl + 1 - exe)), L"unins000.exe");
    return GetFileAttributesW(exe) != INVALID_FILE_ATTRIBUTES;
}

static bool winhttp_fetch_https(HMODULE wh, const wchar_t *start_url, const wchar_t *accept_hdr,
                                size_t max_bytes, uint8_t **out_buf, size_t *out_len, DWORD *out_http_status) {
    *out_buf = NULL; *out_len = 0;
    if (out_http_status) *out_http_status = 0;
    WinHttpOpenFn               pOpen   = (WinHttpOpenFn)GetProcAddress(wh, "WinHttpOpen");
    WinHttpConnectFn            pConn   = (WinHttpConnectFn)GetProcAddress(wh, "WinHttpConnect");
    WinHttpOpenRequestFn        pReq    = (WinHttpOpenRequestFn)GetProcAddress(wh, "WinHttpOpenRequest");
    WinHttpSendRequestFn        pSend   = (WinHttpSendRequestFn)GetProcAddress(wh, "WinHttpSendRequest");
    WinHttpReceiveResponseFn    pRecv   = (WinHttpReceiveResponseFn)GetProcAddress(wh, "WinHttpReceiveResponse");
    WinHttpQueryHeadersFn       pQryHdr = (WinHttpQueryHeadersFn)GetProcAddress(wh, "WinHttpQueryHeaders");
    WinHttpQueryDataAvailableFn pQryAv  = (WinHttpQueryDataAvailableFn)GetProcAddress(wh, "WinHttpQueryDataAvailable");
    WinHttpReadDataFn           pRead   = (WinHttpReadDataFn)GetProcAddress(wh, "WinHttpReadData");
    WinHttpSetTimeoutsFn        pTime   = (WinHttpSetTimeoutsFn)GetProcAddress(wh, "WinHttpSetTimeouts");
    WinHttpSetOptionFn          pOpt    = (WinHttpSetOptionFn)GetProcAddress(wh, "WinHttpSetOption");
    WinHttpCloseHandleFn        pClose  = (WinHttpCloseHandleFn)GetProcAddress(wh, "WinHttpCloseHandle");
    if (!pOpen || !pConn || !pReq || !pSend || !pRecv || !pQryHdr || !pQryAv || !pRead || !pClose) return false;

    wchar_t cur_url[1024];
    wcsncpy_s(cur_url, 1024, start_url, _TRUNCATE);
    bool ok = false;
    HINTERNET hSess = pOpen(L"NiroPDF-Native/" NIRO_VERSION_STR, WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!hSess) return false;
    if (pTime) pTime(hSess, 8000, 8000, 8000, 20000);

    for (int redir = 0; redir < 5; redir++) {
        wchar_t host[256] = {0}, path[1024] = {0};
        if (!split_https_url(cur_url, host, 256, path, 1024) || !updater_is_allowed_download_host(host)) break;
        HINTERNET hConn = pConn(hSess, host, INTERNET_DEFAULT_HTTPS_PORT, 0);
        if (!hConn) break;
        HINTERNET hReq = pReq(hConn, L"GET", path, NULL, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE);
        if (!hReq) { pClose(hConn); break; }
        if (pOpt) { DWORD pol = WINHTTP_OPTION_REDIRECT_POLICY_NEVER; pOpt(hReq, WINHTTP_OPTION_REDIRECT_POLICY, &pol, sizeof(pol)); }
        BOOL sent = pSend(hReq, accept_hdr, accept_hdr ? (DWORD)-1L : 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) && pRecv(hReq, NULL);
        if (!sent) { pClose(hReq); pClose(hConn); break; }
        DWORD status = 0, slen = sizeof(status);
        pQryHdr(hReq, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &status, &slen, WINHTTP_NO_HEADER_INDEX);
        if (out_http_status) *out_http_status = status;
        if (status == 301 || status == 302 || status == 303 || status == 307 || status == 308) {
            wchar_t loc[1024] = {0}; DWORD lbytes = sizeof(loc) - sizeof(wchar_t);
            BOOL got_l = pQryHdr(hReq, WINHTTP_QUERY_LOCATION, WINHTTP_HEADER_NAME_BY_INDEX, loc, &lbytes, WINHTTP_NO_HEADER_INDEX);
            pClose(hReq); pClose(hConn);
            if (!got_l || !loc[0]) break;
            wcsncpy_s(cur_url, 1024, loc, _TRUNCATE);
            continue;
        }
        if (status == 200) {
            uint8_t *buf = NULL; size_t blen = 0, bcap = 0;
            bool read_ok = true;
            for (;;) {
                DWORD avail = 0;
                if (!pQryAv(hReq, &avail) || avail == 0) break;
                if (blen + avail + 1 > max_bytes) { read_ok = false; break; }
                if (blen + avail + 1 > bcap) {
                    size_t ncap = bcap ? bcap * 2 : 16384;
                    while (ncap < blen + avail + 1) ncap *= 2;
                    uint8_t *nb = (uint8_t *)realloc(buf, ncap);
                    if (!nb) { read_ok = false; break; }
                    buf = nb; bcap = ncap;
                }
                DWORD rd = 0;
                if (!pRead(hReq, buf + blen, avail, &rd) || rd == 0) break;
                blen += rd;
            }
            if (read_ok && buf && blen > 0) { buf[blen] = 0; *out_buf = buf; *out_len = blen; ok = true; }
            else free(buf);
        }
        pClose(hReq); pClose(hConn);
        break;
    }
    pClose(hSess);
    return ok;
}

static void parse_semver(const char *s, int *maj, int *min, int *pat) {
    *maj = 0; *min = 0; *pat = 0;
    while (*s && !(*s >= '0' && *s <= '9')) s++;
    sscanf(s, "%d.%d.%d", maj, min, pat);
}

static int compare_semver(const char *a, const char *b) {
    int am, an, ap, bm, bn, bp;
    parse_semver(a, &am, &an, &ap);
    parse_semver(b, &bm, &bn, &bp);
    if (am != bm) return am - bm;
    if (an != bn) return an - bn;
    return ap - bp;
}

static DWORD WINAPI updater_thread_proc(LPVOID param) {
    HWND notify = (HWND)param;
    UpdateCheckResult *res = (UpdateCheckResult *)calloc(1, sizeof(UpdateCheckResult));
    if (!res) return 0;

    HMODULE wh = LoadLibraryW(L"winhttp.dll");
    if (!wh) {
        wcscpy_s(res->error_msg, 256, i18n_tr(STR_UPD_ERR_WINHTTP_LOAD));
        PostMessageW(notify, WM_APP_UPDATE_RESULT, 0, (LPARAM)res);
        return 0;
    }

    uint8_t *body = NULL; size_t body_len = 0; DWORD status = 0;
    if (!winhttp_fetch_https(wh, L"https://api.github.com/repos/Elnigro1553/niropdf/releases/latest",
                             L"Accept: application/vnd.github+json\r\n", 262144, &body, &body_len, &status)) {
        if (status != 0 && status != 200)
            swprintf(res->error_msg, 256, i18n_tr(STR_UPD_ERR_HTTP_FMT), (unsigned long)status);
        else
            wcscpy_s(res->error_msg, 256, i18n_tr(STR_UPD_ERR_NETWORK));
        goto done;
    }

    char tag_u8[64] = {0}, url_u8[512] = {0};
    if (!extract_json_string((const char *)body, "tag_name", tag_u8, sizeof(tag_u8))) {
        wcscpy_s(res->error_msg, 256, i18n_tr(STR_UPD_ERR_NO_VER));
        goto done;
    }
    extract_json_string((const char *)body, "html_url", url_u8, sizeof(url_u8));
    wchar_t *tag_w = niro_utf8_to_wide(tag_u8);
    if (tag_w) { wcsncpy_s(res->latest_tag, 32, tag_w, _TRUNCATE); free(tag_w); }
    wchar_t *url_w = niro_utf8_to_wide(url_u8[0] ? url_u8 : "https://github.com/Elnigro1553/niropdf/releases");
    if (url_w && niro_is_safe_release_url(url_w)) wcsncpy_s(res->release_url, 512, url_w, _TRUNCATE);
    else wcscpy_s(res->release_url, 512, L"https://github.com/Elnigro1553/niropdf/releases");
    free(url_w);

    bool prefer_setup = is_installed_copy();
    char aname[128] = {0}, aurl[512] = {0}, surl[512] = {0};
    if (updater_parse_release_assets_json((const char *)body, prefer_setup, aname, sizeof(aname), aurl, sizeof(aurl), surl, sizeof(surl))) {
        wchar_t *nw = niro_utf8_to_wide(aname), *uw = niro_utf8_to_wide(aurl), *sw = niro_utf8_to_wide(surl);
        if (nw) { wcsncpy_s(res->asset_name, 128, nw, _TRUNCATE); free(nw); }
        if (uw) { wcsncpy_s(res->asset_url, 512, uw, _TRUNCATE); free(uw); }
        if (sw) { wcsncpy_s(res->sha256_url, 512, sw, _TRUNCATE); free(sw); }
        res->is_installer_asset = (_strnicmp(aname, "NiroPdf-Native-Setup-", 21) == 0);
    }
    res->ok = true;
    int cmp = compare_semver(tag_u8, NIRO_VERSION_STR_A);
    bool install_ok = updater_is_install_complete_in_dir(NULL, NIRO_VER_MAJOR, NIRO_VER_MINOR, NIRO_VER_PATCH);
    res->is_repair = (!install_ok && cmp == 0);
    res->has_update = (cmp > 0) || res->is_repair;

    char notes_u8[640] = {0};
    if (extract_json_string((const char *)body, "body", notes_u8, sizeof(notes_u8)) && notes_u8[0]) {
        size_t bl = strlen(notes_u8);
        if (bl >= sizeof(notes_u8) - 2) {
            size_t back = bl;
            while (back > 0 && ((uint8_t)notes_u8[back - 1] & 0xC0) == 0x80) back--;
            if (back > 0 && ((uint8_t)notes_u8[back - 1] & 0x80) != 0) notes_u8[back - 1] = '\0';
        }
        wchar_t *nw = niro_utf8_to_wide(notes_u8);
        if (nw) {
            size_t o = 0;
            const wchar_t *p = nw;
            while (*p == L' ' || *p == L'\t' || *p == L'\r' || *p == L'\n') p++;
            while (*p && o < 300) {
                if (*p == L'\r') { p++; continue; }
                res->release_notes[o++] = *p++;
            }
            bool truncated = (*p != L'\0') || (bl >= sizeof(notes_u8) - 2);
            while (o > 0 && (res->release_notes[o - 1] == L' ' || res->release_notes[o - 1] == L'\t' || res->release_notes[o - 1] == L'\n')) o--;
            if (truncated && o > 0) {
                if (o >= 299) {
                    size_t sp = o;
                    while (sp > 200 && res->release_notes[sp - 1] != L' ' && res->release_notes[sp - 1] != L'\n') sp--;
                    if (sp > 200) o = sp - 1;
                }
                while (o > 0 && (res->release_notes[o - 1] == L' ' || res->release_notes[o - 1] == L'\n')) o--;
                res->release_notes[o++] = L'…';
            }
            res->release_notes[o] = L'\0';
            free(nw);
        }
    }

done:
    free(body);
    FreeLibrary(wh);
    if (IsWindow(notify)) PostMessageW(notify, WM_APP_UPDATE_RESULT, 0, (LPARAM)res);
    else free(res);
    return 0;
}

typedef struct ApplyCtx {
    HWND notify;
    UpdateCheckResult info;
} ApplyCtx;

static volatile LONG g_updater_cancel = 0;

void updater_cancel_download(void) {
    InterlockedExchange(&g_updater_cancel, 1);
}

static bool winhttp_stream_to_file_sha256(HMODULE wh, const wchar_t *start_url, const wchar_t *dest_path,
                                          size_t max_bytes, HWND notify,
                                          char out_hex[65], bool *out_cancelled) {
    if (out_hex) out_hex[0] = '\0';
    if (out_cancelled) *out_cancelled = false;
    WinHttpOpenFn               pOpen   = (WinHttpOpenFn)GetProcAddress(wh, "WinHttpOpen");
    WinHttpConnectFn            pConn   = (WinHttpConnectFn)GetProcAddress(wh, "WinHttpConnect");
    WinHttpOpenRequestFn        pReq    = (WinHttpOpenRequestFn)GetProcAddress(wh, "WinHttpOpenRequest");
    WinHttpSendRequestFn        pSend   = (WinHttpSendRequestFn)GetProcAddress(wh, "WinHttpSendRequest");
    WinHttpReceiveResponseFn    pRecv   = (WinHttpReceiveResponseFn)GetProcAddress(wh, "WinHttpReceiveResponse");
    WinHttpQueryHeadersFn       pQryHdr = (WinHttpQueryHeadersFn)GetProcAddress(wh, "WinHttpQueryHeaders");
    WinHttpQueryDataAvailableFn pQryAv  = (WinHttpQueryDataAvailableFn)GetProcAddress(wh, "WinHttpQueryDataAvailable");
    WinHttpReadDataFn           pRead   = (WinHttpReadDataFn)GetProcAddress(wh, "WinHttpReadData");
    WinHttpSetTimeoutsFn        pTime   = (WinHttpSetTimeoutsFn)GetProcAddress(wh, "WinHttpSetTimeouts");
    WinHttpSetOptionFn          pOpt    = (WinHttpSetOptionFn)GetProcAddress(wh, "WinHttpSetOption");
    WinHttpCloseHandleFn        pClose  = (WinHttpCloseHandleFn)GetProcAddress(wh, "WinHttpCloseHandle");
    if (!pOpen || !pConn || !pReq || !pSend || !pRecv || !pQryHdr || !pQryAv || !pRead || !pClose) return false;

    HMODULE bc = LoadLibraryW(L"bcrypt.dll");
    if (!bc) return false;
    BCryptOpenAlgFn    pOpenAlg  = (BCryptOpenAlgFn)GetProcAddress(bc, "BCryptOpenAlgorithmProvider");
    BCryptCloseAlgFn   pCloseAlg = (BCryptCloseAlgFn)GetProcAddress(bc, "BCryptCloseAlgorithmProvider");
    BCryptCreateHashFn pCreate   = (BCryptCreateHashFn)GetProcAddress(bc, "BCryptCreateHash");
    BCryptHashDataFn   pHash     = (BCryptHashDataFn)GetProcAddress(bc, "BCryptHashData");
    BCryptFinishHashFn pFinish   = (BCryptFinishHashFn)GetProcAddress(bc, "BCryptFinishHash");
    BCryptDestroyHashFn pDestroy = (BCryptDestroyHashFn)GetProcAddress(bc, "BCryptDestroyHash");
    BCRYPT_ALG_HANDLE_U alg = NULL;
    BCRYPT_HASH_HANDLE_U hh = NULL;
    if (!pOpenAlg || !pCloseAlg || !pCreate || !pHash || !pFinish || !pDestroy ||
        pOpenAlg(&alg, L"SHA256", NULL, 0) != 0 ||
        pCreate(alg, &hh, NULL, 0, NULL, 0, 0) != 0) {
        if (hh && pDestroy) pDestroy(hh);
        if (alg && pCloseAlg) pCloseAlg(alg, 0);
        FreeLibrary(bc);
        return false;
    }

    wchar_t cur_url[1024];
    wcsncpy_s(cur_url, 1024, start_url, _TRUNCATE);
    bool ok = false;
    HINTERNET hSess = pOpen(L"NiroPDF-Native/" NIRO_VERSION_STR, WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!hSess) goto cleanup_bc;
    if (pTime) pTime(hSess, 8000, 8000, 8000, 20000);

    for (int redir = 0; redir < 5; redir++) {
        if (InterlockedCompareExchange(&g_updater_cancel, 0, 0)) {
            if (out_cancelled) *out_cancelled = true;
            break;
        }
        wchar_t host[256] = {0}, path[1024] = {0};
        if (!split_https_url(cur_url, host, 256, path, 1024) || !updater_is_allowed_download_host(host)) break;
        HINTERNET hConn = pConn(hSess, host, INTERNET_DEFAULT_HTTPS_PORT, 0);
        if (!hConn) break;
        HINTERNET hReq = pReq(hConn, L"GET", path, NULL, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE);
        if (!hReq) { pClose(hConn); break; }
        if (pOpt) { DWORD pol = WINHTTP_OPTION_REDIRECT_POLICY_NEVER; pOpt(hReq, WINHTTP_OPTION_REDIRECT_POLICY, &pol, sizeof(pol)); }
        BOOL sent = pSend(hReq, NULL, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) && pRecv(hReq, NULL);
        if (!sent) { pClose(hReq); pClose(hConn); break; }
        DWORD status = 0, slen = sizeof(status);
        pQryHdr(hReq, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &status, &slen, WINHTTP_NO_HEADER_INDEX);
        if (status == 301 || status == 302 || status == 303 || status == 307 || status == 308) {
            wchar_t loc[1024] = {0}; DWORD lbytes = sizeof(loc) - sizeof(wchar_t);
            BOOL got_l = pQryHdr(hReq, WINHTTP_QUERY_LOCATION, WINHTTP_HEADER_NAME_BY_INDEX, loc, &lbytes, WINHTTP_NO_HEADER_INDEX);
            pClose(hReq); pClose(hConn);
            if (!got_l || !loc[0]) break;
            wcsncpy_s(cur_url, 1024, loc, _TRUNCATE);
            continue;
        }
        if (status == 200) {
            uint64_t total_expected = 0;
            wchar_t cl_buf[64] = {0}; DWORD cl_bytes = sizeof(cl_buf) - sizeof(wchar_t);
            if (pQryHdr(hReq, WINHTTP_QUERY_CONTENT_LENGTH, WINHTTP_HEADER_NAME_BY_INDEX, cl_buf, &cl_bytes, WINHTTP_NO_HEADER_INDEX)) {
                total_expected = (uint64_t)_wcstoui64(cl_buf, NULL, 10);
            }
            HANDLE hf = CreateFileW(dest_path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
            uint8_t *chunk = (uint8_t *)malloc(65536);
            if (hf != INVALID_HANDLE_VALUE && chunk) {
                uint64_t got_total = 0;
                int last_pct = -2;
                bool stream_ok = true;
                for (;;) {
                    if (InterlockedCompareExchange(&g_updater_cancel, 0, 0)) {
                        if (out_cancelled) *out_cancelled = true;
                        stream_ok = false;
                        break;
                    }
                    DWORD avail = 0;
                    if (!pQryAv(hReq, &avail) || avail == 0) break;
                    DWORD want = avail > 65536 ? 65536 : avail;
                    if (got_total + want > (uint64_t)max_bytes) { stream_ok = false; break; }
                    DWORD rd = 0;
                    if (!pRead(hReq, chunk, want, &rd) || rd == 0) break;
                    DWORD wr = 0;
                    if (!WriteFile(hf, chunk, rd, &wr, NULL) || wr != rd || pHash(hh, chunk, rd, 0) != 0) {
                        stream_ok = false;
                        break;
                    }
                    got_total += rd;
                    if (notify && IsWindow(notify)) {
                        int pct = (total_expected > 0) ? (int)((got_total * 100ULL) / total_expected) : -1;
                        if (pct > 100) pct = 100;
                        if (pct != last_pct && (pct < 0 || pct >= last_pct + 2 || pct == 100)) {
                            last_pct = pct;
                            PostMessageW(notify, WM_APP_UPDATE_PROGRESS, (WPARAM)pct, (LPARAM)got_total);
                        }
                    }
                }
                if (stream_ok && got_total > 0) {
                    FlushFileBuffers(hf);
                    uint8_t digest[32] = {0};
                    if (pFinish(hh, digest, 32, 0) == 0 && out_hex) {
                        static const char hx[] = "0123456789abcdef";
                        for (int i = 0; i < 32; i++) {
                            out_hex[i * 2]     = hx[(digest[i] >> 4) & 0xF];
                            out_hex[i * 2 + 1] = hx[digest[i] & 0xF];
                        }
                        out_hex[64] = '\0';
                        ok = true;
                    }
                }
            }
            free(chunk);
            if (hf != INVALID_HANDLE_VALUE) CloseHandle(hf);
            if (!ok) DeleteFileW(dest_path);
        }
        pClose(hReq); pClose(hConn);
        break;
    }
    pClose(hSess);
cleanup_bc:
    if (hh && pDestroy) pDestroy(hh);
    if (alg && pCloseAlg) pCloseAlg(alg, 0);
    FreeLibrary(bc);
    return ok;
}

static DWORD WINAPI updater_apply_proc(LPVOID param) {
    ApplyCtx *ac = (ApplyCtx *)param;
    UpdateApplyResult *ar = (UpdateApplyResult *)calloc(1, sizeof(UpdateApplyResult));
    if (!ar) { free(ac); return 0; }
    InterlockedExchange(&g_updater_cancel, 0);

    HMODULE wh = LoadLibraryW(L"winhttp.dll");
    uint8_t *sums = NULL;
    size_t sums_len = 0;
    wchar_t tmp[MAX_PATH] = {0}, udir[MAX_PATH * 2], zpath[MAX_PATH * 2], sdir[MAX_PATH * 2];
    GetTempPathW(MAX_PATH, tmp);
    swprintf_s(udir, MAX_PATH * 2, L"%sniro_update_%lu", tmp, (unsigned long)GetCurrentProcessId());
    swprintf_s(sdir, MAX_PATH * 2, L"%s\\stage", udir);
    swprintf_s(zpath, MAX_PATH * 2, L"%s\\pkg.zip", udir);
    CreateDirectoryW(udir, NULL);
    CreateDirectoryW(sdir, NULL);

    if (!wh) { wcscpy_s(ar->error_msg, 256, i18n_tr(STR_UPD_ERR_WINHTTP_LOAD)); goto done; }

    /* Check portable directory write permissions BEFORE downloading / closing */
    if (!ac->info.is_installer_asset) {
        wchar_t exe[MAX_PATH * 2] = {0}, probe[MAX_PATH * 2] = {0};
        DWORD en = GetModuleFileNameW(NULL, exe, MAX_PATH * 2);
        wchar_t *sl = (en > 0 && en < MAX_PATH * 2) ? wcsrchr(exe, L'\\') : NULL;
        if (!sl) { wcscpy_s(ar->error_msg, 256, L"No se pudo verificar la carpeta de NiroPDF."); goto done; }
        *sl = L'\0';
        swprintf_s(probe, MAX_PATH * 2, L"%s\\.niro_write_test", exe);
        HANDLE hp = CreateFileW(probe, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_TEMPORARY, NULL);
        if (hp == INVALID_HANDLE_VALUE) {
            wcscpy_s(ar->error_msg, 256, i18n_is_en()
                ? L"No write permission in the NiroPDF folder. Move the portable copy or use the installer."
                : L"Sin permisos de escritura en la carpeta de NiroPDF. Mueve la copia portable o usa el instalador.");
            goto done;
        }
        CloseHandle(hp);
        DeleteFileW(probe);
    }

    if (!winhttp_fetch_https(wh, ac->info.sha256_url, NULL, 65536, &sums, &sums_len, NULL)) {
        wcscpy_s(ar->error_msg, 256, i18n_tr(STR_UPD_ERR_NETWORK));
        goto done;
    }

    char actual_hex[65] = {0};
    bool cancelled = false;
    if (!winhttp_stream_to_file_sha256(wh, ac->info.asset_url, zpath, 64u * 1024u * 1024u,
                                       ac->notify, actual_hex, &cancelled)) {
        if (cancelled) ar->cancelled = true;
        else wcscpy_s(ar->error_msg, 256, i18n_tr(STR_UPD_ERR_NETWORK));
        goto done;
    }
    char *asset_u8 = niro_wide_to_utf8(ac->info.asset_name);
    bool verified = asset_u8 && updater_verify_sha256_in_sums((const char *)sums, asset_u8, actual_hex);
    free(asset_u8);
    if (!verified) {
        DeleteFileW(zpath);
        wcscpy_s(ar->error_msg, 256, i18n_tr(STR_MSG_UPDATE_VERIFY_FAIL));
        goto done;
    }

    /* Extract using built-in Windows 10/11 tar.exe */
    wchar_t tar_cmd[MAX_PATH * 4];
    swprintf_s(tar_cmd, MAX_PATH * 4, L"tar.exe -xf \"%s\" -C \"%s\"", zpath, sdir);
    STARTUPINFOW si; memset(&si, 0, sizeof(si)); si.cb = sizeof(si);
    PROCESS_INFORMATION pi; memset(&pi, 0, sizeof(pi));
    if (!CreateProcessW(NULL, tar_cmd, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi)) {
        wcscpy_s(ar->error_msg, 256, L"No se pudo extraer el paquete ZIP.");
        goto done;
    }
    DWORD wr_t = WaitForSingleObject(pi.hProcess, 30000);
    DWORD tcode = 1;
    if (wr_t == WAIT_TIMEOUT) {
        TerminateProcess(pi.hProcess, 1);
        WaitForSingleObject(pi.hProcess, 2000);
    } else {
        GetExitCodeProcess(pi.hProcess, &tcode);
    }
    CloseHandle(pi.hThread); CloseHandle(pi.hProcess);
    if (tcode != 0) { wcscpy_s(ar->error_msg, 256, L"Error al descomprimir la actualizacion."); goto done; }

    if (ac->info.is_installer_asset) {
        wchar_t pat[MAX_PATH * 2]; swprintf_s(pat, MAX_PATH * 2, L"%s\\NiroPdf-Native-Setup-*.exe", sdir);
        WIN32_FIND_DATAW fd; HANDLE hfind = FindFirstFileW(pat, &fd);
        if (hfind == INVALID_HANDLE_VALUE) { wcscpy_s(ar->error_msg, 256, L"Instalador no encontrado en el ZIP."); goto done; }
        wchar_t setup_exe[MAX_PATH * 2], setup_cmd[MAX_PATH * 2 + 128];
        swprintf_s(setup_exe, MAX_PATH * 2, L"%s\\%s", sdir, fd.cFileName);
        FindClose(hfind);
        swprintf_s(setup_cmd, MAX_PATH * 2 + 128, L"\"%s\" /SILENT /CLOSEAPPLICATIONS /RESTARTAPPLICATIONS", setup_exe);
        memset(&si, 0, sizeof(si)); si.cb = sizeof(si); memset(&pi, 0, sizeof(pi));
        if (!CreateProcessW(setup_exe, setup_cmd, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi)) {
            wcscpy_s(ar->error_msg, 256, L"No se pudo iniciar el instalador.");
            goto done;
        }
        CloseHandle(pi.hThread); CloseHandle(pi.hProcess);
        ar->ok = true; ar->should_exit = true;
    } else {
        /* Portable atomic update: stage *.new + size check -> backup *.bak -> atomic move /Y -> rollback on failure */
        wchar_t exe[MAX_PATH * 2] = {0}, app_dir[MAX_PATH * 2] = {0}, bat[MAX_PATH * 2];
        GetModuleFileNameW(NULL, exe, MAX_PATH * 2);
        wcscpy_s(app_dir, MAX_PATH * 2, exe);
        wchar_t *sl = wcsrchr(app_dir, L'\\'); if (sl) *sl = L'\0';
        swprintf_s(bat, MAX_PATH * 2, L"%s\\apply_update.cmd", udir);
        char btxt[4096];
        char *s8 = niro_wide_to_utf8(sdir), *a8 = niro_wide_to_utf8(app_dir), *e8 = niro_wide_to_utf8(exe), *u8 = niro_wide_to_utf8(udir);
        int bn = snprintf(btxt, sizeof(btxt),
            "@echo off\r\n"
            "chcp 65001 >NUL\r\n"
            "setlocal enabledelayedexpansion\r\n"
            "set \"PID=%lu\"\r\n"
            "set \"SRC=%s\"\r\n"
            "set \"DST=%s\"\r\n"
            "set \"TRIES=0\"\r\n"
            ":wait\r\n"
            "set /a TRIES+=1\r\n"
            "if !TRIES! GTR 30 goto :relaunch\r\n"
            "tasklist /NH /FO CSV /FI \"PID eq !PID!\" 2>NUL | findstr /C:\"\\\"!PID!\\\"\" >NUL\r\n"
            "if not errorlevel 1 (timeout /t 1 /nobreak >NUL & goto :wait)\r\n"
            "for %%%%F in (niro_sig.dll niro_fallback.exe niropdf.exe) do (\r\n"
            "  if exist \"!SRC!\\%%%%F\" (\r\n"
            "    copy /Y \"!SRC!\\%%%%F\" \"!DST!\\%%%%F.new\" >NUL\r\n"
            "    if errorlevel 1 goto :fail_stage\r\n"
            "    for %%%%A in (\"!SRC!\\%%%%F\") do set \"S1=%%%%~zA\"\r\n"
            "    for %%%%A in (\"!DST!\\%%%%F.new\") do set \"S2=%%%%~zA\"\r\n"
            "    if \"!S1!\"==\"\" goto :fail_stage\r\n"
            "    if not \"!S1!\"==\"!S2!\" goto :fail_stage\r\n"
            "  )\r\n"
            ")\r\n"
            "for %%%%F in (niro_sig.dll niro_fallback.exe niropdf.exe) do (\r\n"
            "  if exist \"!DST!\\%%%%F.new\" (\r\n"
            "    if exist \"!DST!\\%%%%F\" (\r\n"
            "      set \"MVOK=0\"\r\n"
            "      for /L %%%%R in (1,1,5) do (\r\n"
            "        if \"!MVOK!\"==\"0\" (\r\n"
            "          move /Y \"!DST!\\%%%%F\" \"!DST!\\%%%%F.bak\" >NUL 2>NUL\r\n"
            "          if not errorlevel 1 (set \"MVOK=1\") else (timeout /t 1 /nobreak >NUL)\r\n"
            "        )\r\n"
            "      )\r\n"
            "      if \"!MVOK!\"==\"0\" goto :rollback\r\n"
            "    )\r\n"
            "    move /Y \"!DST!\\%%%%F.new\" \"!DST!\\%%%%F\" >NUL\r\n"
            "    if errorlevel 1 goto :rollback\r\n"
            "  )\r\n"
            ")\r\n"
            "for %%%%F in (niro_sig.dll niro_fallback.exe niropdf.exe) do (\r\n"
            "  if exist \"!DST!\\%%%%F.bak\" del /F /Q \"!DST!\\%%%%F.bak\" >NUL\r\n"
            ")\r\n"
            "goto :relaunch\r\n"
            ":rollback\r\n"
            "for %%%%F in (niropdf.exe niro_fallback.exe niro_sig.dll) do (\r\n"
            "  if exist \"!DST!\\%%%%F.bak\" move /Y \"!DST!\\%%%%F.bak\" \"!DST!\\%%%%F\" >NUL\r\n"
            ")\r\n"
            ":fail_stage\r\n"
            "for %%%%F in (niro_sig.dll niro_fallback.exe niropdf.exe) do (\r\n"
            "  if exist \"!DST!\\%%%%F.new\" del /F /Q \"!DST!\\%%%%F.new\" >NUL\r\n"
            ")\r\n"
            ":relaunch\r\n"
            "start \"\" \"%s\"\r\n"
            "rmdir /S /Q \"%s\"\r\n",
            (unsigned long)GetCurrentProcessId(), s8, a8, e8, u8);
        free(s8); free(a8); free(e8); free(u8);
        HANDLE hb = CreateFileW(bat, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
        if (hb == INVALID_HANDLE_VALUE) { wcscpy_s(ar->error_msg, 256, L"No se pudo preparar reinicio."); goto done; }
        DWORD bw = 0; WriteFile(hb, btxt, (DWORD)(bn > 0 ? bn : 0), &bw, NULL);
        FlushFileBuffers(hb);
        CloseHandle(hb);
        wchar_t cmd[MAX_PATH * 2 + 32];
        swprintf_s(cmd, MAX_PATH * 2 + 32, L"cmd.exe /c \"%s\"", bat);
        memset(&si, 0, sizeof(si)); si.cb = sizeof(si); memset(&pi, 0, sizeof(pi));
        if (CreateProcessW(NULL, cmd, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi)) {
            CloseHandle(pi.hThread); CloseHandle(pi.hProcess);
            ar->ok = true; ar->should_exit = true;
        } else {
            wcscpy_s(ar->error_msg, 256, L"No se pudo lanzar el actualizador.");
        }
    }

done:
    free(sums);
    if (wh) FreeLibrary(wh);
    if (IsWindow(ac->notify)) PostMessageW(ac->notify, WM_APP_UPDATE_APPLY_STATUS, 0, (LPARAM)ar);
    else free(ar);
    free(ac);
    return 0;
}

static void delete_dir_files_shallow(const wchar_t *dir) {
    wchar_t pat[MAX_PATH * 2];
    swprintf_s(pat, MAX_PATH * 2, L"%s\\*", dir);
    WIN32_FIND_DATAW fd;
    HANDLE hf = FindFirstFileW(pat, &fd);
    if (hf == INVALID_HANDLE_VALUE) return;
    do {
        if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0) continue;
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
        wchar_t fp[MAX_PATH * 2];
        swprintf_s(fp, MAX_PATH * 2, L"%s\\%s", dir, fd.cFileName);
        DeleteFileW(fp);
    } while (FindNextFileW(hf, &fd));
    FindClose(hf);
}

static void cleanup_orphan_update_temp_dirs(void) {
    wchar_t tmp[MAX_PATH] = {0}, pat[MAX_PATH * 2];
    DWORD tn = GetTempPathW(MAX_PATH, tmp);
    if (tn == 0 || tn >= MAX_PATH) return;
    swprintf_s(pat, MAX_PATH * 2, L"%sniro_update_*", tmp);
    DWORD self_pid = GetCurrentProcessId();
    WIN32_FIND_DATAW fd;
    HANDLE hf = FindFirstFileW(pat, &fd);
    if (hf == INVALID_HANDLE_VALUE) return;
    do {
        if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) continue;
        const wchar_t *digits = fd.cFileName + 12; /* after "niro_update_" */
        if (!digits[0]) continue;
        wchar_t *endp = NULL;
        unsigned long pid = wcstoul(digits, &endp, 10);
        if (!endp || *endp != L'\0' || pid == 0 || (DWORD)pid == self_pid) continue;
        HANDLE hp = OpenProcess(SYNCHRONIZE, FALSE, (DWORD)pid);
        if (hp) {
            DWORD wr = WaitForSingleObject(hp, 0);
            CloseHandle(hp);
            if (wr == WAIT_TIMEOUT) continue;
        } else if (GetLastError() == ERROR_ACCESS_DENIED) {
            continue;
        }
        wchar_t sub[MAX_PATH * 2], sdir[MAX_PATH * 2];
        swprintf_s(sub, MAX_PATH * 2, L"%s%s", tmp, fd.cFileName);
        swprintf_s(sdir, MAX_PATH * 2, L"%s\\stage", sub);
        delete_dir_files_shallow(sdir);
        RemoveDirectoryW(sdir);
        delete_dir_files_shallow(sub);
        RemoveDirectoryW(sub);
    } while (FindNextFileW(hf, &fd));
    FindClose(hf);
}

void updater_recover_leftovers_in_dir(const wchar_t *app_dir_or_null) {
    bool is_default_dir = (!app_dir_or_null || !app_dir_or_null[0]);
    if (is_default_dir) cleanup_orphan_update_temp_dirs();
    wchar_t dir[MAX_PATH * 2] = {0};
    if (!is_default_dir) {
        wcsncpy_s(dir, MAX_PATH * 2, app_dir_or_null, _TRUNCATE);
    } else {
        DWORD n = GetModuleFileNameW(NULL, dir, MAX_PATH * 2);
        if (n == 0 || n >= MAX_PATH * 2) return;
        wchar_t *sl = wcsrchr(dir, L'\\');
        if (!sl) return;
        *sl = L'\0';
    }
    static const wchar_t *const files[3] = { L"niropdf.exe", L"niro_fallback.exe", L"niro_sig.dll" };
    for (int i = 0; i < 3; i++) {
        wchar_t live[MAX_PATH * 2], pnew[MAX_PATH * 2], pbak[MAX_PATH * 2];
        swprintf_s(live, MAX_PATH * 2, L"%s\\%s", dir, files[i]);
        swprintf_s(pnew, MAX_PATH * 2, L"%s\\%s.new", dir, files[i]);
        swprintf_s(pbak, MAX_PATH * 2, L"%s\\%s.bak", dir, files[i]);
        DeleteFileW(pnew);
        if (GetFileAttributesW(pbak) != INVALID_FILE_ATTRIBUTES) {
            if (GetFileAttributesW(live) == INVALID_FILE_ATTRIBUTES) {
                MoveFileExW(pbak, live, MOVEFILE_REPLACE_EXISTING);
            } else {
                DeleteFileW(pbak);
            }
        }
    }
}

bool updater_is_install_complete_in_dir(const wchar_t *app_dir_or_null, int exp_maj, int exp_min, int exp_pat) {
    wchar_t dir[MAX_PATH * 2] = {0};
    if (app_dir_or_null && app_dir_or_null[0]) {
        wcsncpy_s(dir, MAX_PATH * 2, app_dir_or_null, _TRUNCATE);
    } else {
        DWORD n = GetModuleFileNameW(NULL, dir, MAX_PATH * 2);
        if (n == 0 || n >= MAX_PATH * 2) return false;
        wchar_t *sl = wcsrchr(dir, L'\\');
        if (!sl) return false;
        *sl = L'\0';
    }
    typedef DWORD(WINAPI *GetVerSizeFn)(LPCWSTR, LPDWORD);
    typedef BOOL(WINAPI *GetVerInfoFn)(LPCWSTR, DWORD, DWORD, LPVOID);
    typedef BOOL(WINAPI *VerQueryFn)(LPCVOID, LPCWSTR, LPVOID *, PUINT);
    typedef struct { DWORD dwSignature, dwStrucVersion, dwFileVersionMS, dwFileVersionLS; } NiroFixedVer;

    HMODULE vd = LoadLibraryW(L"version.dll");
    if (!vd) return true; /* If system DLL missing, avoid nagging with false updates */
    GetVerSizeFn pSize  = (GetVerSizeFn)GetProcAddress(vd, "GetFileVersionInfoSizeW");
    GetVerInfoFn pInfo  = (GetVerInfoFn)GetProcAddress(vd, "GetFileVersionInfoW");
    VerQueryFn   pQuery = (VerQueryFn)GetProcAddress(vd, "VerQueryValueW");
    bool ok = true;
    static const wchar_t *const comps[2] = { L"niro_fallback.exe", L"niro_sig.dll" };
    for (int i = 0; i < 2; i++) {
        wchar_t path[MAX_PATH * 2];
        swprintf_s(path, MAX_PATH * 2, L"%s\\%s", dir, comps[i]);
        if (GetFileAttributesW(path) == INVALID_FILE_ATTRIBUTES) { ok = false; break; }
        if (!pSize || !pInfo || !pQuery) continue;
        DWORD dummy = 0, sz = pSize(path, &dummy);
        if (sz == 0 || sz > 262144) { ok = false; break; }
        void *buf = malloc(sz);
        if (!buf) { ok = false; break; }
        bool match = false;
        if (pInfo(path, 0, sz, buf)) {
            NiroFixedVer *fv = NULL;
            UINT fv_len = 0;
            if (pQuery(buf, L"\\", (LPVOID *)&fv, &fv_len) && fv && fv_len >= sizeof(NiroFixedVer) &&
                fv->dwSignature == 0xFEEF04BDu) {
                int mj = (int)HIWORD(fv->dwFileVersionMS);
                int mn = (int)LOWORD(fv->dwFileVersionMS);
                int pt = (int)HIWORD(fv->dwFileVersionLS);
                match = (mj == exp_maj && mn == exp_min && pt == exp_pat);
            }
        }
        free(buf);
        if (!match) { ok = false; break; }
    }
    FreeLibrary(vd);
    return ok;
}

void updater_check_async(HWND notify_hwnd) {
    if (!notify_hwnd) return;
    HANDLE h = CreateThread(NULL, 0, updater_thread_proc, (LPVOID)notify_hwnd, 0, NULL);
    if (h) CloseHandle(h);
}

void updater_download_and_apply_async(HWND notify_hwnd, const UpdateCheckResult *info) {
    if (!notify_hwnd || !info || !info->asset_url[0] || !info->sha256_url[0]) return;
    ApplyCtx *ac = (ApplyCtx *)calloc(1, sizeof(ApplyCtx));
    if (!ac) return;
    ac->notify = notify_hwnd;
    ac->info = *info;
    HANDLE h = CreateThread(NULL, 0, updater_apply_proc, ac, 0, NULL);
    if (h) CloseHandle(h);
    else free(ac);
}
