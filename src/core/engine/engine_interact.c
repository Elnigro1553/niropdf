#include "engine_internal.h"
#include "niro_sig.h"

/* --- Fallback single-page text extraction (multi-threaded search uses NiroCore directly!) --- */

bool pdf_engine_extract_page_search_text(
    PdfEngineState *eng, int32_t page_index, bool match_case, bool purge_after, PdfSearchTextBuf *buf)
{
    (void)purge_after;
    if (!eng || !buf) return false;
    buf->len = 0;
    while (InterlockedCompareExchange(&eng->ui_priority, 0, 0) > 0) Sleep(1);

    EnterCriticalSection(&eng->lock);
    if (!eng->is_open || page_index < 0 || page_index >= eng->page_count) {
        LeaveCriticalSection(&eng->lock);
        return false;
    }

    if (eng->core) {
        NiroCharVec vec = {0};
        bool ok = niro_search_extract_page(eng->core, page_index, match_case, true, &eng->search_scratch, &vec);
        if (ok && vec.len > 0) {
            if (vec.len > buf->cap) {
                PdfPageChar *nc = (PdfPageChar *)realloc(buf->chars, vec.len * sizeof(PdfPageChar));
                if (nc) { buf->chars = nc; buf->cap = vec.len; }
            }
            size_t n = vec.len <= buf->cap ? vec.len : buf->cap;
            for (size_t i = 0; i < n; i++) {
                buf->chars[i].norm_cp = vec.items[i].norm_cp;
                buf->chars[i].orig_cp = vec.items[i].orig_cp;
                buf->chars[i].x0 = vec.items[i].x0;
                buf->chars[i].y0 = vec.items[i].y0;
                buf->chars[i].x1 = vec.items[i].x1;
                buf->chars[i].y1 = vec.items[i].y1;
            }
            buf->len = n;
        }
        niro_char_vec_free(&vec);
        LeaveCriticalSection(&eng->lock);
        return ok;
    }

    if (eng_ensure_fallback_open_unlocked(eng)) {
        int32_t cnt = 0;
        FbTextChar *fc = fallback_client_extract_text(eng->fallback, page_index, &cnt);
        if (fc && cnt > 0) {
            if ((size_t)cnt > buf->cap) {
                PdfPageChar *nc = (PdfPageChar *)realloc(buf->chars, (size_t)cnt * sizeof(PdfPageChar));
                if (nc) { buf->chars = nc; buf->cap = (size_t)cnt; }
            }
            bool last_sp = true;
            for (int32_t i = 0; i < cnt && buf->len < buf->cap; i++) {
                uint32_t cp = fc[i].cp;
                if (cp == 0 || cp == 0x00AD) continue;
                if (niro_is_space(cp)) {
                    if (!last_sp) {
                        buf->chars[buf->len++] = (PdfPageChar){ ' ', ' ', fc[i].x0, fc[i].y0, fc[i].x1, fc[i].y1 };
                        last_sp = true;
                    }
                    continue;
                }
                last_sp = false;
                buf->chars[buf->len++] = (PdfPageChar){
                    niro_normalize_char(cp, match_case), cp, fc[i].x0, fc[i].y0, fc[i].x1, fc[i].y1
                };
                if (fc[i].newline_after && !last_sp && buf->len < buf->cap) {
                    buf->chars[buf->len++] = (PdfPageChar){ ' ', ' ', 0, 0, 0, 0 };
                    last_sp = true;
                }
            }
        }
        free(fc);
        LeaveCriticalSection(&eng->lock);
        return true;
    }
    LeaveCriticalSection(&eng->lock);
    return false;
}

/* --- Thumbnail rendering --- */

HBITMAP pdf_engine_render_thumbnail(
    PdfEngineState *eng, int32_t page_index, int max_w, int max_h,
    ReadingTheme theme, int *out_w, int *out_h)
{
    if (!eng || !eng->is_open || page_index < 0 || page_index >= eng->page_count) return NULL;
    if (max_w < 8) max_w = 120;
    if (max_h < 8) max_h = 160;

    UI_LOCK(eng);
    HBITMAP hbmp = NULL;
    if (eng->core && eng->renderer) {
        NiroPageInfo pi;
        if (niro_core_get_page_info(eng->core, page_index, &pi)) {
            float pw = pi.crop_box.x1 - pi.crop_box.x0;
            float ph = pi.crop_box.y1 - pi.crop_box.y0;
            if (pw > 1.0f && ph > 1.0f) {
                float sx = (float)max_w / pw, sy = (float)max_h / ph;
                float scale = sx < sy ? sx : sy;
                int tw = (int)floorf(pw * scale + 0.5f), th = (int)floorf(ph * scale + 0.5f);
                if (tw < 1) tw = 1; if (th < 1) th = 1;
                BITMAPINFO bmi; memset(&bmi, 0, sizeof(bmi));
                bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
                bmi.bmiHeader.biWidth = tw; bmi.bmiHeader.biHeight = -th;
                bmi.bmiHeader.biPlanes = 1; bmi.bmiHeader.biBitCount = 32;
                bmi.bmiHeader.biCompression = BI_RGB;
                void *bits = NULL;
                HDC sdc = GetDC(NULL);
                hbmp = CreateDIBSection(sdc, &bmi, DIB_RGB_COLORS, &bits, NULL, 0);
                ReleaseDC(NULL, sdc);
                if (hbmp && bits) {
                    if (niro_render_page_to_bgra(
                            eng->renderer, eng->core, page_index,
                            (uint8_t *)bits, tw, th, 0, (double)scale, 0, 0,
                            pi.crop_box, false, 0, th) == NIRO_RENDER_OK) {
                        if (theme != THEME_LIGHT) {
                            bool keep_dark = (theme == THEME_DARK && eng->smart_dark_mode &&
                                              eng_is_dark_page_slice((const uint8_t *)bits, tw, 0, 0, tw, th));
                            if (keep_dark) {
                                uint8_t *pxb = (uint8_t *)bits;
                                for (int i = 3; i < tw * th * 4; i += 4) pxb[i] = 255;
                            } else {
                                eng_apply_theme_filter_sse2_ex((uint8_t *)bits, tw * th, theme, eng->smart_dark_mode);
                            }
                        }
                        if (out_w) *out_w = tw;
                        if (out_h) *out_h = th;
                    } else {
                        DeleteObject(hbmp);
                        hbmp = NULL;
                    }
                }
            }
        }
    }
    if (!hbmp && eng_ensure_fallback_open_unlocked(eng)) {
        int tw = 0, th = 0;
        const uint8_t *shm = fallback_client_render_thumb_ex(eng->fallback, page_index, max_w, max_h, (int)theme, eng->smart_dark_mode, &tw, &th);
        if (shm && tw > 0 && th > 0) {
            eng->fallback_last_use_tick = GetTickCount64();
            BITMAPINFO bmi; memset(&bmi, 0, sizeof(bmi));
            bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
            bmi.bmiHeader.biWidth = tw; bmi.bmiHeader.biHeight = -th;
            bmi.bmiHeader.biPlanes = 1; bmi.bmiHeader.biBitCount = 32;
            bmi.bmiHeader.biCompression = BI_RGB;
            void *bits = NULL;
            HDC sdc = GetDC(NULL);
            hbmp = CreateDIBSection(sdc, &bmi, DIB_RGB_COLORS, &bits, NULL, 0);
            ReleaseDC(NULL, sdc);
            if (hbmp && bits) {
                memcpy(bits, shm, (size_t)tw * (size_t)th * 4);
                if (out_w) *out_w = tw;
                if (out_h) *out_h = th;
            }
        } else if (!fallback_client_is_running(eng->fallback)) {
            eng->fallback_doc_open = false;
        }
    }
    UI_UNLOCK(eng);
    return hbmp;
}

/* --- Outline (bookmarks) --- */

PdfOutlineNode *pdf_engine_load_outline(PdfEngineState *eng) {
    if (!eng) return NULL;
    UI_LOCK(eng);
    if (!eng->is_open) { UI_UNLOCK(eng); return NULL; }
    PdfOutlineNode *root = NULL;
    if (eng->core) root = niro_core_load_outline(eng->core);
    else if (eng_ensure_fallback_open_unlocked(eng)) root = fallback_client_load_outline(eng->fallback);
    UI_UNLOCK(eng);
    return root;
}

void pdf_engine_free_outline(PdfOutlineNode *root) {
    while (root) {
        PdfOutlineNode *next = root->next_sibling;
        if (root->first_child) pdf_engine_free_outline(root->first_child);
        free(root->title);
        free(root);
        root = next;
    }
}

bool pdf_engine_format_page_label(PdfEngineState *eng, int32_t page_index, wchar_t *out, size_t cap) {
    if (!eng || !eng->core || !out || cap < 2) return false;
    return niro_core_format_page_label(eng->core, page_index, out, cap);
}

int32_t pdf_engine_find_page_by_label(PdfEngineState *eng, const wchar_t *label_w) {
    if (!eng || !eng->core || !label_w || !label_w[0]) return -1;
    return niro_core_find_page_by_label(eng->core, label_w);
}

void pdf_engine_set_smart_dark_mode(PdfEngineState *eng, bool enabled) {
    if (!eng) return;
    UI_LOCK(eng);
    eng->smart_dark_mode = enabled;
    UI_UNLOCK(eng);
}

bool pdf_engine_get_smart_dark_mode(const PdfEngineState *eng) {
    return eng ? eng->smart_dark_mode : true;
}

bool pdf_engine_has_xfa(const PdfEngineState *eng) {
    return eng && eng->core && niro_core_has_xfa(eng->core);
}

bool pdf_engine_has_sig(const PdfEngineState *eng) {
    return eng && eng->core && niro_core_has_sig(eng->core);
}

bool pdf_engine_verify_all_sigs(const PdfEngineState *eng, int32_t *out_status, wchar_t *out_summary, size_t cap) {
    if (out_status) *out_status = NIRO_SIG_ERROR;
    if (out_summary && cap > 0) out_summary[0] = L'\0';
    if (!eng || !eng->core || !niro_core_has_sig(eng->core)) return false;

    int32_t total = niro_core_count_sigs(eng->core);
    if (total <= 0) {
        if (out_summary && cap > 0) wcscpy_s(out_summary, cap, L"No se encontraron firmas verificables.");
        return false;
    }

    wchar_t dll_path[MAX_PATH * 2] = {0};
    DWORD n = GetModuleFileNameW(NULL, dll_path, MAX_PATH * 2);
    wchar_t *sl = (n > 0 && n < MAX_PATH * 2) ? wcsrchr(dll_path, L'\\') : NULL;
    if (!sl) return false;
    wcscpy_s(sl + 1, (size_t)(MAX_PATH * 2 - (sl + 1 - dll_path)), L"niro_sig.dll");

    HMODULE hmod = LoadLibraryW(dll_path);
    if (!hmod) {
        if (out_summary && cap > 0) wcscpy_s(out_summary, cap, L"Plugin opcional niro_sig.dll no instalado.");
        return false;
    }
    NiroSigVerifyFn fn = (NiroSigVerifyFn)GetProcAddress(hmod, "niro_sig_verify_file");
    int32_t worst = NIRO_SIG_VALID;
    size_t pos = 0;
    NiroBuf der = {0};

    for (int32_t i = 0; i < total && fn; i++) {
        NiroSigMeta meta;
        if (!niro_core_get_sig_at(eng->core, i, &meta, &der)) continue;
        NiroSigResult res; memset(&res, 0, sizeof(res));
        int st = fn(niro_core_path(eng->core), meta.br[0], meta.br[1], meta.br[2], meta.br[3], der.data, der.len, &res);
        if (i == 0 || st > worst || st < 0) worst = st;
        if (out_summary && cap > pos + 1) {
            int w = swprintf_s(out_summary + pos, cap - pos,
                L"%s#%d: %s — %s%s%s%s%s%s%s\r\n",
                i > 0 ? L"\r\n" : L"", i + 1,
                res.signer_name[0] ? res.signer_name : L"(Desconocido)",
                res.detail[0] ? res.detail : L"Error",
                meta.reason[0] ? L" | Motivo: " : L"", meta.reason,
                meta.location[0] ? L" | Lugar: " : L"", meta.location,
                meta.date[0] ? L" | Fecha: " : L"", meta.date);
            if (w > 0) pos += (size_t)w;
        }
    }
    FreeLibrary(hmod);
    niro_buf_free(&der);
    if (out_status) *out_status = worst;
    return true;
}

bool pdf_engine_verify_first_sig(const PdfEngineState *eng, int32_t *out_status, wchar_t *out_summary, size_t cap) {
    return pdf_engine_verify_all_sigs(eng, out_status, out_summary, cap);
}

bool pdf_engine_get_page_preview(PdfEngineState *eng, int32_t page_index, wchar_t *out_preview, size_t cap) {
    if (!out_preview || cap < 2) return false;
    out_preview[0] = L'\0';
    if (!eng || !eng->core || page_index < 0 || page_index >= eng->page_count) return false;
    NiroSearchScratch sc; niro_search_scratch_init(&sc);
    NiroCharVec vec = {0};
    bool ok = niro_search_extract_page(eng->core, page_index, true, true, &sc, &vec) && vec.len > 0;
    if (ok) {
        size_t pos = 0;
        for (size_t i = 0; i < vec.len && pos + 2 < cap; i++) {
            uint32_t cp = vec.items[i].orig_cp ? vec.items[i].orig_cp : vec.items[i].norm_cp;
            if (cp == 0 || cp == '\r' || cp == '\n') cp = ' ';
            if (cp <= 0xFFFF) out_preview[pos++] = (wchar_t)cp;
        }
        while (pos > 0 && out_preview[pos - 1] == L' ') pos--;
        out_preview[pos] = L'\0';
    }
    niro_char_vec_free(&vec);
    niro_search_scratch_free(&sc);
    return out_preview[0] != L'\0';
}

/* --- Viewport <-> PDF coordinate mapping & interaction --- */

bool pdf_engine_viewport_to_page_pt(
    PdfEngineState *eng, const ViewportLayout *vp, ViewMode mode, int32_t current_page,
    int view_w, int view_h, double scroll_x_px, double scroll_y_px, double px_per_pt,
    int pt_x, int pt_y, int32_t *out_page_index, float *out_page_x, float *out_page_y)
{
    if (!eng || !eng->is_open || !vp || vp->page_count <= 0 || px_per_pt <= 0.0) return false;
    int32_t pidx = current_page;
    int px0 = 0, py0 = 0, pw = 0, ph = 0;

    if (mode == VIEW_SINGLE_PAGE) {
        if (pidx < 0 || pidx >= vp->page_count) return false;
        pdf_engine_single_page_layout(vp, pidx, view_w, view_h, px_per_pt, 24.0, scroll_x_px, scroll_y_px,
                                      &px0, &py0, &pw, &ph, NULL, NULL);
        if (pt_x < px0 || pt_x >= px0 + pw || pt_y < py0 || pt_y >= py0 + ph) return false;
    } else if (mode == VIEW_TWO_PAGE) {
        int32_t lidx = -1, ridx = -1;
        int lx = 0, ly = 0, lw = 0, lh = 0, rx = 0, ry = 0, rw = 0, rh = 0;
        pdf_engine_two_page_layout(vp, current_page, view_w, view_h, px_per_pt, 24.0, 12.0,
                                   scroll_x_px, scroll_y_px, &lidx, &ridx,
                                   &lx, &ly, &lw, &lh, &rx, &ry, &rw, &rh, NULL, NULL);
        if (lidx >= 0 && pt_x >= lx && pt_x < lx + lw && pt_y >= ly && pt_y < ly + lh) {
            pidx = lidx; px0 = lx; py0 = ly; pw = lw; ph = lh;
        } else if (ridx >= 0 && pt_x >= rx && pt_x < rx + rw && pt_y >= ry && pt_y < ry + rh) {
            pidx = ridx; px0 = rx; py0 = ry; pw = rw; ph = rh;
        } else return false;
    } else {
        double abs_y = scroll_y_px + (double)pt_y;
        pidx = viewport_page_at_y_pts(vp, (float)(abs_y / px_per_pt));
        float dw = 612.0f, dh = 792.0f;
        viewport_get_page_display_size(vp, pidx, &dw, &dh);
        pw = (int)ceil((double)dw * px_per_pt); ph = (int)ceil((double)dh * px_per_pt);
        double max_w_px = viewport_max_width_px(vp, px_per_pt);
        px0 = (int)floor(((double)view_w > max_w_px ? ((double)view_w - pw) * 0.5 : (max_w_px - pw) * 0.5) - scroll_x_px);
        py0 = (int)floor(viewport_get_page_y_px(vp, pidx, px_per_pt) - scroll_y_px);
        if (pt_x < px0 || pt_x >= px0 + pw || pt_y < py0 || pt_y >= py0 + ph) return false;
    }

    UI_LOCK(eng);
    NiroRectF bounds = { 0, 0, 612.0f, 792.0f };
    eng_get_effective_bounds_unlocked(eng, pidx, &bounds);
    UI_UNLOCK(eng);

    GeoMat ctm = eng_compute_page_geo_matrix(bounds, vp->rotation_steps, px_per_pt, (float)px0, (float)py0);
    float px = 0, py = 0;
    eng_geo_inv_pt(ctm, (float)pt_x, (float)pt_y, &px, &py);
    if (out_page_index) *out_page_index = pidx;
    if (out_page_x) *out_page_x = px;
    if (out_page_y) *out_page_y = py;
    return true;
}

bool pdf_engine_hit_test_link(PdfEngineState *eng, int32_t page_index, float page_x, float page_y, PdfLinkTarget *out_link) {
    if (!eng || !out_link) return false;
    UI_LOCK(eng);
    if (!eng->is_open) { UI_UNLOCK(eng); return false; }
    eng_ensure_cache_page(eng, page_index, false, true);
    for (int32_t i = 0; i < eng->cache_link_count; i++) {
        const NiroCoreLink *l = &eng->cache_links[i];
        if (page_x >= l->rect.x0 && page_x <= l->rect.x1 && page_y >= l->rect.y0 && page_y <= l->rect.y1) {
            memset(out_link, 0, sizeof(*out_link));
            out_link->is_internal = l->is_internal;
            out_link->target_page = l->target_page;
            strncpy_s(out_link->uri, sizeof(out_link->uri), l->uri, _TRUNCATE);
            UI_UNLOCK(eng);
            return true;
        }
    }
    UI_UNLOCK(eng);
    return false;
}

int32_t pdf_engine_hit_test_char(PdfEngineState *eng, int32_t page_index, float page_x, float page_y, float tolerance_pts) {
    if (!eng) return -1;
    UI_LOCK(eng);
    if (!eng->is_open) { UI_UNLOCK(eng); return -1; }
    eng_ensure_cache_page(eng, page_index, true, false);
    if (!eng->cache_chars || eng->cache_char_count <= 0) { UI_UNLOCK(eng); return -1; }
    int32_t best = -1;
    float best_d2 = tolerance_pts * tolerance_pts;
    for (int32_t i = 0; i < eng->cache_char_count; i++) {
        NiroRectF r = eng->cache_chars[i].rect;
        if (page_x >= r.x0 && page_x <= r.x1 && page_y >= r.y0 && page_y <= r.y1) {
            UI_UNLOCK(eng);
            return i;
        }
        float cx = (r.x0 + r.x1) * 0.5f, cy = (r.y0 + r.y1) * 0.5f;
        float d2 = (page_x - cx) * (page_x - cx) + (page_y - cy) * (page_y - cy);
        if (d2 < best_d2) { best_d2 = d2; best = i; }
    }
    UI_UNLOCK(eng);
    return best;
}

bool pdf_engine_get_word_bounds(PdfEngineState *eng, int32_t page_index, int32_t char_index, int32_t *out_start, int32_t *out_count) {
    if (!eng || char_index < 0) return false;
    UI_LOCK(eng);
    if (!eng->is_open) { UI_UNLOCK(eng); return false; }
    eng_ensure_cache_page(eng, page_index, true, false);
    if (!eng->cache_chars || char_index >= eng->cache_char_count) { UI_UNLOCK(eng); return false; }
    if (!niro_is_word_char(eng->cache_chars[char_index].cp)) {
        if (out_start) *out_start = char_index;
        if (out_count) *out_count = 1;
        UI_UNLOCK(eng);
        return true;
    }
    int32_t s = char_index;
    while (s > 0 && niro_is_word_char(eng->cache_chars[s - 1].cp)) s--;
    int32_t e = char_index;
    while (e + 1 < eng->cache_char_count && niro_is_word_char(eng->cache_chars[e + 1].cp)) e++;
    if (out_start) *out_start = s;
    if (out_count) *out_count = e - s + 1;
    UI_UNLOCK(eng);
    return true;
}

void pdf_engine_set_study_highlights(PdfEngineState *eng, const PdfStudyHighlight *items, int32_t count) {
    if (!eng) return;
    UI_LOCK(eng);
    free(eng->study_hl);
    eng->study_hl = NULL;
    eng->study_hl_count = 0;
    if (items && count > 0) {
        eng->study_hl = (PdfStudyHighlight *)malloc((size_t)count * sizeof(PdfStudyHighlight));
        if (eng->study_hl) {
            memcpy(eng->study_hl, items, (size_t)count * sizeof(PdfStudyHighlight));
            eng->study_hl_count = count;
        }
    }
    UI_UNLOCK(eng);
}

bool pdf_engine_get_selection_bounds(PdfEngineState *eng, const PdfTextSelection *sel, float *x0, float *y0, float *x1, float *y1) {
    if (!eng || !sel || sel->char_count <= 0 || sel->page_index < 0) return false;
    UI_LOCK(eng);
    if (!eng->is_open) { UI_UNLOCK(eng); return false; }
    eng_ensure_cache_page(eng, sel->page_index, true, false);
    if (!eng->cache_chars || eng->cache_char_count <= 0) { UI_UNLOCK(eng); return false; }
    int32_t s = sel->start_char < 0 ? 0 : sel->start_char;
    int32_t e = s + sel->char_count;
    if (e > eng->cache_char_count) e = eng->cache_char_count;
    if (s >= e) { UI_UNLOCK(eng); return false; }
    float bx0 = 1e9f, by0 = 1e9f, bx1 = -1e9f, by1 = -1e9f;
    for (int32_t i = s; i < e; i++) {
        NiroRectF r = eng->cache_chars[i].rect;
        if (r.x1 <= r.x0 && r.y1 <= r.y0) continue;
        if (r.x0 < bx0) bx0 = r.x0;
        if (r.y0 < by0) by0 = r.y0;
        if (r.x1 > bx1) bx1 = r.x1;
        if (r.y1 > by1) by1 = r.y1;
    }
    UI_UNLOCK(eng);
    if (bx1 <= bx0 || by1 <= by0) return false;
    if (x0) *x0 = bx0; if (y0) *y0 = by0; if (x1) *x1 = bx1; if (y1) *y1 = by1;
    return true;
}

wchar_t *pdf_engine_copy_selection_text(PdfEngineState *eng, int32_t page_index, int32_t start_char, int32_t char_count) {
    if (!eng || start_char < 0 || char_count <= 0) return NULL;
    UI_LOCK(eng);
    if (!eng->is_open) { UI_UNLOCK(eng); return NULL; }
    eng_ensure_cache_page(eng, page_index, true, false);
    if (!eng->cache_chars || start_char >= eng->cache_char_count) { UI_UNLOCK(eng); return NULL; }
    int32_t end = start_char + char_count;
    if (end > eng->cache_char_count) end = eng->cache_char_count;
    wchar_t *buf = (wchar_t *)malloc(((size_t)(end - start_char) * 2 + 4) * sizeof(wchar_t));
    if (!buf) { UI_UNLOCK(eng); return NULL; }
    size_t len = 0;
    for (int32_t i = start_char; i < end; i++) {
        uint32_t cp = eng->cache_chars[i].cp;
        if (cp == 0) continue;
        if (cp <= 0xFFFF) buf[len++] = (wchar_t)cp;
        else if (cp <= 0x10FFFF) {
            uint32_t u = cp - 0x10000;
            buf[len++] = (wchar_t)(0xD800 + (u >> 10));
            buf[len++] = (wchar_t)(0xDC00 + (u & 0x3FF));
        }
        if (eng->cache_chars[i].newline_after && i + 1 < end) { buf[len++] = L'\r'; buf[len++] = L'\n'; }
    }
    buf[len] = L'\0';
    UI_UNLOCK(eng);
    return buf;
}

/* --- Banded printing (uses NiroRender Fast-Path or sandboxed fallback at <= 300 DPI) --- */

bool pdf_engine_render_page_for_print(PdfEngineState *eng, HDC printer_dc, int32_t page_index, int32_t rot_steps) {
    if (!eng || !printer_dc || page_index < 0) return false;
    UI_LOCK(eng);
    if (!eng->is_open || page_index >= eng->page_count) { UI_UNLOCK(eng); return false; }

    int pr_w = GetDeviceCaps(printer_dc, HORZRES);
    int pr_h = GetDeviceCaps(printer_dc, VERTRES);
    int dpi_x = GetDeviceCaps(printer_dc, LOGPIXELSX);
    int dpi_y = GetDeviceCaps(printer_dc, LOGPIXELSY);
    if (pr_w <= 0 || pr_h <= 0) { UI_UNLOCK(eng); return false; }
    if (dpi_x <= 0) dpi_x = 300;
    if (dpi_y <= 0) dpi_y = 300;

    NiroRectF bounds = { 0, 0, 612.0f, 792.0f };
    eng_get_effective_bounds_unlocked(eng, page_index, &bounds);
    float raw_w = bounds.x1 - bounds.x0, raw_h = bounds.y1 - bounds.y0;
    int nr = ((rot_steps % 4) + 4) % 4;
    bool swap = (nr == 1 || nr == 3);
    double page_w_pt = swap ? raw_h : raw_w;
    double page_h_pt = swap ? raw_w : raw_h;
    double dest_scale = fmin((double)pr_w / page_w_pt, (double)pr_h / page_h_pt);
    int dest_w = (int)floor(page_w_pt * dest_scale), dest_h = (int)floor(page_h_pt * dest_scale);
    if (dest_w < 1) dest_w = 1; if (dest_h < 1) dest_h = 1;
    int dest_x0 = (pr_w - dest_w) / 2, dest_y0 = (pr_h - dest_h) / 2;

    double eff_dpi = fmin(300.0, fmax((double)dpi_x, (double)dpi_y));
    double rast_ppp = eff_dpi / 72.0;
    int rast_w = (int)ceil(page_w_pt * rast_ppp), rast_h = (int)ceil(page_h_pt * rast_ppp);
    if (rast_w > dest_w) { rast_w = dest_w; rast_h = dest_h; rast_ppp = dest_scale; }
    if (rast_w < 1) rast_w = 1; if (rast_h < 1) rast_h = 1;

    const int BAND_H = 256;
    uint8_t *band = (uint8_t *)malloc((size_t)rast_w * (size_t)BAND_H * 4);
    if (!band) { UI_UNLOCK(eng); return false; }

    BITMAPINFO bmi; memset(&bmi, 0, sizeof(bmi));
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = rast_w;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    bool ok = true;
    for (int by = 0; by < rast_h; by += BAND_H) {
        int bh = rast_h - by;
        if (bh > BAND_H) bh = BAND_H;
        bool drew = false;
        if (eng->core && eng->renderer) {
            NiroPageInfo pi;
            if (niro_core_get_page_info(eng->core, page_index, &pi)) {
                NiroRectF pdf_crop = { pi.crop_box.x0 + bounds.x0, pi.crop_box.y1 - bounds.y1,
                                       pi.crop_box.x0 + bounds.x1, pi.crop_box.y1 - bounds.y0 };
                drew = (niro_render_page_to_bgra(eng->renderer, eng->core, page_index,
                        band, rast_w, bh, nr, rast_ppp, 0, -by, pdf_crop, true, 0, bh) == NIRO_RENDER_OK);
            }
        }
        if (!drew && eng_ensure_fallback_open_unlocked(eng)) {
            float x0, y0, x1, y1;
            const uint8_t *shm = fallback_client_render_band(
                eng->fallback, page_index, rast_w, by, bh, nr, 0, eng->auto_crop, rast_ppp, 0.0f, &x0, &y0, &x1, &y1);
            if (shm) { memcpy(band, shm, (size_t)rast_w * (size_t)bh * 4); drew = true; }
        }
        if (!drew) { ok = false; break; }
        bmi.bmiHeader.biHeight = -bh;
        int dy0 = dest_y0 + (int)lround(((double)by / (double)rast_h) * (double)dest_h);
        int dy1 = dest_y0 + (int)lround(((double)(by + bh) / (double)rast_h) * (double)dest_h);
        StretchDIBits(printer_dc, dest_x0, dy0, dest_w, (dy1 - dy0 > 0 ? dy1 - dy0 : 1), 0, 0, rast_w, bh, band, &bmi, DIB_RGB_COLORS, SRCCOPY);
    }
    free(band);
    UI_UNLOCK(eng);
    return ok;
}

bool pdf_engine_create_encrypted_test_pdf(const wchar_t *src_pdf, const wchar_t *dst_pdf, const char *user_pw) {
    FallbackClient *fc = fallback_client_create();
    if (!fc) return false;
    bool ok = fallback_client_create_encrypted_test_pdf(fc, src_pdf, dst_pdf, user_pw);
    fallback_client_destroy(fc);
    return ok;
}
