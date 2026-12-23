#include "updater.h"

typedef void *HINTERNET;
typedef WORD INTERNET_PORT;

#define WINHTTP_ACCESS_TYPE_DEFAULT_PROXY  0
#define WINHTTP_NO_PROXY_NAME              NULL
#define WINHTTP_NO_PROXY_BYPASS            NULL
#define WINHTTP_NO_REFERER                 NULL
#define WINHTTP_DEFAULT_ACCEPT_TYPES       NULL
#define WINHTTP_FLAG_SECURE                0x00800000
#define WINHTTP_NO_ADDITIONAL_HEADERS      NULL
#define WINHTTP_NO_REQUEST_DATA            NULL
#define WINHTTP_QUERY_STATUS_CODE          19
#define WINHTTP_QUERY_FLAG_NUMBER          0x20000000
#define WINHTTP_HEADER_NAME_BY_INDEX       NULL
#define WINHTTP_NO_HEADER_INDEX            NULL
#define INTERNET_DEFAULT_HTTPS_PORT        443

typedef HINTERNET(WINAPI *WinHttpOpenFn)(LPCWSTR, DWORD, LPCWSTR, LPCWSTR, DWORD);
typedef HINTERNET(WINAPI *WinHttpConnectFn)(HINTERNET, LPCWSTR, INTERNET_PORT, DWORD);
typedef HINTERNET(WINAPI *WinHttpOpenRequestFn)(HINTERNET, LPCWSTR, LPCWSTR, LPCWSTR, LPCWSTR, LPCWSTR *, DWORD);
typedef BOOL(WINAPI *WinHttpSendRequestFn)(HINTERNET, LPCWSTR, DWORD, LPVOID, DWORD, DWORD, DWORD_PTR);
typedef BOOL(WINAPI *WinHttpReceiveResponseFn)(HINTERNET, LPVOID);
typedef BOOL(WINAPI *WinHttpQueryHeadersFn)(HINTERNET, DWORD, LPCWSTR, LPVOID, LPDWORD, LPDWORD);
typedef BOOL(WINAPI *WinHttpQueryDataAvailableFn)(HINTERNET, LPDWORD);
typedef BOOL(WINAPI *WinHttpReadDataFn)(HINTERNET, LPVOID, DWORD, LPDWORD);
typedef BOOL(WINAPI *WinHttpSetTimeoutsFn)(HINTERNET, int, int, int, int);
typedef BOOL(WINAPI *WinHttpCloseHandleFn)(HINTERNET);

static bool extract_json_string(const char *json, const char *key, char *out, size_t cap) {
    char pat[64];
    snprintf(pat, sizeof(pat), "\"%s\"", key);
    const char *p = strstr(json, pat);
    if (!p) return false;
    p += strlen(pat);
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
    if (*p != ':') return false;
    p++;
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
    if (*p != '"') return false;
    p++;
    size_t n = 0;
    while (*p && *p != '"' && n + 1 < cap) {
        if (*p == '\\' && *(p + 1)) {
            p++;
            if (*p == 'n') out[n++] = '\n';
            else if (*p == 'r') out[n++] = '\r';
            else if (*p == 't') out[n++] = '\t';
            else out[n++] = *p;
            p++;
        } else {
            out[n++] = *p++;
        }
    }
    out[n] = '\0';
    return true;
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
        wcscpy_s(res->error_msg, 256, L"No se pudo cargar WinHTTP.");
        PostMessageW(notify, WM_APP_UPDATE_RESULT, 0, (LPARAM)res);
        return 0;
    }

    WinHttpOpenFn               pOpen   = (WinHttpOpenFn)GetProcAddress(wh, "WinHttpOpen");
    WinHttpConnectFn            pConn   = (WinHttpConnectFn)GetProcAddress(wh, "WinHttpConnect");
    WinHttpOpenRequestFn        pReq    = (WinHttpOpenRequestFn)GetProcAddress(wh, "WinHttpOpenRequest");
    WinHttpSendRequestFn        pSend   = (WinHttpSendRequestFn)GetProcAddress(wh, "WinHttpSendRequest");
    WinHttpReceiveResponseFn    pRecv   = (WinHttpReceiveResponseFn)GetProcAddress(wh, "WinHttpReceiveResponse");
    WinHttpQueryHeadersFn       pQryHdr = (WinHttpQueryHeadersFn)GetProcAddress(wh, "WinHttpQueryHeaders");
    WinHttpQueryDataAvailableFn pQryAv  = (WinHttpQueryDataAvailableFn)GetProcAddress(wh, "WinHttpQueryDataAvailable");
    WinHttpReadDataFn           pRead   = (WinHttpReadDataFn)GetProcAddress(wh, "WinHttpReadData");
    WinHttpSetTimeoutsFn        pTime   = (WinHttpSetTimeoutsFn)GetProcAddress(wh, "WinHttpSetTimeouts");
    WinHttpCloseHandleFn        pClose  = (WinHttpCloseHandleFn)GetProcAddress(wh, "WinHttpCloseHandle");

    if (!pOpen || !pConn || !pReq || !pSend || !pRecv || !pQryHdr || !pQryAv || !pRead || !pClose) {
        wcscpy_s(res->error_msg, 256, L"WinHTTP no está disponible en este sistema.");
        FreeLibrary(wh);
        PostMessageW(notify, WM_APP_UPDATE_RESULT, 0, (LPARAM)res);
        return 0;
    }

    HINTERNET hSess = NULL, hConn = NULL, hReq = NULL;
    char *body = NULL;
    size_t body_len = 0, body_cap = 0;

    hSess = pOpen(L"NiroPDF-Native/2.0", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!hSess) {
        wcscpy_s(res->error_msg, 256, L"No se pudo iniciar la sesión de red.");
        goto done;
    }
    if (pTime) pTime(hSess, 6000, 6000, 6000, 8000);

    hConn = pConn(hSess, L"api.github.com", INTERNET_DEFAULT_HTTPS_PORT, 0);
    if (!hConn) {
        wcscpy_s(res->error_msg, 256, L"No se pudo conectar con GitHub.");
        goto done;
    }

    hReq = pReq(hConn, L"GET", L"/repos/nonnezzz/niropdf/releases/latest", NULL, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE);
    if (!hReq) {
        wcscpy_s(res->error_msg, 256, L"No se pudo crear la solicitud HTTPS.");
        goto done;
    }

    const wchar_t *hdrs = L"Accept: application/vnd.github+json\r\n";
    if (!pSend(hReq, hdrs, (DWORD)-1L, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) || !pRecv(hReq, NULL)) {
        wcscpy_s(res->error_msg, 256, L"Error de conexión al buscar actualizaciones.");
        goto done;
    }

    DWORD status = 0, slen = sizeof(status);
    pQryHdr(hReq, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &status, &slen, WINHTTP_NO_HEADER_INDEX);
    if (status != 200) {
        swprintf(res->error_msg, 256, L"GitHub respondió con HTTP %lu.", (unsigned long)status);
        goto done;
    }

    for (;;) {
        DWORD avail = 0;
        if (!pQryAv(hReq, &avail) || avail == 0) break;
        if (body_len + avail + 1 > 262144) break;
        if (body_len + avail + 1 > body_cap) {
            size_t ncap = body_cap ? body_cap * 2 : 8192;
            while (ncap < body_len + avail + 1) ncap *= 2;
            char *nb = (char *)realloc(body, ncap);
            if (!nb) break;
            body = nb;
            body_cap = ncap;
        }
        DWORD read = 0;
        if (!pRead(hReq, body + body_len, avail, &read) || read == 0) break;
        body_len += read;
    }

    if (!body || body_len == 0) {
        wcscpy_s(res->error_msg, 256, L"Respuesta vacía del servidor.");
        goto done;
    }
    body[body_len] = '\0';

    char tag_u8[64] = {0};
    char url_u8[512] = {0};
    if (!extract_json_string(body, "tag_name", tag_u8, sizeof(tag_u8))) {
        wcscpy_s(res->error_msg, 256, L"No se encontró información de versión en GitHub.");
        goto done;
    }
    extract_json_string(body, "html_url", url_u8, sizeof(url_u8));

    wchar_t *tag_w = niro_utf8_to_wide(tag_u8);
    if (tag_w) { wcsncpy_s(res->latest_tag, 32, tag_w, _TRUNCATE); free(tag_w); }
    wchar_t *url_w = niro_utf8_to_wide(url_u8[0] ? url_u8 : "https://github.com/nonnezzz/niropdf/releases");
    if (url_w) { wcsncpy_s(res->release_url, 512, url_w, _TRUNCATE); free(url_w); }

    res->ok = true;
    res->has_update = (compare_semver(tag_u8, NIRO_VERSION_STR_A) > 0);

done:
    free(body);
    if (hReq) pClose(hReq);
    if (hConn) pClose(hConn);
    if (hSess) pClose(hSess);
    FreeLibrary(wh);
    if (IsWindow(notify)) {
        PostMessageW(notify, WM_APP_UPDATE_RESULT, 0, (LPARAM)res);
    } else {
        free(res);
    }
    return 0;
}

void updater_check_async(HWND notify_hwnd) {
    if (!notify_hwnd) return;
    HANDLE h = CreateThread(NULL, 0, updater_thread_proc, (LPVOID)notify_hwnd, 0, NULL);
    if (h) CloseHandle(h);
}
