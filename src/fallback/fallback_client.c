#include "fallback_client.h"

struct FallbackClient {
    HANDLE h_proc;
    HANDLE h_job;
    HANDLE h_in_wr;
    HANDLE h_out_rd;
    bool low_integrity;
    bool has_job;

    /* Shared memory for BGRA32 pixel output */
    HANDLE h_shm;
    uint8_t *shm_ptr;
    size_t shm_size;
    uint64_t remote_shm;
};

#define FB_RPC_TIMEOUT_MS 10000u

static bool fb_read_all_timeout(FallbackClient *fc, void *buf, size_t len, DWORD timeout_ms) {
    uint8_t *p = (uint8_t *)buf;
    size_t got = 0;
    ULONGLONG t0 = GetTickCount64();
    while (got < len) {
        DWORD avail = 0;
        if (!PeekNamedPipe(fc->h_out_rd, NULL, 0, NULL, &avail, NULL)) return false;
        if (avail == 0) {
            if (GetTickCount64() - t0 >= (ULONGLONG)timeout_ms) return false;
            if (fc->h_proc && WaitForSingleObject(fc->h_proc, 10) == WAIT_OBJECT_0) return false;
            continue;
        }
        DWORD want = (DWORD)((len - got) > (size_t)avail ? (size_t)avail : (len - got));
        DWORD rd = 0;
        if (!ReadFile(fc->h_out_rd, p + got, want, &rd, NULL) || rd == 0) return false;
        got += rd;
    }
    return true;
}

static bool fb_write_all(HANDLE h, const void *buf, size_t len) {
    const uint8_t *p = (const uint8_t *)buf;
    size_t sent = 0;
    while (sent < len) {
        DWORD chunk = (DWORD)((len - sent) > 0x40000000ULL ? 0x40000000U : (len - sent));
        DWORD wr = 0;
        if (!WriteFile(h, p + sent, chunk, &wr, NULL) || wr == 0) return false;
        sent += wr;
    }
    return true;
}

static bool get_worker_path(wchar_t *out, size_t cap) {
    wchar_t exe[MAX_PATH * 2] = {0};
    DWORD n = GetModuleFileNameW(NULL, exe, MAX_PATH * 2);
    if (n == 0 || n >= MAX_PATH * 2) return false;
    wchar_t *slash = wcsrchr(exe, L'\\');
    if (!slash) return false;
    slash[1] = L'\0';
    swprintf(out, cap, L"%sniro_fallback.exe", exe);
    return GetFileAttributesW(out) != INVALID_FILE_ATTRIBUTES;
}

static HANDLE create_low_integrity_token(void) {
    HANDLE h_tok = NULL, h_restricted = NULL;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_DUPLICATE | TOKEN_ADJUST_DEFAULT | TOKEN_QUERY | TOKEN_ASSIGN_PRIMARY, &h_tok))
        return NULL;

    if (!CreateRestrictedToken(h_tok, DISABLE_MAX_PRIVILEGE, 0, NULL, 0, NULL, 0, NULL, &h_restricted)) {
        CloseHandle(h_tok);
        return NULL;
    }
    CloseHandle(h_tok);

    /* Set Low Mandatory Integrity Level (S-1-16-4096) */
    SID_IDENTIFIER_AUTHORITY ml_auth = SECURITY_MANDATORY_LABEL_AUTHORITY;
    PSID low_sid = NULL;
    if (!AllocateAndInitializeSid(&ml_auth, 1, SECURITY_MANDATORY_LOW_RID, 0, 0, 0, 0, 0, 0, 0, &low_sid)) {
        CloseHandle(h_restricted);
        return NULL;
    }
    TOKEN_MANDATORY_LABEL tml;
    memset(&tml, 0, sizeof(tml));
    tml.Label.Attributes = SE_GROUP_INTEGRITY;
    tml.Label.Sid = low_sid;

    BOOL ok = SetTokenInformation(h_restricted, TokenIntegrityLevel, &tml,
                                  (DWORD)(sizeof(TOKEN_MANDATORY_LABEL) + GetLengthSid(low_sid)));
    FreeSid(low_sid);
    if (!ok) {
        CloseHandle(h_restricted);
        return NULL;
    }
    return h_restricted;
}

static bool ensure_worker_started(FallbackClient *fc) {
    if (!fc) return false;
    if (fc->h_proc) {
        DWORD code = 0;
        if (GetExitCodeProcess(fc->h_proc, &code) && code == STILL_ACTIVE) return true;
        fallback_client_shutdown(fc);
    }

    wchar_t worker_path[MAX_PATH * 2];
    if (!get_worker_path(worker_path, MAX_PATH * 2)) return false;

    SECURITY_ATTRIBUTES sa = { sizeof(sa), NULL, TRUE };
    HANDLE in_rd = NULL, in_wr = NULL, out_rd = NULL, out_wr = NULL;
    if (!CreatePipe(&in_rd, &in_wr, &sa, 0)) return false;
    if (!CreatePipe(&out_rd, &out_wr, &sa, 0)) {
        CloseHandle(in_rd); CloseHandle(in_wr);
        return false;
    }
    SetHandleInformation(in_wr, HANDLE_FLAG_INHERIT, 0);
    SetHandleInformation(out_rd, HANDLE_FLAG_INHERIT, 0);

    /* Create restrictive Job Object */
    HANDLE h_job = CreateJobObjectW(NULL, NULL);
    if (h_job) {
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION jeli;
        memset(&jeli, 0, sizeof(jeli));
        jeli.BasicLimitInformation.LimitFlags =
            JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE | JOB_OBJECT_LIMIT_ACTIVE_PROCESS;
        jeli.BasicLimitInformation.ActiveProcessLimit = 1;
        SetInformationJobObject(h_job, JobObjectExtendedLimitInformation, &jeli, sizeof(jeli));

        JOBOBJECT_BASIC_UI_RESTRICTIONS uir;
        uir.UIRestrictionsClass = JOB_OBJECT_UILIMIT_ALL;
        SetInformationJobObject(h_job, JobObjectBasicUIRestrictions, &uir, sizeof(uir));
    }

    HANDLE h_nul = CreateFileW(L"NUL", GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                               &sa, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);

    STARTUPINFOW si;
    memset(&si, 0, sizeof(si));
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = in_rd;
    si.hStdOutput = out_wr;
    si.hStdError = (h_nul != INVALID_HANDLE_VALUE) ? h_nul : NULL;

    PROCESS_INFORMATION pi;
    memset(&pi, 0, sizeof(pi));
    wchar_t cmd[MAX_PATH * 2 + 4];
    swprintf(cmd, MAX_PATH * 2 + 4, L"\"%s\"", worker_path);

    bool low_il = false;
    BOOL started = FALSE;
    HANDLE h_low_tok = create_low_integrity_token();
    if (h_low_tok) {
        started = CreateProcessAsUserW(
            h_low_tok, worker_path, cmd, NULL, NULL, TRUE,
            CREATE_NO_WINDOW | CREATE_SUSPENDED, NULL, NULL, &si, &pi);
        CloseHandle(h_low_tok);
        if (started) low_il = true;
    }
    if (!started) {
        started = CreateProcessW(
            worker_path, cmd, NULL, NULL, TRUE,
            CREATE_NO_WINDOW | CREATE_SUSPENDED, NULL, NULL, &si, &pi);
    }

    if (h_nul != INVALID_HANDLE_VALUE) CloseHandle(h_nul);
    CloseHandle(in_rd);
    CloseHandle(out_wr);

    if (!started) {
        CloseHandle(in_wr);
        CloseHandle(out_rd);
        if (h_job) CloseHandle(h_job);
        return false;
    }

    if (h_job) {
        AssignProcessToJobObject(h_job, pi.hProcess);
        fc->has_job = true;
    }
    ResumeThread(pi.hThread);
    CloseHandle(pi.hThread);

    fc->h_proc = pi.hProcess;
    fc->h_job = h_job;
    fc->h_in_wr = in_wr;
    fc->h_out_rd = out_rd;
    fc->low_integrity = low_il;
    fc->remote_shm = 0;
    return true;
}

static bool ensure_shm(FallbackClient *fc, size_t need_bytes) {
    if (fc->h_shm && fc->shm_ptr && fc->shm_size >= need_bytes) return true;
    if (fc->shm_ptr) { UnmapViewOfFile(fc->shm_ptr); fc->shm_ptr = NULL; }
    if (fc->h_shm) { CloseHandle(fc->h_shm); fc->h_shm = NULL; }
    fc->shm_size = 0;
    fc->remote_shm = 0;

    size_t alloc = need_bytes < (512u * 1024u) ? (512u * 1024u) : ((need_bytes + 65535u) & ~65535u);
    SECURITY_ATTRIBUTES sa = { sizeof(sa), NULL, TRUE };
    HANDLE h = CreateFileMappingW(INVALID_HANDLE_VALUE, &sa, PAGE_READWRITE,
                                  (DWORD)(alloc >> 32), (DWORD)(alloc & 0xFFFFFFFFu), NULL);
    if (!h) return false;
    void *ptr = MapViewOfFile(h, FILE_MAP_READ, 0, 0, 0);
    if (!ptr) { CloseHandle(h); return false; }
    fc->h_shm = h;
    fc->shm_ptr = (uint8_t *)ptr;
    fc->shm_size = alloc;
    return true;
}

static bool dup_handle_for_worker(FallbackClient *fc, HANDLE local_h, DWORD access, uint64_t *out_remote) {
    *out_remote = 0;
    if (!fc || !fc->h_proc || !local_h) return false;
    HANDLE dup = NULL;
    if (!DuplicateHandle(GetCurrentProcess(), local_h, fc->h_proc, &dup, access, FALSE, 0))
        return false;
    *out_remote = (uint64_t)(uintptr_t)dup;
    return true;
}

static bool ensure_remote_shm(FallbackClient *fc) {
    if (!fc || !fc->h_shm || !fc->h_proc) return false;
    if (fc->remote_shm != 0) return true;
    return dup_handle_for_worker(fc, fc->h_shm, FILE_MAP_WRITE, &fc->remote_shm);
}

static bool rpc(FallbackClient *fc, const FbReqHdr *req, const void *payload, FbRespHdr *out_resp, uint8_t **out_pay) {
    if (out_pay) *out_pay = NULL;
    if (!fc || !fc->h_in_wr || !fc->h_out_rd) return false;
    if (!fb_write_all(fc->h_in_wr, req, sizeof(*req))) {
        fallback_client_shutdown(fc);
        return false;
    }
    if (req->payload_len > 0 && payload) {
        if (!fb_write_all(fc->h_in_wr, payload, req->payload_len)) {
            fallback_client_shutdown(fc);
            return false;
        }
    }
    if (!fb_read_all_timeout(fc, out_resp, sizeof(*out_resp), FB_RPC_TIMEOUT_MS) || out_resp->magic != FB_PROTO_MAGIC) {
        fallback_client_shutdown(fc);
        return false;
    }
    if (out_resp->payload_len > 0) {
        if (out_resp->payload_len > 64u * 1024u * 1024u) {
            fallback_client_shutdown(fc);
            return false;
        }
        uint8_t *buf = (uint8_t *)malloc(out_resp->payload_len);
        if (!buf || !fb_read_all_timeout(fc, buf, out_resp->payload_len, FB_RPC_TIMEOUT_MS)) {
            free(buf);
            fallback_client_shutdown(fc);
            return false;
        }
        if (out_pay) *out_pay = buf;
        else free(buf);
    }
    return true;
}

FallbackClient *fallback_client_create(void) {
    return (FallbackClient *)calloc(1, sizeof(FallbackClient));
}

void fallback_client_shutdown(FallbackClient *fc) {
    if (!fc) return;
    if (fc->h_in_wr && fc->h_proc) {
        FbReqHdr q; memset(&q, 0, sizeof(q));
        q.magic = FB_PROTO_MAGIC; q.cmd = FB_CMD_QUIT;
        fb_write_all(fc->h_in_wr, &q, sizeof(q));
    }
    if (fc->h_in_wr) { CloseHandle(fc->h_in_wr); fc->h_in_wr = NULL; }
    if (fc->h_out_rd) { CloseHandle(fc->h_out_rd); fc->h_out_rd = NULL; }
    if (fc->h_proc) {
        if (WaitForSingleObject(fc->h_proc, 1000) == WAIT_TIMEOUT)
            TerminateProcess(fc->h_proc, 0);
        CloseHandle(fc->h_proc);
        fc->h_proc = NULL;
    }
    if (fc->h_job) { CloseHandle(fc->h_job); fc->h_job = NULL; }
    if (fc->shm_ptr) { UnmapViewOfFile(fc->shm_ptr); fc->shm_ptr = NULL; }
    if (fc->h_shm) { CloseHandle(fc->h_shm); fc->h_shm = NULL; }
    fc->shm_size = 0;
    fc->remote_shm = 0;
    fc->low_integrity = false;
    fc->has_job = false;
}

void fallback_client_destroy(FallbackClient *fc) {
    if (!fc) return;
    fallback_client_shutdown(fc);
    free(fc);
}

bool fallback_client_is_running(const FallbackClient *fc) { return fc && fc->h_proc != NULL; }
bool fallback_client_is_low_integrity(const FallbackClient *fc) { return fc && fc->low_integrity; }
bool fallback_client_has_job_sandbox(const FallbackClient *fc) { return fc && fc->has_job; }

bool fallback_client_open(
    FallbackClient *fc,
    const wchar_t *path_w,
    const char *password_utf8,
    int32_t *out_page_count,
    float *out_p0_w,
    float *out_p0_h,
    bool *out_needs_password)
{
    if (out_needs_password) *out_needs_password = false;
    if (!fc || !path_w || !*path_w) return false;
    if (!ensure_worker_started(fc)) return false;

    HANDLE h_pdf = CreateFileW(path_w, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                               NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h_pdf == INVALID_HANDLE_VALUE) return false;

    uint64_t remote_h = 0;
    if (!dup_handle_for_worker(fc, h_pdf, GENERIC_READ, &remote_h)) {
        CloseHandle(h_pdf);
        return false;
    }
    CloseHandle(h_pdf);

    FbReqHdr req; memset(&req, 0, sizeof(req));
    req.magic = FB_PROTO_MAGIC;
    req.cmd = FB_CMD_OPEN;
    req.handle_val = remote_h;
    uint32_t pw_len = (password_utf8 && password_utf8[0]) ? (uint32_t)(strlen(password_utf8) + 1) : 0;
    req.payload_len = pw_len;

    FbRespHdr resp;
    if (!rpc(fc, &req, password_utf8, &resp, NULL)) return false;
    if (resp.status == -2) {
        if (out_needs_password) *out_needs_password = true;
        return false;
    }
    if (resp.status != 0) return false;
    if (out_page_count) *out_page_count = resp.a;
    if (out_p0_w) *out_p0_w = resp.f0;
    if (out_p0_h) *out_p0_h = resp.f1;
    return true;
}

void fallback_client_close_doc(FallbackClient *fc) {
    if (!fc || !fc->h_proc) return;
    FbReqHdr req; memset(&req, 0, sizeof(req));
    req.magic = FB_PROTO_MAGIC; req.cmd = FB_CMD_CLOSE;
    FbRespHdr resp;
    rpc(fc, &req, NULL, &resp, NULL);
}

void fallback_client_trim(FallbackClient *fc) {
    if (!fc || !fc->h_proc) return;
    FbReqHdr req; memset(&req, 0, sizeof(req));
    req.magic = FB_PROTO_MAGIC; req.cmd = FB_CMD_TRIM;
    FbRespHdr resp;
    rpc(fc, &req, NULL, &resp, NULL);
}

void fallback_client_get_mem(FallbackClient *fc, size_t *live_kb, size_t *peak_kb) {
    if (live_kb) *live_kb = 0;
    if (peak_kb) *peak_kb = 0;
    if (!fc || !fc->h_proc) return;
    FbReqHdr req; memset(&req, 0, sizeof(req));
    req.magic = FB_PROTO_MAGIC; req.cmd = FB_CMD_MEM_INFO;
    FbRespHdr resp;
    if (rpc(fc, &req, NULL, &resp, NULL) && resp.status == 0) {
        if (live_kb) *live_kb = (size_t)(resp.a > 0 ? resp.a : 0);
        if (peak_kb) *peak_kb = (size_t)(resp.b > 0 ? resp.b : 0);
    }
}

bool fallback_client_get_page_bounds(FallbackClient *fc, int32_t page_index, bool auto_crop,
                                     float *x0, float *y0, float *x1, float *y1) {
    if (!fc || !fc->h_proc) return false;
    FbReqHdr req; memset(&req, 0, sizeof(req));
    req.magic = FB_PROTO_MAGIC; req.cmd = FB_CMD_PAGE_BOUNDS;
    req.page_index = page_index; req.a = auto_crop ? 1 : 0;
    FbRespHdr resp;
    if (!rpc(fc, &req, NULL, &resp, NULL) || resp.status != 0) return false;
    if (x0) *x0 = resp.f0; if (y0) *y0 = resp.f1;
    if (x1) *x1 = resp.f2; if (y1) *y1 = resp.f3;
    return true;
}

const uint8_t *fallback_client_render_band_ex(
    FallbackClient *fc,
    int32_t page_index,
    int view_w,
    int band_y,
    int band_h,
    int rot_steps,
    int theme,
    bool auto_crop,
    bool smart_dark,
    double px_per_pt,
    float origin_x,
    float *out_bx0,
    float *out_by0,
    float *out_bx1,
    float *out_by1)
{
    if (!fc || !fc->h_proc || view_w <= 0 || band_h <= 0 || view_w > 16384 || band_h > 16384) return NULL;
    size_t need = (size_t)view_w * (size_t)band_h * 4;
    if (!ensure_shm(fc, need)) return NULL;
    if (!ensure_remote_shm(fc)) return NULL;

    FbReqHdr req; memset(&req, 0, sizeof(req));
    req.magic = FB_PROTO_MAGIC; req.cmd = FB_CMD_RENDER_BAND;
    req.page_index = page_index;
    req.a = view_w;
    req.b = (rot_steps & 3) | ((theme & 3) << 8) | ((auto_crop ? 1 : 0) << 16) | ((smart_dark ? 1 : 0) << 17);
    req.c = band_y;
    req.d = band_h;
    req.f0 = (float)px_per_pt;
    req.f1 = origin_x;
    req.handle_val = fc->remote_shm;

    FbRespHdr resp;
    if (!rpc(fc, &req, NULL, &resp, NULL) || resp.status != 0) return NULL;
    if (out_bx0) *out_bx0 = resp.f0; if (out_by0) *out_by0 = resp.f1;
    if (out_bx1) *out_bx1 = resp.f2; if (out_by1) *out_by1 = resp.f3;
    return fc->shm_ptr;
}

const uint8_t *fallback_client_render_band(
    FallbackClient *fc,
    int32_t page_index,
    int view_w,
    int band_y,
    int band_h,
    int rot_steps,
    int theme,
    bool auto_crop,
    double px_per_pt,
    float origin_x,
    float *out_bx0,
    float *out_by0,
    float *out_bx1,
    float *out_by1)
{
    return fallback_client_render_band_ex(fc, page_index, view_w, band_y, band_h, rot_steps,
                                          theme, auto_crop, true, px_per_pt, origin_x,
                                          out_bx0, out_by0, out_bx1, out_by1);
}

const uint8_t *fallback_client_render_thumb_ex(
    FallbackClient *fc,
    int32_t page_index,
    int max_w,
    int max_h,
    int theme,
    bool smart_dark,
    int *out_w,
    int *out_h)
{
    if (!fc || !fc->h_proc || max_w <= 0 || max_h <= 0) return NULL;
    size_t need = (size_t)max_w * (size_t)max_h * 4;
    if (!ensure_shm(fc, need)) return NULL;
    if (!ensure_remote_shm(fc)) return NULL;

    FbReqHdr req; memset(&req, 0, sizeof(req));
    req.magic = FB_PROTO_MAGIC; req.cmd = FB_CMD_RENDER_THUMB;
    req.page_index = page_index;
    req.a = max_w; req.b = max_h;
    req.c = (theme & 3) | ((smart_dark ? 1 : 0) << 8);
    req.handle_val = fc->remote_shm;

    FbRespHdr resp;
    if (!rpc(fc, &req, NULL, &resp, NULL) || resp.status != 0) return NULL;
    if (out_w) *out_w = resp.a;
    if (out_h) *out_h = resp.b;
    return fc->shm_ptr;
}

const uint8_t *fallback_client_render_thumb(
    FallbackClient *fc,
    int32_t page_index,
    int max_w,
    int max_h,
    int theme,
    int *out_w,
    int *out_h)
{
    return fallback_client_render_thumb_ex(fc, page_index, max_w, max_h, theme, true, out_w, out_h);
}

FbTextChar *fallback_client_extract_text(FallbackClient *fc, int32_t page_index, int32_t *out_count) {
    if (out_count) *out_count = 0;
    if (!fc || !fc->h_proc) return NULL;
    FbReqHdr req; memset(&req, 0, sizeof(req));
    req.magic = FB_PROTO_MAGIC; req.cmd = FB_CMD_EXTRACT_TEXT;
    req.page_index = page_index;
    FbRespHdr resp; uint8_t *pay = NULL;
    if (!rpc(fc, &req, NULL, &resp, &pay) || resp.status != 0) { free(pay); return NULL; }
    if (out_count) *out_count = resp.a;
    return (FbTextChar *)pay;
}

FbLinkRec *fallback_client_load_links(FallbackClient *fc, int32_t page_index, int32_t *out_count) {
    if (out_count) *out_count = 0;
    if (!fc || !fc->h_proc) return NULL;
    FbReqHdr req; memset(&req, 0, sizeof(req));
    req.magic = FB_PROTO_MAGIC; req.cmd = FB_CMD_LOAD_LINKS;
    req.page_index = page_index;
    FbRespHdr resp; uint8_t *pay = NULL;
    if (!rpc(fc, &req, NULL, &resp, &pay) || resp.status != 0) { free(pay); return NULL; }
    if (out_count) *out_count = resp.b;
    return (FbLinkRec *)pay;
}

static PdfOutlineNode *deserialize_outline(const uint8_t *data, size_t len, size_t *pos, uint16_t my_depth) {
    PdfOutlineNode *head = NULL, *tail = NULL;
    while (*pos + sizeof(FbOutlineRec) <= len) {
        FbOutlineRec rec;
        memcpy(&rec, data + *pos, sizeof(rec));
        if (rec.depth < my_depth) break;
        if (rec.depth > my_depth) {
            if (tail) tail->first_child = deserialize_outline(data, len, pos, rec.depth);
            else deserialize_outline(data, len, pos, rec.depth);
            continue;
        }
        *pos += sizeof(rec);
        size_t tbytes = (size_t)rec.title_chars * sizeof(wchar_t);
        if (*pos + tbytes > len) break;

        PdfOutlineNode *node = (PdfOutlineNode *)calloc(1, sizeof(PdfOutlineNode));
        if (!node) break;
        node->page_index = rec.page_index;
        node->title = (wchar_t *)malloc(((size_t)rec.title_chars + 1) * sizeof(wchar_t));
        if (node->title) {
            if (tbytes > 0) memcpy(node->title, data + *pos, tbytes);
            node->title[rec.title_chars] = L'\0';
        }
        *pos += tbytes;
        if (!head) head = node;
        else tail->next_sibling = node;
        tail = node;
    }
    return head;
}

PdfOutlineNode *fallback_client_load_outline(FallbackClient *fc) {
    if (!fc || !fc->h_proc) return NULL;
    FbReqHdr req; memset(&req, 0, sizeof(req));
    req.magic = FB_PROTO_MAGIC; req.cmd = FB_CMD_LOAD_OUTLINE;
    FbRespHdr resp; uint8_t *pay = NULL;
    if (!rpc(fc, &req, NULL, &resp, &pay) || resp.status != 0 || !pay || resp.payload_len == 0) {
        free(pay);
        return NULL;
    }
    size_t pos = 0;
    PdfOutlineNode *root = deserialize_outline(pay, resp.payload_len, &pos, 0);
    free(pay);
    return root;
}

bool fallback_client_create_encrypted_test_pdf(
    FallbackClient *fc,
    const wchar_t *src_pdf,
    const wchar_t *dst_pdf,
    const char *user_pw)
{
    if (!fc || !src_pdf || !dst_pdf || !user_pw || !user_pw[0]) return false;
    if (!ensure_worker_started(fc)) return false;

    char *s8 = niro_wide_to_utf8(src_pdf);
    if (!s8) return false;

    HANDLE h_dst = CreateFileW(dst_pdf, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h_dst == INVALID_HANDLE_VALUE) { free(s8); return false; }

    uint64_t remote_dst = 0;
    if (!dup_handle_for_worker(fc, h_dst, GENERIC_WRITE, &remote_dst)) {
        CloseHandle(h_dst);
        free(s8);
        return false;
    }
    CloseHandle(h_dst);

    size_t l1 = strlen(s8) + 1, l2 = strlen(user_pw) + 1;
    uint8_t *pay = (uint8_t *)malloc(l1 + l2);
    if (!pay) { free(s8); return false; }
    memcpy(pay, s8, l1);
    memcpy(pay + l1, user_pw, l2);
    free(s8);

    FbReqHdr req; memset(&req, 0, sizeof(req));
    req.magic = FB_PROTO_MAGIC; req.cmd = FB_CMD_CREATE_ENC_TEST;
    req.payload_len = (uint32_t)(l1 + l2);
    req.handle_val = remote_dst;
    FbRespHdr resp;
    bool ok = rpc(fc, &req, pay, &resp, NULL) && resp.status == 0;
    free(pay);
    return ok;
}
