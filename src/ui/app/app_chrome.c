#include "app_internal.h"
#include "niro_core.h"
#include "niro_search.h"

/* --- Custom painted chrome: Tab bar, Home screen, Status bar, Owner-draw buttons --- */

static void draw_round_rect(HDC hdc, RECT rc, int r, COLORREF fill, COLORREF border) {
    ui_draw_round_rect(hdc, rc, r, fill, border);
}

int app_tabbar_zone_at(const AppState *app, int mx, int my) {
    int tbh = app_tabbar_h(app);
    if (my < 0 || my >= tbh) return -2;
    RECT rc; GetClientRect(app->hwnd, &rc);
    int w = rc.right - rc.left;
    int x = app_spx(app, 6);
    int hw = app_spx(app, 64);
    if (mx >= x && mx < x + hw) return -1;
    x += hw + app_spx(app, 4);

    int tw = app_spx(app, 180);
    for (int32_t i = 0; i < app->tabs.count && x < w - app_spx(app, 40); i++) {
        if (mx >= x && mx < x + tw) {
            if (mx >= x + tw - app_spx(app, 22)) return 1000 + i;
            return i;
        }
        x += tw + app_spx(app, 4);
    }
    if (mx >= x && mx < x + app_spx(app, 26)) return 2000;
    return -2;
}

void app_paint_tabbar(AppState *app, HDC hdc, int w) {
    int tbh = app_tabbar_h(app);
    if (tbh <= 0) return;
    ThemePalette pal = niro_get_palette(app->theme);
    RECT bar = { 0, 0, w, tbh };
    HBRUSH bg = CreateSolidBrush(pal.surface_bg);
    FillRect(hdc, &bar, bg);
    DeleteObject(bg);

    HFONT oldf = (HFONT)SelectObject(hdc, app->ui_font);
    SetBkMode(hdc, TRANSPARENT);
    int pad = app_spx(app, 6);
    int ty = app_spx(app, 4);
    int x = pad;

    /* Home tab */
    int hw = app_spx(app, 64);
    RECT hrc = { x, ty, x + hw, tbh };
    bool home_act = (app->tabs.active_index == -1);
    bool home_hov = (app->hover_tab_zone == -1);
    draw_round_rect(hdc, hrc, app_spx(app, 6),
        home_act ? pal.card_bg : (home_hov ? pal.btn_hover : pal.surface_bg),
        home_act ? pal.btn_active_border : pal.border_line);
    SetTextColor(hdc, home_act ? pal.btn_active_fg : (home_hov ? pal.text_primary : pal.text_secondary));
    DrawTextW(hdc, i18n_tr(STR_HOME_TAB), -1, &hrc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    x += hw + app_spx(app, 4);

    /* Document tabs */
    int tw = app_spx(app, 180);
    for (int32_t i = 0; i < app->tabs.count && x < w - app_spx(app, 40); i++) {
        bool act = (i == app->tabs.active_index);
        bool hov = (app->hover_tab_zone == i || app->hover_tab_zone == 1000 + i);
        bool xhov = (app->hover_tab_zone == 1000 + i);
        RECT trc = { x, ty, x + tw, tbh };
        draw_round_rect(hdc, trc, app_spx(app, 6),
            act ? pal.card_bg : (hov ? pal.btn_hover : pal.surface_bg),
            act ? pal.btn_active_border : pal.border_line);
        RECT txt_rc = { x + app_spx(app, 8), ty, x + tw - app_spx(app, 24), tbh };
        SetTextColor(hdc, act ? pal.text_primary : pal.text_secondary);
        DrawTextW(hdc, app->tabs.items[i].file_name, -1, &txt_rc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
        RECT xrc = { x + tw - app_spx(app, 22), ty + app_spx(app, 4), x + tw - app_spx(app, 4), tbh - app_spx(app, 4) };
        if (xhov) draw_round_rect(hdc, xrc, app_spx(app, 4), pal.border_line, pal.border_line);
        SetTextColor(hdc, xhov ? pal.text_primary : pal.text_secondary);
        DrawTextW(hdc, L"×", -1, &xrc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        x += tw + app_spx(app, 4);
    }

    /* + button */
    bool phov = (app->hover_tab_zone == 2000);
    RECT prc = { x, ty + app_spx(app, 1), x + app_spx(app, 26), tbh - app_spx(app, 3) };
    draw_round_rect(hdc, prc, app_spx(app, 6), phov ? pal.btn_hover : pal.card_bg, phov ? pal.btn_active_border : pal.border_line);
    SetTextColor(hdc, pal.text_primary);
    DrawTextW(hdc, L"+", -1, &prc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);

    HPEN pen = CreatePen(PS_SOLID, 1, pal.border_line);
    HPEN op = (HPEN)SelectObject(hdc, pen);
    MoveToEx(hdc, 0, tbh - 1, NULL); LineTo(hdc, w, tbh - 1);
    SelectObject(hdc, op);
    DeleteObject(pen);
    SelectObject(hdc, oldf);
}

bool app_hit_test_tabbar(AppState *app, int mx, int my, bool middle_click) {
    int z = app_tabbar_zone_at(app, mx, my);
    if (z == -2) return false;
    if (z == -1) {
        if (!middle_click) app_switch_to_tab(app, -1);
        return true;
    }
    if (z == 2000) {
        if (!middle_click) app_prompt_open_pdf(app);
        return true;
    }
    if (z >= 1000) {
        app_close_tab(app, z - 1000);
        return true;
    }
    if (middle_click) app_close_tab(app, z);
    else app_switch_to_tab(app, z);
    return true;
}

/* --- Appendices & Reading Sessions helpers --- */

static int cmp_appendix(const void *a, const void *b) {
    return ((const AppendixEntry *)a)->start_page_index - ((const AppendixEntry *)b)->start_page_index;
}

void app_sync_notes_to_engine(AppState *app) {
    if (!app->notes || app->note_count <= 0) {
        pdf_engine_set_study_highlights(app->engine, NULL, 0);
        sidebar_set_notes(app->sidebar, NULL, 0);
        return;
    }
    PdfStudyHighlight *hl = (PdfStudyHighlight *)malloc((size_t)app->note_count * sizeof(PdfStudyHighlight));
    if (!hl) return;
    for (int32_t i = 0; i < app->note_count; i++) {
        hl[i].page_index = app->notes[i].page_index;
        hl[i].x0 = app->notes[i].x0; hl[i].y0 = app->notes[i].y0;
        hl[i].x1 = app->notes[i].x1; hl[i].y1 = app->notes[i].y1;
        hl[i].color_id = app->notes[i].color_id;
    }
    pdf_engine_set_study_highlights(app->engine, hl, app->note_count);
    free(hl);
    sidebar_set_notes(app->sidebar, app->notes, app->note_count);
}

void app_load_notes_for_active_doc(AppState *app, const wchar_t *file_path) {
    free(app->notes); app->notes = NULL; app->note_count = 0;
    StudyNote *tmp = (StudyNote *)calloc(NIRO_MAX_NOTES, sizeof(StudyNote));
    if (!tmp) return;
    int32_t n = storage_load_notes(file_path, tmp, NIRO_MAX_NOTES);
    if (n > 0) {
        app->notes = (StudyNote *)malloc((size_t)n * sizeof(StudyNote));
        if (app->notes) {
            memcpy(app->notes, tmp, (size_t)n * sizeof(StudyNote));
            app->note_count = n;
        }
    }
    free(tmp);
    app_sync_notes_to_engine(app);
}

void app_add_note_from_selection(AppState *app) {
    if (!app_has_doc(app) || app->sel.char_count <= 0) return;
    if (app->note_count >= NIRO_MAX_NOTES) return;
    float x0 = 0, y0 = 0, x1 = 0, y1 = 0;
    if (!pdf_engine_get_selection_bounds(app->engine, &app->sel, &x0, &y0, &x1, &y1)) return;
    wchar_t label[256] = {0};
    uint8_t col_id = 0;
    if (!ui_prompt_note_dialog(app->hwnd, app->sel.page_index + 1, L"", 0,
                               label, 256, &col_id, app->theme, app->ui_font, app->dpi_scale)) return;
    StudyNote *nn = (StudyNote *)realloc(app->notes, (size_t)(app->note_count + 1) * sizeof(StudyNote));
    if (!nn) return;
    app->notes = nn;
    StudyNote *sn = &app->notes[app->note_count++];
    memset(sn, 0, sizeof(*sn));
    sn->page_index = app->sel.page_index;
    sn->x0 = x0; sn->y0 = y0; sn->x1 = x1; sn->y1 = y1;
    sn->color_id = col_id;
    wcsncpy_s(sn->text, 256, label, _TRUNCATE);
    storage_save_notes(pdf_engine_path(app->engine), app->notes, app->note_count);
    app_sync_notes_to_engine(app);
    app_clear_selection(app);
    wcscpy_s(app->status_override, 256, i18n_tr(STR_STATUS_NOTE_SAVED));
    app_invalidate_viewport(app);
    app_invalidate_statusbar(app);
}

void app_edit_note_index(AppState *app, int32_t idx) {
    if (!app_has_doc(app) || !app->notes || idx < 0 || idx >= app->note_count) return;
    wchar_t edited[256] = {0};
    uint8_t col = app->notes[idx].color_id;
    if (!ui_prompt_note_dialog(app->hwnd, app->notes[idx].page_index + 1, app->notes[idx].text, col,
                               edited, 256, &col, app->theme, app->ui_font, app->dpi_scale)) return;
    wcsncpy_s(app->notes[idx].text, 256, edited, _TRUNCATE);
    app->notes[idx].color_id = (uint8_t)(col & 3);
    storage_save_notes(pdf_engine_path(app->engine), app->notes, app->note_count);
    app_sync_notes_to_engine(app);
    wcscpy_s(app->status_override, 256, i18n_tr(STR_STATUS_NOTE_SAVED));
    app_invalidate_viewport(app);
    app_invalidate_statusbar(app);
}

void app_set_note_color_index(AppState *app, int32_t idx, uint8_t color_id) {
    if (!app_has_doc(app) || !app->notes || idx < 0 || idx >= app->note_count) return;
    app->notes[idx].color_id = (uint8_t)(color_id & 3);
    storage_save_notes(pdf_engine_path(app->engine), app->notes, app->note_count);
    app_sync_notes_to_engine(app);
    app_invalidate_viewport(app);
}

void app_delete_note_index(AppState *app, int32_t idx) {
    if (!app_has_doc(app) || !app->notes || idx < 0 || idx >= app->note_count) return;
    for (int32_t i = idx; i + 1 < app->note_count; i++) app->notes[i] = app->notes[i + 1];
    app->note_count--;
    if (app->note_count == 0) { free(app->notes); app->notes = NULL; }
    storage_save_notes(pdf_engine_path(app->engine), app->notes, app->note_count);
    app_sync_notes_to_engine(app);
    app_invalidate_viewport(app);
}

void app_export_notes_markdown(AppState *app) {
    if (!app_has_doc(app) || !app->notes || app->note_count <= 0) return;
    wchar_t save_path[MAX_PATH * 2] = L"notas.md";
    OPENFILENAMEW ofn; memset(&ofn, 0, sizeof(ofn));
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = app->hwnd;
    ofn.lpstrFilter = L"Markdown (*.md)\0*.md\0All files (*.*)\0*.*\0";
    ofn.lpstrFile = save_path;
    ofn.nMaxFile = MAX_PATH * 2;
    ofn.lpstrDefExt = L"md";
    ofn.Flags = OFN_OVERWRITEPROMPT | OFN_NOCHANGEDIR;
    if (!GetSaveFileNameW(&ofn)) return;

    HANDLE hf = CreateFileW(save_path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (hf == INVALID_HANDLE_VALUE) return;
    DocumentTab *tab = tabs_active(&app->tabs);
    wchar_t hdr_w[512];
    swprintf_s(hdr_w, 512, L"# %s\r\n\r\n", tab ? tab->file_name : L"Notas");
    char u8[2048];
    int n = WideCharToMultiByte(CP_UTF8, 0, hdr_w, -1, u8, sizeof(u8), NULL, NULL);
    DWORD wr = 0;
    if (n > 1) WriteFile(hf, u8, (DWORD)(n - 1), &wr, NULL);

    static const wchar_t *const cols_es[4] = { L"Amarillo", L"Verde", L"Azul", L"Rosa" };
    static const wchar_t *const cols_en[4] = { L"Yellow", L"Green", L"Blue", L"Pink" };
    const wchar_t *const *cols = i18n_is_en() ? cols_en : cols_es;
    for (int32_t i = 0; i < app->note_count; i++) {
        const StudyNote *sn = &app->notes[i];
        wchar_t line_w[512];
        wchar_t plbl[48] = {0};
        bool has_lbl = pdf_engine_format_page_label(app->engine, sn->page_index, plbl, 48);
        if (has_lbl)
            swprintf_s(line_w, 512, L"- **Pág. %d (%s)** [%s]: %s\r\n", sn->page_index + 1, plbl, cols[sn->color_id & 3], sn->text[0] ? sn->text : L"—");
        else
            swprintf_s(line_w, 512, L"- **Pág. %d** [%s]: %s\r\n", sn->page_index + 1, cols[sn->color_id & 3], sn->text[0] ? sn->text : L"—");
        int ln = WideCharToMultiByte(CP_UTF8, 0, line_w, -1, u8, sizeof(u8), NULL, NULL);
        if (ln > 1) WriteFile(hf, u8, (DWORD)(ln - 1), &wr, NULL);
    }
    CloseHandle(hf);
    wcscpy_s(app->status_override, 256, i18n_tr(STR_STATUS_NOTES_EXPORTED));
    app_invalidate_statusbar(app);
}

void app_export_notes_json(AppState *app) {
    if (!app_has_doc(app) || !app->notes || app->note_count <= 0) return;
    wchar_t save_path[MAX_PATH * 2] = L"notas_niropdf.json";
    OPENFILENAMEW ofn; memset(&ofn, 0, sizeof(ofn));
    ofn.lStructSize = sizeof(ofn); ofn.hwndOwner = app->hwnd;
    ofn.lpstrFilter = L"JSON (*.json)\0*.json\0All (*.*)\0*.*\0";
    ofn.lpstrFile = save_path; ofn.nMaxFile = MAX_PATH * 2;
    ofn.lpstrDefExt = L"json"; ofn.Flags = OFN_OVERWRITEPROMPT | OFN_NOCHANGEDIR;
    if (!GetSaveFileNameW(&ofn)) return;
    if (storage_export_notes_json_file(save_path, app->notes, app->note_count)) {
        wcscpy_s(app->status_override, 256, i18n_tr(STR_STATUS_NOTES_EXPORTED));
        app_invalidate_statusbar(app);
    }
}

void app_import_notes_json(AppState *app) {
    if (!app_has_doc(app)) return;
    wchar_t open_path[MAX_PATH * 2] = {0};
    OPENFILENAMEW ofn; memset(&ofn, 0, sizeof(ofn));
    ofn.lStructSize = sizeof(ofn); ofn.hwndOwner = app->hwnd;
    ofn.lpstrFilter = L"JSON (*.json)\0*.json\0All (*.*)\0*.*\0";
    ofn.lpstrFile = open_path; ofn.nMaxFile = MAX_PATH * 2;
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (!GetOpenFileNameW(&ofn)) return;
    int32_t room = NIRO_MAX_NOTES - app->note_count;
    if (room <= 0) return;
    StudyNote *tmp = (StudyNote *)calloc((size_t)room, sizeof(StudyNote));
    if (!tmp) return;
    int32_t got = storage_import_notes_json_file(open_path, tmp, room, app->viewport.page_count);
    if (got > 0) {
        StudyNote *nn = (StudyNote *)realloc(app->notes, (size_t)(app->note_count + got) * sizeof(StudyNote));
        if (nn) {
            app->notes = nn;
            memcpy(app->notes + app->note_count, tmp, (size_t)got * sizeof(StudyNote));
            app->note_count += got;
            storage_save_notes(pdf_engine_path(app->engine), app->notes, app->note_count);
            app_sync_notes_to_engine(app);
            app_invalidate_viewport(app);
        }
    }
    free(tmp);
}

void app_search_all_open_tabs(AppState *app) {
    if (app->tabs.count <= 0) return;
    wchar_t q[128] = {0};
    if (!appendix_prompt_name(app->hwnd, app->tabs.count, L"", q, 128, app->theme, app->ui_font, app->dpi_scale) || !q[0]) return;
    /* Normalize query once (accent-insensitive) */
    uint32_t qn[128]; size_t qlen = 0;
    for (size_t i = 0; q[i] && qlen < 128; i++) qn[qlen++] = niro_normalize_char((uint32_t)q[i], false);
    if (qlen == 0) return;

    HMENU menu = CreatePopupMenu();
    typedef struct { int32_t tab; int32_t page; } TabHit;
    TabHit hits[40]; int nh = 0;

    NiroSearchScratch sc; niro_search_scratch_init(&sc);
    NiroCharVec vec = {0};
    for (int32_t ti = 0; ti < app->tabs.count && nh < 40; ti++) {
        bool enc = false;
        NiroCoreDoc *doc = niro_core_open(app->tabs.items[ti].file_path, &enc);
        if (!doc) continue;
        int32_t pc = niro_core_page_count(doc);
        int32_t found_in_tab = 0;
        for (int32_t p = 0; p < pc && found_in_tab < 5 && nh < 40; p++) {
            if (!niro_search_extract_page(doc, p, false, true, &sc, &vec) || vec.len < qlen) continue;
            for (size_t k = 0; k + qlen <= vec.len; k++) {
                if (vec.items[k].norm_cp != qn[0]) continue;
                bool ok = true;
                for (size_t j = 1; j < qlen; j++) if (vec.items[k + j].norm_cp != qn[j]) { ok = false; break; }
                if (ok) {
                    wchar_t lbl[200];
                    swprintf_s(lbl, 200, L"%s — p.%d", app->tabs.items[ti].file_name, p + 1);
                    AppendMenuW(menu, MF_STRING, 5000 + nh, lbl);
                    hits[nh++] = (TabHit){ ti, p };
                    found_in_tab++;
                    break;
                }
            }
        }
        niro_core_close(doc);
    }
    niro_char_vec_free(&vec); niro_search_scratch_free(&sc);

    if (nh == 0) {
        DestroyMenu(menu);
        wcscpy_s(app->status_override, 256, L"Sin coincidencias en pestañas abiertas.");
        app_invalidate_statusbar(app);
        return;
    }
    POINT pt; GetCursorPos(&pt);
    int cmd = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_LEFTALIGN, pt.x, pt.y, 0, app->hwnd, NULL);
    DestroyMenu(menu);
    if (cmd >= 5000 && cmd < 5000 + nh) {
        TabHit h = hits[cmd - 5000];
        if (h.tab != app->tabs.active_index) app_switch_to_tab(app, h.tab);
        app_go_to_page(app, h.page, false, true);
    }
}

void app_toggle_snapshot_mode(AppState *app) {
    if (!app_has_doc(app)) return;
    app->snapshot_mode = !app->snapshot_mode;
    app->is_dragging_snapshot = false;
    if (app->snapshot_mode) wcscpy_s(app->status_override, 256, i18n_tr(STR_STATUS_SNAPSHOT_ON));
    else app->status_override[0] = L'\0';
    app_invalidate_viewport(app);
    app_invalidate_statusbar(app);
}

void app_copy_snapshot_rect(AppState *app, RECT vr_rel) {
    int x0 = vr_rel.left < vr_rel.right ? vr_rel.left : vr_rel.right;
    int x1 = vr_rel.left < vr_rel.right ? vr_rel.right : vr_rel.left;
    int y0 = vr_rel.top < vr_rel.bottom ? vr_rel.top : vr_rel.bottom;
    int y1 = vr_rel.top < vr_rel.bottom ? vr_rel.bottom : vr_rel.top;
    int w = x1 - x0, h = y1 - y0;
    if (w < 4 || h < 4) return;
    RECT vr; app_get_viewport_rect(app, &vr);
    UpdateWindow(app->hwnd);
    HDC src = GetDC(app->hwnd);
    if (!src) return;
    HDC mdc = CreateCompatibleDC(src);
    BITMAPINFO bmi; memset(&bmi, 0, sizeof(bmi));
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = w; bmi.bmiHeader.biHeight = h;
    bmi.bmiHeader.biPlanes = 1; bmi.bmiHeader.biBitCount = 24; bmi.bmiHeader.biCompression = BI_RGB;
    int stride = ((w * 3 + 3) & ~3);
    DWORD img_bytes = (DWORD)(stride * h);
    void *bits = NULL;
    HBITMAP hbmp = CreateDIBSection(src, &bmi, DIB_RGB_COLORS, &bits, NULL, 0);
    if (mdc && hbmp && bits) {
        SelectObject(mdc, hbmp);
        BitBlt(mdc, 0, 0, w, h, src, vr.left + x0, vr.top + y0, SRCCOPY);
        GdiFlush();
        HGLOBAL hg = GlobalAlloc(GMEM_MOVEABLE, sizeof(BITMAPINFOHEADER) + img_bytes);
        if (hg) {
            uint8_t *dst = (uint8_t *)GlobalLock(hg);
            if (dst) {
                memcpy(dst, &bmi.bmiHeader, sizeof(BITMAPINFOHEADER));
                memcpy(dst + sizeof(BITMAPINFOHEADER), bits, img_bytes);
                GlobalUnlock(hg);
                if (OpenClipboard(app->hwnd)) {
                    EmptyClipboard();
                    SetClipboardData(CF_DIB, hg);
                    CloseClipboard();
                    wcscpy_s(app->status_override, 256, i18n_tr(STR_STATUS_SNAPSHOT_COPIED));
                } else {
                    GlobalFree(hg);
                }
            } else {
                GlobalFree(hg);
            }
        }
    }
    if (hbmp) DeleteObject(hbmp);
    if (mdc) DeleteDC(mdc);
    ReleaseDC(app->hwnd, src);
    app_invalidate_statusbar(app);
}

void app_clear_notes_on_current_page(AppState *app) {
    if (!app_has_doc(app) || !app->notes || app->note_count <= 0) return;
    int32_t w = 0;
    for (int32_t i = 0; i < app->note_count; i++) {
        if (app->notes[i].page_index != app->current_page) app->notes[w++] = app->notes[i];
    }
    if (w == app->note_count) return;
    app->note_count = w;
    if (w == 0) { free(app->notes); app->notes = NULL; }
    storage_save_notes(pdf_engine_path(app->engine), app->notes, app->note_count);
    app_sync_notes_to_engine(app);
    wcscpy_s(app->status_override, 256, i18n_tr(STR_STATUS_NOTES_CLEARED));
    app_invalidate_viewport(app);
    app_invalidate_statusbar(app);
}

void app_reveal_active_file_in_explorer(AppState *app) {
    if (!app_has_doc(app)) return;
    const wchar_t *p = pdf_engine_path(app->engine);
    if (!p || !p[0]) return;
    wchar_t arg[MAX_PATH * 2 + 16];
    swprintf(arg, MAX_PATH * 2 + 16, L"/select,\"%s\"", p);
    ShellExecuteW(app->hwnd, L"open", L"explorer.exe", arg, NULL, SW_SHOWNORMAL);
}

void app_mark_current_page_as_appendix(AppState *app) {
    if (!app_has_doc(app) || app->appendix_count >= NIRO_MAX_APPENDICES) return;
    wchar_t def_name[64];
    swprintf(def_name, 64, L"Apéndice %d", app->appendix_count + 1);
    wchar_t chosen[128] = {0};
    if (!appendix_prompt_name(app->hwnd, app->current_page + 1, def_name, chosen, 128, app->theme, app->ui_font, app->dpi_scale))
        return;

    AppendixEntry ae;
    memset(&ae, 0, sizeof(ae));
    wcsncpy_s(ae.name, 128, chosen, _TRUNCATE);
    ae.start_page_index = app->current_page;
    app->appendices[app->appendix_count++] = ae;
    qsort(app->appendices, (size_t)app->appendix_count, sizeof(AppendixEntry), cmp_appendix);
    storage_save_appendices(pdf_engine_path(app->engine), app->appendices, app->appendix_count);

    if (appendix_win_is_open(app->appendix_win)) {
        appendix_win_update(app->appendix_win, app->appendices, app->appendix_count, -1);
    }
    swprintf(app->status_override, 256, i18n_tr(STR_STATUS_AP_SAVED), ae.name, ae.start_page_index + 1);
    app_invalidate_statusbar(app);
}

void app_open_appendix_index(AppState *app, int32_t idx) {
    if (!app_has_doc(app) || idx < 0 || idx >= app->appendix_count) return;
    if (appendix_win_is_open(app->appendix_win)) {
        appendix_win_update(app->appendix_win, app->appendices, app->appendix_count, idx);
    } else {
        if (app->appendix_win) appendix_win_close(app->appendix_win);
        app->appendix_win = appendix_win_open(
            app->hwnd, app->engine, app->appendices, app->appendix_count, idx,
            app->theme, app->ui_font, app->dpi_scale);
    }
}

void app_remove_appendix_index(AppState *app, int32_t idx) {
    if (!app_has_doc(app) || idx < 0 || idx >= app->appendix_count) return;
    for (int32_t i = idx; i + 1 < app->appendix_count; i++) app->appendices[i] = app->appendices[i + 1];
    app->appendix_count--;
    storage_save_appendices(pdf_engine_path(app->engine), app->appendices, app->appendix_count);
    if (appendix_win_is_open(app->appendix_win)) {
        if (app->appendix_count == 0) { appendix_win_close(app->appendix_win); app->appendix_win = NULL; }
        else appendix_win_update(app->appendix_win, app->appendices, app->appendix_count, 0);
    }
}

void app_activate_session_index(AppState *app, int32_t idx, bool open_linked) {
    if (idx < 0 || idx >= app->session_count) return;
    ReadingSessionPlan *s = &app->sessions[idx];
    if (open_linked && s->file_path[0]) {
        if (GetFileAttributesW(s->file_path) != INVALID_FILE_ATTRIBUTES) {
            if (!app_has_doc(app) || _wcsicmp(pdf_engine_path(app->engine), s->file_path) != 0) {
                app_open_pdf_path(app, s->file_path);
            }
        }
    }
    app->active_session_idx = idx;
    app->session_running = true;
    app->unsaved_session_sec = 0;
    SetTimer(app->hwnd, IDT_SESSION_TICK, 1000, NULL);
    app_invalidate_statusbar(app);
    if (!app_has_doc(app)) app_invalidate_viewport(app);
}

void app_toggle_pause_session(AppState *app) {
    if (app->active_session_idx < 0) return;
    app->session_running = !app->session_running;
    if (app->session_running) {
        SetTimer(app->hwnd, IDT_SESSION_TICK, 1000, NULL);
    } else {
        KillTimer(app->hwnd, IDT_SESSION_TICK);
        app->unsaved_session_sec = 0;
        storage_save_sessions(app->sessions, app->session_count);
    }
    app_invalidate_statusbar(app);
    if (!app_has_doc(app)) app_invalidate_viewport(app);
}

void app_stop_active_session(AppState *app) {
    KillTimer(app->hwnd, IDT_SESSION_TICK);
    app->active_session_idx = -1;
    app->session_running = false;
    app->unsaved_session_sec = 0;
    storage_save_sessions(app->sessions, app->session_count);
    app_invalidate_statusbar(app);
    if (!app_has_doc(app)) app_invalidate_viewport(app);
}

void app_create_new_session(AppState *app, bool auto_start) {
    if (app->session_count >= NIRO_MAX_SESSIONS) return;
    ReadingSessionPlan plan;
    const wchar_t *sugg = app_has_doc(app) ? pdf_engine_path(app->engine) : NULL;
    if (!session_dialog_show(app->hwnd, NULL, sugg, &plan, app->theme, app->ui_font, app->dpi_scale))
        return;
    app->sessions[app->session_count] = plan;
    int32_t idx = app->session_count++;
    storage_save_sessions(app->sessions, app->session_count);
    if (auto_start) app_activate_session_index(app, idx, !app_has_doc(app));
    if (!app_has_doc(app)) app_invalidate_viewport(app);
}

void app_edit_session_index(AppState *app, int32_t idx) {
    if (idx < 0 || idx >= app->session_count) return;
    ReadingSessionPlan updated;
    if (!session_dialog_show(app->hwnd, &app->sessions[idx], NULL, &updated, app->theme, app->ui_font, app->dpi_scale))
        return;
    app->sessions[idx] = updated;
    storage_save_sessions(app->sessions, app->session_count);
    app_invalidate_statusbar(app);
    if (!app_has_doc(app)) app_invalidate_viewport(app);
}

void app_delete_session_index(AppState *app, int32_t idx) {
    if (idx < 0 || idx >= app->session_count) return;
    if (app->active_session_idx == idx) app_stop_active_session(app);
    else if (app->active_session_idx > idx) app->active_session_idx--;
    for (int32_t i = idx; i + 1 < app->session_count; i++) app->sessions[i] = app->sessions[i + 1];
    app->session_count--;
    storage_save_sessions(app->sessions, app->session_count);
    if (!app_has_doc(app)) app_invalidate_viewport(app);
}

void app_show_quick_sessions_menu(AppState *app) {
    if (app->session_count == 0) {
        app_create_new_session(app, true);
        return;
    }
    HMENU menu = CreatePopupMenu();
    for (int32_t i = 0; i < app->session_count; i++) {
        wchar_t dur[32], tgt[32], label[200];
        session_format_duration(session_effective_today_sec(&app->sessions[i]), dur, 32);
        session_format_target(app->sessions[i].target_minutes, tgt, 32);
        swprintf(label, 200, L"▶ %s (%s / %s)", app->sessions[i].name, dur, tgt);
        AppendMenuW(menu, MF_STRING, IDM_SESS_START_BASE + i, label);
    }
    AppendMenuW(menu, MF_SEPARATOR, 0, NULL);
    AppendMenuW(menu, MF_STRING, IDM_SESS_NEW, i18n_tr(STR_HOME_NEW_SESSION));
    POINT pt = { app->status_sess_rc.left, app->status_sess_rc.top };
    ClientToScreen(app->hwnd, &pt);
    TrackPopupMenu(menu, TPM_LEFTALIGN | TPM_BOTTOMALIGN, pt.x, pt.y, 0, app->hwnd, NULL);
    DestroyMenu(menu);
}

static void fill_home_view_data(const AppState *app, HomeViewData *d) {
    memset(d, 0, sizeof(*d));
    d->theme = app->theme;
    d->dpi_scale = app->dpi_scale;
    d->ui_font = app->ui_font;
    d->ui_font_bold = app->ui_font_bold;
    d->title_font = app->title_font;
    d->recent = app->recent;
    d->recent_count = app->recent_count;
    d->sessions = app->sessions;
    d->session_count = app->session_count;
    d->active_session_idx = app->active_session_idx;
    d->session_running = app->session_running;
    d->home_scroll_y = app->home_scroll_y;
    d->home_hover_kind = app->home_hover_kind;
    d->home_hover_idx = app->home_hover_idx;
    d->checking_update = app->checking_update;
    wcsncpy_s(d->available_update_tag, 32, app->available_update_tag, _TRUNCATE);
}

void app_show_settings_dialog(AppState *app) {
    AppSettings cur = { app->theme, app->default_view_mode, i18n_get_setting(),
                        app->auto_crop, app->smart_dark_mode, app->auto_check_updates };
    bool check_upd = false;
    if (settings_dialog_show(app->hwnd, &cur, app->available_update_tag, app->checking_update,
                             app->update_checked_once,
                             app->ui_font, app->dpi_scale, &check_upd)) {
        app_apply_settings(app, &cur);
        if (check_upd && !app->checking_update && !app->applying_update) {
            app->checking_update = true;
            app->silent_update_check = false;
            app_invalidate_viewport(app);
            updater_check_async(app->hwnd);
        }
    }
}

void app_home_hit_test(const AppState *app, int mx, int my, int *out_kind, int *out_idx) {
    RECT vr; app_get_viewport_rect(app, &vr);
    HomeViewData d;
    fill_home_view_data(app, &d);
    *out_kind = home_ui_hit_test(&d, vr, mx, my, out_idx);
}

void app_paint_home_screen(AppState *app, HDC hdc, RECT vr) {
    HomeViewData d;
    fill_home_view_data(app, &d);
    int ch = home_ui_paint(&d, hdc, vr);
    if (app->home_content_h != ch) {
        app->home_content_h = ch;
        app_update_scrollbars(app);
    }
}

bool app_handle_home_click(AppState *app, int mx, int my) {
    int kind = HOME_HIT_NONE, idx = -1;
    app_home_hit_test(app, mx, my, &kind, &idx);
    switch (kind) {
        case HOME_HIT_OPEN:
            app_prompt_open_pdf(app);
            return true;
        case HOME_HIT_CONTINUE:
            if (app->recent_count > 0) app_open_pdf_path(app, app->recent[0].file_path);
            return true;
        case HOME_HIT_SETTINGS:
            app_show_settings_dialog(app);
            return true;
        case HOME_HIT_LANG:
            app_toggle_language(app);
            return true;
        case HOME_HIT_ASSOC_PDF: {
            wchar_t msg[512] = {0};
            if (ui_register_pdf_association(msg, 512)) {
                wchar_t full[640];
                swprintf(full, 640, i18n_tr(STR_MSG_DEFAULT_APPS_Q), msg);
                if (MessageBoxW(app->hwnd, full, NIRO_APP_NAME, MB_YESNO | MB_ICONINFORMATION) == IDYES) {
                    ShellExecuteW(app->hwnd, L"open", L"ms-settings:defaultapps", NULL, NULL, SW_SHOWNORMAL);
                }
            } else {
                MessageBoxW(app->hwnd, msg, NIRO_APP_NAME, MB_OK | MB_ICONWARNING);
            }
            return true;
        }
        case HOME_HIT_UPDATE:
            if (!app->checking_update && !app->applying_update) {
                app->checking_update = true;
                app->silent_update_check = false;
                app_invalidate_viewport(app);
                updater_check_async(app->hwnd);
            }
            return true;
        case HOME_HIT_NEW_SESSION:
            app_create_new_session(app, false);
            return true;
        case HOME_HIT_SESS_PLAY:
            if (idx == app->active_session_idx) app_toggle_pause_session(app);
            else app_activate_session_index(app, idx, true);
            return true;
        case HOME_HIT_SESS_EDIT:
            app_edit_session_index(app, idx);
            return true;
        case HOME_HIT_SESS_DEL:
            app_delete_session_index(app, idx);
            return true;
        case HOME_HIT_CLEAR_HIST:
            if (MessageBoxW(app->hwnd, i18n_tr(STR_MSG_CLEAR_HIST_CONFIRM), NIRO_APP_NAME, MB_YESNO | MB_ICONQUESTION) == IDYES) {
                storage_clear_history();
                app_refresh_recent(app);
                app->home_scroll_y = 0;
                app_invalidate_viewport(app);
            }
            return true;
        case HOME_HIT_RECENT_DEL:
            if (idx >= 0 && idx < app->recent_count) {
                storage_remove_history(app->recent[idx].file_path);
                app_refresh_recent(app);
                app_invalidate_viewport(app);
            }
            return true;
        case HOME_HIT_RECENT_CARD:
            if (idx >= 0 && idx < app->recent_count) {
                if (GetFileAttributesW(app->recent[idx].file_path) != INVALID_FILE_ATTRIBUTES)
                    app_open_pdf_path(app, app->recent[idx].file_path);
                else
                    MessageBoxW(app->hwnd, i18n_tr(STR_MSG_FILE_MISSING), NIRO_APP_NAME, MB_OK | MB_ICONINFORMATION);
            }
            return true;
        default:
            return false;
    }
}

void app_paint_statusbar(AppState *app, HDC hdc) {
    int sth = app_status_h(app);
    if (sth <= 0) return;
    RECT rc; GetClientRect(app->hwnd, &rc);
    rc.top = rc.bottom - sth;
    ThemePalette pal = niro_get_palette(app->theme);

    HBRUSH bg = CreateSolidBrush(pal.surface_bg);
    FillRect(hdc, &rc, bg);
    DeleteObject(bg);

    HPEN pen = CreatePen(PS_SOLID, 1, pal.border_line);
    HPEN op = (HPEN)SelectObject(hdc, pen);
    MoveToEx(hdc, rc.left, rc.top, NULL); LineTo(hdc, rc.right, rc.top);
    SelectObject(hdc, op);
    DeleteObject(pen);

    /* Thin reading progress bar along top edge of status bar */
    if (app_has_doc(app) && app->viewport.page_count > 0) {
        double frac = (double)(app->current_page + 1) / (double)app->viewport.page_count;
        RECT pr = { rc.left, rc.top, rc.right, rc.top + app_spx(app, 2) };
        home_ui_draw_progress_bar(hdc, pr, frac, pal.border_line, pal.btn_active_border);
    }

    int left_start = rc.left + app_spx(app, 8);
    if (app_has_doc(app)) {
        /* Draw rounded input box around bottom-left page edit */
        RECT er;
        GetWindowRect(app->edit_page, &er);
        MapWindowPoints(HWND_DESKTOP, app->hwnd, (LPPOINT)&er, 2);
        RECT box = { er.left - app_spx(app, 3), er.top - app_spx(app, 2), er.right + app_spx(app, 3), er.bottom + app_spx(app, 2) };
        ui_draw_input_box(hdc, box, pal, GetFocus() == app->edit_page, app_spx(app, 5));

        RECT nr;
        GetWindowRect(app->btn_next_page, &nr);
        MapWindowPoints(HWND_DESKTOP, app->hwnd, (LPPOINT)&nr, 2);
        left_start = nr.right + app_spx(app, 12);

        HPEN spen = CreatePen(PS_SOLID, 1, pal.border_line);
        HPEN sop = (HPEN)SelectObject(hdc, spen);
        MoveToEx(hdc, nr.right + app_spx(app, 6), rc.top + app_spx(app, 6), NULL);
        LineTo(hdc, nr.right + app_spx(app, 6), rc.bottom - app_spx(app, 6));
        SelectObject(hdc, sop);
        DeleteObject(spen);
    }

    size_t ws_kb = 0, priv_kb = 0;
    niro_get_process_memory_kb(&ws_kb, &priv_kb);

    wchar_t status[320];
    if (app->status_override[0]) {
        swprintf(status, 320, L"%s  |  RAM: %.1f MB (Priv %.1f MB)",
                 app->status_override, (double)ws_kb / 1024.0, (double)priv_kb / 1024.0);
    } else if (app_has_doc(app)) {
        float dw = 0.0f, dh = 0.0f;
        viewport_get_page_display_size(&app->viewport, app->current_page, &dw, &dh);
        int mm_w = (int)lround((double)dw * 25.4 / 72.0);
        int mm_h = (int)lround((double)dh * 25.4 / 72.0);
        double pct = app->viewport.page_count > 0 ? ((double)(app->current_page + 1) * 100.0) / (double)app->viewport.page_count : 0.0;
        int rot = ((app->rotation_steps % 4) + 4) % 4 * 90;
        const wchar_t *mode_lbl = (app->view_mode == VIEW_SINGLE_PAGE) ? i18n_tr(STR_TB_SINGLE) :
            (app->view_mode == VIEW_TWO_PAGE ? i18n_tr(STR_TB_TWO_PAGE) : i18n_tr(STR_TB_CONTINUOUS));
        wchar_t crop_tag[32] = {0};
        if (app->auto_crop) swprintf(crop_tag, 32, L"  |  %s", i18n_tr(STR_STATUS_CROP_TAG));
        wchar_t search_tag[32] = {0};
        if (search_client_is_running(app->search)) swprintf(search_tag, 32, L"  |  %s", i18n_tr(STR_STATUS_SEARCHING));
        wchar_t lbl_tag[48] = {0};
        if (pdf_engine_format_page_label(app->engine, app->current_page, lbl_tag, 48)) {
            wchar_t tmp[48];
            swprintf_s(tmp, 48, L"[%s]  |  ", lbl_tag);
            memmove(lbl_tag, tmp, sizeof(lbl_tag));
        }
        if (rot != 0) {
            swprintf(status, 320,
                L"%s%d × %d mm  |  %.1f%%  |  %.0f%%  |  %d°  |  %s%s  |  RAM: %.1f MB (Priv %.1f MB)%s",
                lbl_tag, mm_w, mm_h, pct, app->zoom * 100.0, rot, mode_lbl, crop_tag,
                (double)ws_kb / 1024.0, (double)priv_kb / 1024.0, search_tag);
        } else {
            swprintf(status, 320,
                L"%s%d × %d mm  |  %.1f%%  |  %.0f%%  |  %s%s  |  RAM: %.1f MB (Priv %.1f MB)%s",
                lbl_tag, mm_w, mm_h, pct, app->zoom * 100.0, mode_lbl, crop_tag,
                (double)ws_kb / 1024.0, (double)priv_kb / 1024.0, search_tag);
        }
    } else {
        swprintf(status, 320,
            L"%s  |  RAM: %.1f MB (Priv %.1f MB)",
            i18n_tr(STR_STATUS_READY), (double)ws_kb / 1024.0, (double)priv_kb / 1024.0);
    }

    SetBkMode(hdc, TRANSPARENT);
    HFONT oldf = (HFONT)SelectObject(hdc, app->ui_font);

    /* Right-side session timer / quick-start controls */
    int right_edge = rc.right - app_spx(app, 8);
    memset(&app->status_sess_rc, 0, sizeof(RECT));
    memset(&app->status_pause_rc, 0, sizeof(RECT));
    memset(&app->status_stop_rc, 0, sizeof(RECT));
    int left_limit = rc.right;

    if (app->active_session_idx >= 0 && app->active_session_idx < app->session_count) {
        ReadingSessionPlan *s = &app->sessions[app->active_session_idx];
        wchar_t dur[32], tgt[32], ttxt[160];
        int32_t today_s = session_effective_today_sec(s);
        session_format_duration(today_s, dur, 32);
        session_format_target(s->target_minutes, tgt, 32);
        bool done = (today_s >= s->target_minutes * 60);
        swprintf(ttxt, 160, L"%s %s  %s / %s", done ? L"✓" : (app->session_running ? L"●" : L"⏸"), s->name, dur, tgt);

        SIZE sz = {0};
        GetTextExtentPoint32W(hdc, ttxt, (int)wcslen(ttxt), &sz);
        int bw = app_spx(app, 24);
        int pill_top = rc.top + app_spx(app, 4);
        int pill_bot = rc.bottom - app_spx(app, 4);
        app->status_stop_rc  = (RECT){ right_edge - bw, pill_top, right_edge, pill_bot };
        right_edge -= (bw + app_spx(app, 3));
        app->status_pause_rc = (RECT){ right_edge - bw, pill_top, right_edge, pill_bot };
        right_edge -= (bw + app_spx(app, 5));
        app->status_sess_rc  = (RECT){ right_edge - sz.cx - app_spx(app, 14), pill_top, right_edge, pill_bot };
        left_limit = app->status_sess_rc.left - app_spx(app, 10);

        draw_round_rect(hdc, app->status_sess_rc, app_spx(app, 6), pal.btn_active_bg, pal.btn_active_border);
        SetTextColor(hdc, pal.btn_active_fg);
        DrawTextW(hdc, ttxt, -1, &app->status_sess_rc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        draw_round_rect(hdc, app->status_pause_rc, app_spx(app, 5), pal.card_bg, pal.border_line);
        SetTextColor(hdc, pal.text_primary);
        DrawTextW(hdc, app->session_running ? L"⏸" : L"▶", -1, &app->status_pause_rc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        draw_round_rect(hdc, app->status_stop_rc, app_spx(app, 5), pal.card_bg, pal.border_line);
        DrawTextW(hdc, L"■", -1, &app->status_stop_rc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    } else {
        int bw = app_spx(app, 86);
        app->status_sess_rc = (RECT){ right_edge - bw, rc.top + app_spx(app, 4), right_edge, rc.bottom - app_spx(app, 4) };
        left_limit = app->status_sess_rc.left - app_spx(app, 10);
        draw_round_rect(hdc, app->status_sess_rc, app_spx(app, 6), pal.card_bg, pal.border_line);
        SetTextColor(hdc, pal.text_primary);
        DrawTextW(hdc, i18n_tr(STR_STATUS_SESSIONS), -1, &app->status_sess_rc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    }

    RECT tr = { left_start, rc.top + app_spx(app, 2), left_limit, rc.bottom };
    SetTextColor(hdc, pal.text_secondary);
    DrawTextW(hdc, status, -1, &tr, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
    SelectObject(hdc, oldf);
}

void app_draw_owner_button(AppState *app, const DRAWITEMSTRUCT *dis) {
    ThemePalette pal = niro_get_palette(app->theme);
    int id = (int)dis->CtlID;
    bool disabled = (dis->itemState & ODS_DISABLED) != 0;
    bool pressed  = (dis->itemState & ODS_SELECTED) != 0;
    bool hovered  = ui_is_button_hovered(dis->hwndItem);

    bool active =
        (id == IDC_BTN_SIDEBAR && app_has_doc(app) && sidebar_is_visible(app->sidebar)) ||
        (id == IDC_BTN_FIT_WIDTH && app_has_doc(app) && app->zoom_mode == ZOOM_FIT_WIDTH) ||
        (id == IDC_BTN_FIT_PAGE && app_has_doc(app) && app->zoom_mode == ZOOM_FIT_PAGE) ||
        (id == IDC_BTN_VIEW_MODE && app_has_doc(app) && app->view_mode != VIEW_SINGLE_PAGE) ||
        (id == IDC_BTN_SEARCH && app->search_bar_visible);

    wchar_t text[64] = {0};
    GetWindowTextW(dis->hwndItem, text, 64);
    ui_draw_styled_button(dis->hDC, dis->rcItem, text, app->ui_font, pal, pal.surface_bg,
                          hovered, pressed, active, disabled, false, app_spx(app, 6));
}

HWND app_make_btn(HWND parent, const wchar_t *text, int id) {
    HWND b = CreateWindowW(L"BUTTON", text, WS_CHILD | WS_VISIBLE | BS_OWNERDRAW, 0, 0, 10, 10, parent, (HMENU)(INT_PTR)id, NULL, NULL);
    ui_subclass_hover_button(b);
    return b;
}

void app_show_page_context_menu(AppState *app, int screen_x, int screen_y) {
    if (!app_has_doc(app)) return;
    HMENU menu = CreatePopupMenu();
    if (app->sel.char_count > 0) {
        AppendMenuW(menu, MF_STRING, IDM_COPY_TEXT, i18n_tr(STR_CTX_COPY));
        AppendMenuW(menu, MF_STRING, IDM_NOTE_ADD, i18n_tr(STR_CTX_ADD_NOTE));
        AppendMenuW(menu, MF_SEPARATOR, 0, NULL);
    }
    bool page_has_notes = false;
    for (int32_t i = 0; i < app->note_count; i++) {
        if (app->notes && app->notes[i].page_index == app->current_page) { page_has_notes = true; break; }
    }
    if (page_has_notes) {
        AppendMenuW(menu, MF_STRING, IDM_NOTE_CLEAR_PAGE, i18n_tr(STR_CTX_CLEAR_PAGE_NOTES));
        AppendMenuW(menu, MF_SEPARATOR, 0, NULL);
    }
    AppendMenuW(menu, MF_STRING, IDM_PRINT, i18n_tr(STR_CTX_PRINT));
    AppendMenuW(menu, MF_STRING, IDM_SNAPSHOT, i18n_tr(STR_CTX_SNAPSHOT));
    AppendMenuW(menu, MF_STRING, IDM_SEARCH_ALL_TABS, i18n_tr(STR_CTX_SEARCH_ALL_TABS));
    AppendMenuW(menu, MF_STRING, IDM_REVEAL_FILE, i18n_tr(STR_CTX_REVEAL_FILE));
    if (app->note_count > 0) AppendMenuW(menu, MF_STRING, IDM_NOTES_EXP_JSON, i18n_tr(STR_CTX_NOTES_EXPORT_JSON));
    AppendMenuW(menu, MF_STRING, IDM_NOTES_IMP_JSON, i18n_tr(STR_CTX_NOTES_IMPORT_JSON));
    if (pdf_engine_has_sig(app->engine)) {
        AppendMenuW(menu, MF_STRING, IDM_VERIFY_SIG, i18n_tr(STR_CTX_VERIFY_SIG));
    }
    AppendMenuW(menu, MF_SEPARATOR, 0, NULL);
    wchar_t mark_lbl[128];
    swprintf(mark_lbl, 128, i18n_tr(STR_CTX_AP_MARK_FMT), app->current_page + 1);
    AppendMenuW(menu, MF_STRING, IDM_AP_MARK, mark_lbl);
    if (app->appendix_count == 1) {
        wchar_t lbl[160];
        swprintf(lbl, 160, i18n_tr(STR_CTX_AP_OPEN_ONE_FMT), app->appendices[0].name, app->appendices[0].start_page_index + 1);
        AppendMenuW(menu, MF_STRING, IDM_AP_OPEN_BASE, lbl);
        AppendMenuW(menu, MF_STRING, IDM_AP_DEL_BASE, i18n_tr(STR_CTX_AP_DEL_ONE));
    } else if (app->appendix_count > 1) {
        HMENU open_sub = CreatePopupMenu();
        HMENU del_sub  = CreatePopupMenu();
        for (int32_t i = 0; i < app->appendix_count; i++) {
            wchar_t lbl[160];
            swprintf(lbl, 160, L"%s (Pág. %d)", app->appendices[i].name, app->appendices[i].start_page_index + 1);
            AppendMenuW(open_sub, MF_STRING, IDM_AP_OPEN_BASE + i, lbl);
            AppendMenuW(del_sub, MF_STRING, IDM_AP_DEL_BASE + i, lbl);
        }
        AppendMenuW(menu, MF_POPUP, (UINT_PTR)open_sub, i18n_tr(STR_CTX_AP_OPEN_MENU));
        AppendMenuW(menu, MF_POPUP, (UINT_PTR)del_sub, i18n_tr(STR_CTX_AP_DEL_MENU));
    }
    AppendMenuW(menu, MF_SEPARATOR, 0, NULL);
    AppendMenuW(menu, MF_STRING | (app->view_mode == VIEW_SINGLE_PAGE ? MF_CHECKED : 0), IDM_MODE_SINGLE, i18n_tr(STR_CTX_MODE_SINGLE));
    AppendMenuW(menu, MF_STRING | (app->view_mode == VIEW_TWO_PAGE ? MF_CHECKED : 0), IDM_MODE_TWO_PAGE, i18n_tr(STR_CTX_MODE_TWO_PAGE));
    AppendMenuW(menu, MF_STRING | (app->view_mode == VIEW_CONTINUOUS ? MF_CHECKED : 0), IDM_MODE_CONT, i18n_tr(STR_CTX_MODE_CONT));
    AppendMenuW(menu, MF_SEPARATOR, 0, NULL);
    AppendMenuW(menu, MF_STRING | (app->auto_crop ? MF_CHECKED : 0), IDM_AUTO_CROP, i18n_tr(STR_CTX_AUTO_CROP));
    AppendMenuW(menu, MF_STRING | (app->smart_dark_mode ? MF_CHECKED : 0), IDM_SMART_DARK, i18n_tr(STR_CTX_SMART_DARK));
    AppendMenuW(menu, MF_SEPARATOR, 0, NULL);
    AppendMenuW(menu, MF_STRING | (app->zoom_mode == ZOOM_FIT_WIDTH ? MF_CHECKED : 0), IDM_FIT_WIDTH, i18n_tr(STR_CTX_FIT_WIDTH));
    AppendMenuW(menu, MF_STRING | (app->zoom_mode == ZOOM_FIT_PAGE ? MF_CHECKED : 0), IDM_FIT_PAGE, i18n_tr(STR_CTX_FIT_PAGE));
    AppendMenuW(menu, MF_SEPARATOR, 0, NULL);
    AppendMenuW(menu, MF_STRING, IDM_ROT_LEFT, i18n_tr(STR_CTX_ROT_LEFT));
    AppendMenuW(menu, MF_STRING, IDM_ROT_RIGHT, i18n_tr(STR_CTX_ROT_RIGHT));
    AppendMenuW(menu, MF_SEPARATOR, 0, NULL);
    AppendMenuW(menu, MF_STRING, IDM_SETTINGS, i18n_tr(STR_CTX_SETTINGS));

    TrackPopupMenu(menu, TPM_RIGHTBUTTON, screen_x, screen_y, 0, app->hwnd, NULL);
    DestroyMenu(menu);
}

