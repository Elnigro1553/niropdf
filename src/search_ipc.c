#include "search_ipc.h"

struct SearchClient {
    HWND notify_hwnd;
    CRITICAL_SECTION cs;

    SearchMatch *matches;
    int32_t match_count;
    int32_t match_cap;

    volatile LONG running;
    volatile LONG cancel_flag;
    volatile LONG pages_done;
    double start_ms;
    double first_match_ms;
    double total_ms;
    size_t peak_worker_ws_kb;
    size_t peak_worker_priv_kb;

    HANDLE pipe_read;
    HANDLE proc_handle;
    HANDLE thread_handle;
};

static bool read_all(HANDLE h, void *buf, DWORD bytes) {
    uint8_t *p = (uint8_t *)buf;
    while (bytes > 0) {
        DWORD got = 0;
        if (!ReadFile(h, p, bytes, &got, NULL) || got == 0)
            return false;
        p += got;
        bytes -= got;
    }
    return true;
}

static DWORD WINAPI search_reader_thread(LPVOID param) {
    SearchClient *sc = (SearchClient *)param;
    HANDLE pipe_r = sc->pipe_read;
    HANDLE proc = sc->proc_handle;
    bool notified_first = false;
    DWORD last_notify_tick = GetTickCount();

    SearchMatch tmp[64];
    SearchIpcPacketHeader hdr;

    while (!InterlockedCompareExchange(&sc->cancel_flag, 0, 0)) {
        if (proc) {
            size_t ws = 0, priv = 0;
            if (niro_get_process_memory_by_handle_kb(proc, &ws, &priv)) {
                EnterCriticalSection(&sc->cs);
                if (ws > sc->peak_worker_ws_kb) sc->peak_worker_ws_kb = ws;
                if (priv > sc->peak_worker_priv_kb) sc->peak_worker_priv_kb = priv;
                LeaveCriticalSection(&sc->cs);
            }
        }

        if (!read_all(pipe_r, &hdr, sizeof(hdr)))
            break;
        if (hdr.magic != NIRO_IPC_MAGIC)
            break;

        if (hdr.type == SEARCH_PKT_MATCHES && hdr.count > 0 && hdr.count <= 64) {
            if (!read_all(pipe_r, tmp, hdr.count * (DWORD)sizeof(SearchMatch)))
                break;

            EnterCriticalSection(&sc->cs);
            if (sc->match_count + (int32_t)hdr.count > sc->match_cap) {
                int32_t ncap = sc->match_cap ? sc->match_cap * 2 : 256;
                while (ncap < sc->match_count + (int32_t)hdr.count) ncap *= 2;
                SearchMatch *nm = (SearchMatch *)realloc(sc->matches, (size_t)ncap * sizeof(SearchMatch));
                if (nm) {
                    sc->matches = nm;
                    sc->match_cap = ncap;
                }
            }
            if (sc->match_count + (int32_t)hdr.count <= sc->match_cap) {
                memcpy(&sc->matches[sc->match_count], tmp, hdr.count * sizeof(SearchMatch));
                sc->match_count += (int32_t)hdr.count;
            }
            if (sc->first_match_ms < 0.0) {
                sc->first_match_ms = niro_now_ms() - sc->start_ms;
            }
            LeaveCriticalSection(&sc->cs);

            InterlockedExchange(&sc->pages_done, (LONG)hdr.page_done);

            DWORD now = GetTickCount();
            if (!notified_first || (now - last_notify_tick) >= 120) {
                notified_first = true;
                last_notify_tick = now;
                if (sc->notify_hwnd)
                    PostMessageW(sc->notify_hwnd, WM_APP_SEARCH_PROGRESS, (WPARAM)hdr.page_done, 0);
            }
        } else if (hdr.type == SEARCH_PKT_PROGRESS) {
            InterlockedExchange(&sc->pages_done, (LONG)hdr.page_done);
            DWORD now = GetTickCount();
            if ((now - last_notify_tick) >= 180) {
                last_notify_tick = now;
                if (sc->notify_hwnd)
                    PostMessageW(sc->notify_hwnd, WM_APP_SEARCH_PROGRESS, (WPARAM)hdr.page_done, 0);
            }
        } else if (hdr.type == SEARCH_PKT_DONE || hdr.type == SEARCH_PKT_ERROR) {
            InterlockedExchange(&sc->pages_done, (LONG)hdr.page_done);
            break;
        }
    }

    if (proc) {
        size_t ws = 0, priv = 0;
        if (niro_get_process_memory_by_handle_kb(proc, &ws, &priv)) {
            EnterCriticalSection(&sc->cs);
            if (ws > sc->peak_worker_ws_kb) sc->peak_worker_ws_kb = ws;
            if (priv > sc->peak_worker_priv_kb) sc->peak_worker_priv_kb = priv;
            LeaveCriticalSection(&sc->cs);
        }
        WaitForSingleObject(proc, 1000);
    }

    EnterCriticalSection(&sc->cs);
    sc->total_ms = niro_now_ms() - sc->start_ms;
    LeaveCriticalSection(&sc->cs);

    InterlockedExchange(&sc->running, 0);
    if (sc->notify_hwnd && !InterlockedCompareExchange(&sc->cancel_flag, 0, 0)) {
        PostMessageW(sc->notify_hwnd, WM_APP_SEARCH_DONE, (WPARAM)sc->match_count, 0);
    }
    return 0;
}

SearchClient *search_client_create(HWND notify_hwnd) {
    SearchClient *sc = (SearchClient *)calloc(1, sizeof(SearchClient));
    if (!sc) return NULL;
    sc->notify_hwnd = notify_hwnd;
    sc->first_match_ms = -1.0;
    InitializeCriticalSection(&sc->cs);
    return sc;
}

void search_client_destroy(SearchClient *sc) {
    if (!sc) return;
    search_client_cancel(sc);
    free(sc->matches);
    DeleteCriticalSection(&sc->cs);
    free(sc);
}

void search_client_cancel(SearchClient *sc) {
    if (!sc) return;
    InterlockedExchange(&sc->cancel_flag, 1);

    if (sc->proc_handle) {
        TerminateProcess(sc->proc_handle, 0);
    }
    if (sc->pipe_read) {
        CloseHandle(sc->pipe_read);
        sc->pipe_read = NULL;
    }
    if (sc->thread_handle) {
        WaitForSingleObject(sc->thread_handle, 2000);
        CloseHandle(sc->thread_handle);
        sc->thread_handle = NULL;
    }
    if (sc->proc_handle) {
        CloseHandle(sc->proc_handle);
        sc->proc_handle = NULL;
    }
    InterlockedExchange(&sc->running, 0);
}

void search_client_clear(SearchClient *sc) {
    if (!sc) return;
    search_client_cancel(sc);
    EnterCriticalSection(&sc->cs);
    sc->match_count = 0;
    sc->first_match_ms = -1.0;
    sc->total_ms = 0.0;
    sc->peak_worker_ws_kb = 0;
    sc->peak_worker_priv_kb = 0;
    LeaveCriticalSection(&sc->cs);
    InterlockedExchange(&sc->pages_done, 0);
}

void search_client_wait(SearchClient *sc) {
    if (!sc || !sc->thread_handle) return;
    WaitForSingleObject(sc->thread_handle, INFINITE);
    CloseHandle(sc->thread_handle);
    sc->thread_handle = NULL;
    if (sc->pipe_read) {
        CloseHandle(sc->pipe_read);
        sc->pipe_read = NULL;
    }
    if (sc->proc_handle) {
        CloseHandle(sc->proc_handle);
        sc->proc_handle = NULL;
    }
}

bool search_client_start(
    SearchClient *sc,
    const wchar_t *pdf_path,
    const wchar_t *query_w,
    int32_t start_page,
    bool match_case)
{
    if (!sc || !pdf_path || !*pdf_path || !query_w || !*query_w)
        return false;

    search_client_clear(sc);

    char *q_u8 = niro_wide_to_utf8(query_w);
    wchar_t *q_hex = q_u8 ? niro_hex_encode_utf8(q_u8) : NULL;
    free(q_u8);
    if (!q_hex) return false;

    wchar_t exe_path[MAX_PATH];
    GetModuleFileNameW(NULL, exe_path, MAX_PATH);

    size_t cmd_cap = wcslen(exe_path) + wcslen(pdf_path) + wcslen(q_hex) + 128;
    wchar_t *cmd = (wchar_t *)malloc(cmd_cap * sizeof(wchar_t));
    if (!cmd) { free(q_hex); return false; }

    swprintf(cmd, cmd_cap, L"\"%s\" --search-worker \"%s\" %s %d %d",
             exe_path, pdf_path, q_hex, (int)start_page, match_case ? 1 : 0);
    free(q_hex);

    SECURITY_ATTRIBUTES sa;
    sa.nLength = sizeof(sa);
    sa.bInheritHandle = TRUE;
    sa.lpSecurityDescriptor = NULL;

    HANDLE pipe_r = NULL, pipe_w = NULL;
    if (!CreatePipe(&pipe_r, &pipe_w, &sa, 64 * 1024)) {
        free(cmd);
        return false;
    }
    SetHandleInformation(pipe_r, HANDLE_FLAG_INHERIT, 0);

    STARTUPINFOW si;
    memset(&si, 0, sizeof(si));
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdOutput = pipe_w;
    si.hStdError = GetStdHandle(STD_ERROR_HANDLE);
    si.hStdInput = NULL;

    PROCESS_INFORMATION pi;
    memset(&pi, 0, sizeof(pi));

    BOOL ok = CreateProcessW(
        exe_path,
        cmd,
        NULL,
        NULL,
        TRUE,
        CREATE_NO_WINDOW | BELOW_NORMAL_PRIORITY_CLASS,
        NULL,
        NULL,
        &si,
        &pi);

    free(cmd);
    CloseHandle(pipe_w);

    if (!ok) {
        CloseHandle(pipe_r);
        return false;
    }

    CloseHandle(pi.hThread);

    InterlockedExchange(&sc->cancel_flag, 0);
    InterlockedExchange(&sc->running, 1);
    sc->pipe_read = pipe_r;
    sc->proc_handle = pi.hProcess;
    sc->start_ms = niro_now_ms();
    sc->first_match_ms = -1.0;

    sc->thread_handle = CreateThread(NULL, 64 * 1024, search_reader_thread, sc, 0, NULL);
    if (!sc->thread_handle) {
        search_client_cancel(sc);
        return false;
    }
    return true;
}

bool search_client_is_running(const SearchClient *sc) {
    return sc && InterlockedCompareExchange((volatile LONG *)&sc->running, 0, 0) != 0;
}

int32_t search_client_match_count(const SearchClient *sc) {
    return sc ? sc->match_count : 0;
}

int32_t search_client_pages_done(const SearchClient *sc) {
    return sc ? (int32_t)InterlockedCompareExchange((volatile LONG *)&sc->pages_done, 0, 0) : 0;
}

double search_client_first_match_ms(const SearchClient *sc) {
    return sc ? sc->first_match_ms : -1.0;
}

double search_client_total_ms(const SearchClient *sc) {
    return sc ? sc->total_ms : 0.0;
}

void search_client_peak_worker_mem_kb(const SearchClient *sc, size_t *peak_ws_kb, size_t *peak_priv_kb) {
    if (!sc) return;
    EnterCriticalSection((CRITICAL_SECTION *)&sc->cs);
    if (peak_ws_kb) *peak_ws_kb = sc->peak_worker_ws_kb;
    if (peak_priv_kb) *peak_priv_kb = sc->peak_worker_priv_kb;
    LeaveCriticalSection((CRITICAL_SECTION *)&sc->cs);
}

const SearchMatch *search_client_lock_matches(SearchClient *sc, int32_t *out_count) {
    if (!sc) {
        if (out_count) *out_count = 0;
        return NULL;
    }
    EnterCriticalSection(&sc->cs);
    if (out_count) *out_count = sc->match_count;
    return sc->matches;
}

void search_client_unlock_matches(SearchClient *sc) {
    if (!sc) return;
    LeaveCriticalSection(&sc->cs);
}
