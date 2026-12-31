#include "home_ui.h"
#include "ui_chrome.h"
#include "updater.h"
#include "i18n.h"

typedef struct HomeLayout {
    RECT card_welcome;
    RECT btn_open;
    RECT btn_continue;
    RECT btn_settings;
    RECT btn_assoc_pdf;
    RECT btn_update;

    RECT card_sessions;
    RECT btn_new_session;
    RECT sess_row[NIRO_MAX_SESSIONS];
    RECT sess_play[NIRO_MAX_SESSIONS];
    RECT sess_edit[NIRO_MAX_SESSIONS];
    RECT sess_del[NIRO_MAX_SESSIONS];

    RECT card_recent;
    RECT btn_clear_hist;
    RECT rec_row[NIRO_MAX_HISTORY];
    RECT rec_del[NIRO_MAX_HISTORY];

    int content_h;
} HomeLayout;

static int hpx(const HomeViewData *d, int logical) {
    return (int)lround((double)logical * d->dpi_scale);
}

void home_ui_draw_progress_bar(HDC hdc, RECT bar_rc, double frac, COLORREF track_col, COLORREF fill_col) {
    if (frac < 0.0) frac = 0.0;
    if (frac > 1.0) frac = 1.0;
    HBRUSH tb = CreateSolidBrush(track_col);
    FillRect(hdc, &bar_rc, tb);
    DeleteObject(tb);
    int fw = (int)lround((double)(bar_rc.right - bar_rc.left) * frac);
    if (fw > 0) {
        RECT f = { bar_rc.left, bar_rc.top, bar_rc.left + fw, bar_rc.bottom };
        HBRUSH fb = CreateSolidBrush(fill_col);
        FillRect(hdc, &f, fb);
        DeleteObject(fb);
    }
}

static void compute_home_layout(const HomeViewData *d, RECT vr, HomeLayout *hl) {
    memset(hl, 0, sizeof(*hl));
    int vw = vr.right - vr.left;
    int cw = hpx(d, 740);
    if (cw > vw - hpx(d, 48)) cw = vw - hpx(d, 48);
    if (cw < hpx(d, 360)) cw = hpx(d, 360);
    int cx = vr.left + (vw - cw) / 2;
    int pad = hpx(d, 20);
    int y = vr.top + hpx(d, 24) - d->home_scroll_y;
    int y0 = y;

    /* 1. Welcome Card */
    int w_h = hpx(d, 128);
    hl->card_welcome  = (RECT){ cx, y, cx + cw, y + w_h };
    hl->btn_update    = (RECT){ cx + cw - pad - hpx(d, 154), y + pad, cx + cw - pad, y + pad + hpx(d, 28) };
    hl->btn_assoc_pdf = (RECT){ hl->btn_update.left - hpx(d, 8) - hpx(d, 102), y + pad, hl->btn_update.left - hpx(d, 8), y + pad + hpx(d, 28) };
    hl->btn_settings  = (RECT){ hl->btn_assoc_pdf.left - hpx(d, 8) - hpx(d, 106), y + pad, hl->btn_assoc_pdf.left - hpx(d, 8), y + pad + hpx(d, 28) };

    int by = y + hpx(d, 76);
    hl->btn_open = (RECT){ cx + pad, by, cx + pad + hpx(d, 158), by + hpx(d, 34) };
    if (d->recent_count > 0) {
        hl->btn_continue = (RECT){ cx + pad + hpx(d, 170), by, cx + cw - pad, by + hpx(d, 34) };
    }
    y += w_h + hpx(d, 16);

    /* 2. Reading Sessions Card */
    int s_top = y;
    int s_hdr_h = hpx(d, 44);
    int s_row_h = hpx(d, 68);
    int s_body_h = (d->session_count == 0) ? hpx(d, 50) : (d->session_count * s_row_h + (d->session_count - 1) * hpx(d, 8));
    int s_h = s_hdr_h + s_body_h + pad;
    hl->card_sessions = (RECT){ cx, s_top, cx + cw, s_top + s_h };
    hl->btn_new_session = (RECT){ cx + cw - pad - hpx(d, 120), s_top + hpx(d, 12), cx + cw - pad, s_top + hpx(d, 38) };

    int sy = s_top + s_hdr_h + hpx(d, 4);
    for (int32_t i = 0; i < d->session_count; i++) {
        RECT r = { cx + pad, sy, cx + cw - pad, sy + s_row_h };
        hl->sess_row[i] = r;
        int bcy = r.top + (s_row_h - hpx(d, 28)) / 2;
        hl->sess_del[i]  = (RECT){ r.right - hpx(d, 36),  bcy, r.right - hpx(d, 8),   bcy + hpx(d, 28) };
        hl->sess_edit[i] = (RECT){ r.right - hpx(d, 68),  bcy, r.right - hpx(d, 40),  bcy + hpx(d, 28) };
        hl->sess_play[i] = (RECT){ r.right - hpx(d, 140), bcy, r.right - hpx(d, 72),  bcy + hpx(d, 28) };
        sy += s_row_h + hpx(d, 8);
    }
    y += s_h + hpx(d, 16);

    /* 3. Recent Documents Card */
    int r_top = y;
    int r_hdr_h = hpx(d, 44);
    int r_row_h = hpx(d, 62);
    int r_body_h = (d->recent_count == 0) ? hpx(d, 50) : (d->recent_count * r_row_h + (d->recent_count - 1) * hpx(d, 8));
    int r_h = r_hdr_h + r_body_h + pad;
    hl->card_recent = (RECT){ cx, r_top, cx + cw, r_top + r_h };
    if (d->recent_count > 0) {
        hl->btn_clear_hist = (RECT){ cx + cw - pad - hpx(d, 124), r_top + hpx(d, 12), cx + cw - pad, r_top + hpx(d, 38) };
    }

    int ry = r_top + r_hdr_h + hpx(d, 4);
    for (int32_t i = 0; i < d->recent_count; i++) {
        RECT r = { cx + pad, ry, cx + cw - pad, ry + r_row_h };
        hl->rec_row[i] = r;
        hl->rec_del[i] = (RECT){ r.right - hpx(d, 34), r.top + hpx(d, 10), r.right - hpx(d, 10), r.top + hpx(d, 34) };
        ry += r_row_h + hpx(d, 8);
    }
    y += r_h + hpx(d, 28);

    hl->content_h = (y - y0) + hpx(d, 24);
}

int home_ui_hit_test(const HomeViewData *data, RECT vp_rect, int mx, int my, int *out_idx) {
    if (out_idx) *out_idx = -1;
    POINT screen_pt = { mx, my };
    if (!PtInRect(&vp_rect, screen_pt)) return HOME_HIT_NONE;

    RECT local_vr = { 0, 0, vp_rect.right - vp_rect.left, vp_rect.bottom - vp_rect.top };
    POINT pt = { mx - vp_rect.left, my - vp_rect.top };
    HomeLayout hl;
    compute_home_layout(data, local_vr, &hl);

    if (PtInRect(&hl.btn_open, pt))      return HOME_HIT_OPEN;
    if (data->recent_count > 0 && PtInRect(&hl.btn_continue, pt)) return HOME_HIT_CONTINUE;
    if (PtInRect(&hl.btn_settings, pt))  return HOME_HIT_SETTINGS;
    if (PtInRect(&hl.btn_assoc_pdf, pt)) return HOME_HIT_ASSOC_PDF;
    if (PtInRect(&hl.btn_update, pt))    return HOME_HIT_UPDATE;
    if (PtInRect(&hl.btn_new_session, pt)) return HOME_HIT_NEW_SESSION;
    if (data->recent_count > 0 && PtInRect(&hl.btn_clear_hist, pt)) return HOME_HIT_CLEAR_HIST;

    for (int32_t i = 0; i < data->session_count; i++) {
        if (PtInRect(&hl.sess_del[i], pt))  { if (out_idx) *out_idx = i; return HOME_HIT_SESS_DEL; }
        if (PtInRect(&hl.sess_edit[i], pt)) { if (out_idx) *out_idx = i; return HOME_HIT_SESS_EDIT; }
        if (PtInRect(&hl.sess_play[i], pt)) { if (out_idx) *out_idx = i; return HOME_HIT_SESS_PLAY; }
    }
    for (int32_t i = 0; i < data->recent_count; i++) {
        if (PtInRect(&hl.rec_del[i], pt)) { if (out_idx) *out_idx = i; return HOME_HIT_RECENT_DEL; }
        if (PtInRect(&hl.rec_row[i], pt)) { if (out_idx) *out_idx = i; return HOME_HIT_RECENT_CARD; }
    }
    return HOME_HIT_NONE;
}

int home_ui_paint(const HomeViewData *d, HDC hdc, RECT vr) {
    ThemePalette pal = niro_get_palette(d->theme);
    HBRUSH bg = CreateSolidBrush(pal.viewport_bg);
    FillRect(hdc, &vr, bg);
    DeleteObject(bg);

    HomeLayout hl;
    compute_home_layout(d, vr, &hl);

    int saved_dc = SaveDC(hdc);
    IntersectClipRect(hdc, vr.left, vr.top, vr.right, vr.bottom);
    SetBkMode(hdc, TRANSPARENT);
    int pad = hpx(d, 20);
    HFONT oldf = (HFONT)SelectObject(hdc, d->ui_font);

    /* 1. Welcome Card */
    ui_draw_round_rect(hdc, hl.card_welcome, hpx(d, 10), pal.card_bg, pal.border_line);
    SelectObject(hdc, d->title_font);
    RECT trc = { hl.card_welcome.left + pad, hl.card_welcome.top + hpx(d, 14), hl.btn_settings.left - hpx(d, 12), hl.card_welcome.top + hpx(d, 48) };
    SetTextColor(hdc, pal.text_primary);
    DrawTextW(hdc, L"Niro", -1, &trc, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

    SelectObject(hdc, d->ui_font);
    RECT sub = { hl.card_welcome.left + pad, hl.card_welcome.top + hpx(d, 46), hl.btn_settings.left - hpx(d, 12), hl.card_welcome.top + hpx(d, 68) };
    SetTextColor(hdc, pal.text_secondary);
    wchar_t sub_txt[128];
    if (d->available_update_tag[0])
        swprintf_s(sub_txt, 128, i18n_tr(STR_HOME_SUBTITLE_UPDATE_FMT), NIRO_VERSION_STR, d->available_update_tag);
    else
        swprintf_s(sub_txt, 128, i18n_tr(STR_HOME_SUBTITLE), NIRO_VERSION_STR);
    DrawTextW(hdc, sub_txt, -1, &sub, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);

    /* Settings button */
    bool sh_btn = (d->home_hover_kind == HOME_HIT_SETTINGS);
    ui_draw_round_rect(hdc, hl.btn_settings, hpx(d, 6), sh_btn ? pal.btn_hover : pal.surface_bg, sh_btn ? pal.btn_active_border : pal.border_line);
    SetTextColor(hdc, pal.text_primary);
    DrawTextW(hdc, i18n_tr(STR_HOME_SETTINGS_BTN), -1, &hl.btn_settings, DT_CENTER | DT_VCENTER | DT_SINGLELINE);

    /* Associate .pdf button */
    bool ah = (d->home_hover_kind == HOME_HIT_ASSOC_PDF);
    ui_draw_round_rect(hdc, hl.btn_assoc_pdf, hpx(d, 6), ah ? pal.btn_hover : pal.surface_bg, ah ? pal.btn_active_border : pal.border_line);
    SetTextColor(hdc, pal.text_primary);
    DrawTextW(hdc, i18n_tr(STR_HOME_ASSOC_PDF), -1, &hl.btn_assoc_pdf, DT_CENTER | DT_VCENTER | DT_SINGLELINE);

    /* Update button */
    bool uh = (d->home_hover_kind == HOME_HIT_UPDATE);
    ui_draw_round_rect(hdc, hl.btn_update, hpx(d, 6), uh ? pal.btn_hover : pal.surface_bg, uh ? pal.btn_active_border : pal.border_line);
    SetTextColor(hdc, pal.text_primary);
    DrawTextW(hdc, d->checking_update ? i18n_tr(STR_HOME_CHECKING) : i18n_tr(STR_HOME_CHECK_UPDATE), -1, &hl.btn_update, DT_CENTER | DT_VCENTER | DT_SINGLELINE);

    /* Primary action buttons */
    bool oh = (d->home_hover_kind == HOME_HIT_OPEN);
    ui_draw_round_rect(hdc, hl.btn_open, hpx(d, 6), oh ? pal.btn_hover : pal.btn_active_bg, pal.btn_active_border);
    SetTextColor(hdc, pal.btn_active_fg);
    SelectObject(hdc, d->ui_font_bold);
    DrawTextW(hdc, i18n_tr(STR_HOME_OPEN_BTN), -1, &hl.btn_open, DT_CENTER | DT_VCENTER | DT_SINGLELINE);

    if (d->recent_count > 0) {
        const HistoryEntry *top = &d->recent[0];
        bool ch = (d->home_hover_kind == HOME_HIT_CONTINUE);
        ui_draw_round_rect(hdc, hl.btn_continue, hpx(d, 6), ch ? pal.btn_hover : pal.surface_bg, ch ? pal.btn_active_border : pal.border_line);
        SetTextColor(hdc, pal.text_primary);
        const wchar_t *fn = wcsrchr(top->file_path, L'\\');
        fn = fn ? fn + 1 : top->file_path;
        int pct = (top->page_count > 0) ? (int)lround(((double)(top->last_page_index + 1) * 100.0) / (double)top->page_count) : 0;
        if (pct > 100) pct = 100;
        wchar_t label[MAX_PATH + 64];
        swprintf(label, MAX_PATH + 64, i18n_tr(STR_HOME_CONTINUE_FMT), fn, top->last_page_index + 1, top->page_count, pct);
        RECT ctxt = { hl.btn_continue.left + hpx(d, 12), hl.btn_continue.top, hl.btn_continue.right - hpx(d, 12), hl.btn_continue.bottom };
        SelectObject(hdc, d->ui_font);
        DrawTextW(hdc, label, -1, &ctxt, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
    }

    /* 2. Reading Sessions Card */
    ui_draw_round_rect(hdc, hl.card_sessions, hpx(d, 10), pal.card_bg, pal.border_line);
    SelectObject(hdc, d->ui_font_bold);
    RECT sh = { hl.card_sessions.left + pad, hl.card_sessions.top + hpx(d, 12), hl.btn_new_session.left - hpx(d, 10), hl.card_sessions.top + hpx(d, 38) };
    SetTextColor(hdc, pal.text_primary);
    DrawTextW(hdc, i18n_tr(STR_HOME_SESSIONS_TITLE), -1, &sh, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

    bool nsh = (d->home_hover_kind == HOME_HIT_NEW_SESSION);
    ui_draw_round_rect(hdc, hl.btn_new_session, hpx(d, 6), nsh ? pal.btn_hover : pal.btn_active_bg, pal.btn_active_border);
    SetTextColor(hdc, pal.btn_active_fg);
    SelectObject(hdc, d->ui_font);
    DrawTextW(hdc, i18n_tr(STR_HOME_NEW_SESSION), -1, &hl.btn_new_session, DT_CENTER | DT_VCENTER | DT_SINGLELINE);

    if (d->session_count == 0) {
        RECT emp = { hl.card_sessions.left + pad, hl.card_sessions.top + hpx(d, 48), hl.card_sessions.right - pad, hl.card_sessions.bottom - pad };
        ui_draw_round_rect(hdc, emp, hpx(d, 6), pal.surface_bg, pal.border_line);
        SetTextColor(hdc, pal.text_secondary);
        DrawTextW(hdc, i18n_tr(STR_HOME_NO_SESSIONS), -1, &emp, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    } else {
        for (int32_t i = 0; i < d->session_count; i++) {
            const ReadingSessionPlan *s = &d->sessions[i];
            RECT r = hl.sess_row[i];
            bool act = (i == d->active_session_idx);
            int32_t today_s = session_effective_today_sec(s);
            bool done = (today_s >= s->target_minutes * 60);
            ui_draw_round_rect(hdc, r, hpx(d, 8), pal.surface_bg, act ? pal.btn_active_border : pal.border_line);

            int text_right = hl.sess_play[i].left - hpx(d, 12);
            SelectObject(hdc, d->ui_font_bold);
            const wchar_t *badge = done ? i18n_tr(STR_HOME_SESS_DONE) : (act ? (d->session_running ? i18n_tr(STR_HOME_SESS_RUNNING) : i18n_tr(STR_HOME_SESS_PAUSED)) : L"");
            int badge_w = badge[0] ? hpx(d, 96) : 0;
            RECT snrc = { r.left + hpx(d, 12), r.top + hpx(d, 8), text_right - badge_w, r.top + hpx(d, 26) };
            SetTextColor(hdc, pal.text_primary);
            DrawTextW(hdc, s->name, -1, &snrc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);

            if (badge[0]) {
                RECT brc = { text_right - badge_w + hpx(d, 6), r.top + hpx(d, 9), text_right, r.top + hpx(d, 25) };
                ui_draw_round_rect(hdc, brc, hpx(d, 6), pal.btn_active_bg, pal.btn_active_border);
                SelectObject(hdc, d->ui_font);
                SetTextColor(hdc, pal.btn_active_fg);
                DrawTextW(hdc, badge, -1, &brc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
            }

            SelectObject(hdc, d->ui_font);
            const wchar_t *fn = s->file_path[0] ? wcsrchr(s->file_path, L'\\') : NULL;
            const wchar_t *pdf_lbl = s->file_path[0] ? (fn ? fn + 1 : s->file_path) : i18n_tr(STR_HOME_SESS_ANY_PDF);
            wchar_t dur[32], tgt[32], tot[32], line2[256];
            session_format_duration(today_s, dur, 32);
            session_format_target(s->target_minutes, tgt, 32);
            if (s->total_seconds > 0) {
                session_format_duration(s->total_seconds, tot, 32);
                swprintf(line2, 256, i18n_tr(STR_HOME_SESS_PROG_FMT), pdf_lbl, dur, tgt, tot);
            } else {
                swprintf(line2, 256, i18n_tr(STR_HOME_SESS_PROG_EMPTY_FMT), pdf_lbl, dur, tgt);
            }
            RECT s2rc = { r.left + hpx(d, 12), r.top + hpx(d, 28), text_right, r.top + hpx(d, 48) };
            SetTextColor(hdc, pal.text_secondary);
            DrawTextW(hdc, line2, -1, &s2rc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);

            RECT pb = { r.left + hpx(d, 12), r.bottom - hpx(d, 11), text_right, r.bottom - hpx(d, 6) };
            double frac = (double)today_s / fmax(1.0, (double)s->target_minutes * 60.0);
            home_ui_draw_progress_bar(hdc, pb, frac, pal.border_line, pal.btn_active_border);

            bool ph = (d->home_hover_kind == HOME_HIT_SESS_PLAY && d->home_hover_idx == i);
            bool eh = (d->home_hover_kind == HOME_HIT_SESS_EDIT && d->home_hover_idx == i);
            bool dh = (d->home_hover_kind == HOME_HIT_SESS_DEL  && d->home_hover_idx == i);
            ui_draw_round_rect(hdc, hl.sess_play[i], hpx(d, 5), (act && d->session_running) ? pal.btn_active_bg : (ph ? pal.btn_hover : pal.card_bg), (act || ph) ? pal.btn_active_border : pal.border_line);
            SetTextColor(hdc, (act && d->session_running) ? pal.btn_active_fg : pal.text_primary);
            DrawTextW(hdc, (act && d->session_running) ? i18n_tr(STR_HOME_BTN_PAUSE) : i18n_tr(STR_HOME_BTN_START), -1, &hl.sess_play[i], DT_CENTER | DT_VCENTER | DT_SINGLELINE);
            ui_draw_round_rect(hdc, hl.sess_edit[i], hpx(d, 5), eh ? pal.btn_hover : pal.card_bg, eh ? pal.btn_active_border : pal.border_line);
            SetTextColor(hdc, pal.text_primary);
            DrawTextW(hdc, L"✎", -1, &hl.sess_edit[i], DT_CENTER | DT_VCENTER | DT_SINGLELINE);
            ui_draw_round_rect(hdc, hl.sess_del[i], hpx(d, 5), dh ? pal.btn_hover : pal.card_bg, dh ? pal.btn_active_border : pal.border_line);
            DrawTextW(hdc, L"✕", -1, &hl.sess_del[i], DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        }
    }

    /* 3. Recent Documents Card */
    ui_draw_round_rect(hdc, hl.card_recent, hpx(d, 10), pal.card_bg, pal.border_line);
    SelectObject(hdc, d->ui_font_bold);
    RECT rh = { hl.card_recent.left + pad, hl.card_recent.top + hpx(d, 12), hl.card_recent.right - pad - hpx(d, 130), hl.card_recent.top + hpx(d, 38) };
    SetTextColor(hdc, pal.text_primary);
    DrawTextW(hdc, i18n_tr(STR_HOME_RECENT_TITLE), -1, &rh, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

    if (d->recent_count > 0) {
        bool ch = (d->home_hover_kind == HOME_HIT_CLEAR_HIST);
        ui_draw_round_rect(hdc, hl.btn_clear_hist, hpx(d, 6), ch ? pal.btn_hover : pal.surface_bg, ch ? pal.btn_active_border : pal.border_line);
        SelectObject(hdc, d->ui_font);
        SetTextColor(hdc, pal.text_secondary);
        DrawTextW(hdc, i18n_tr(STR_HOME_CLEAR_HISTORY), -1, &hl.btn_clear_hist, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    }

    if (d->recent_count == 0) {
        RECT emp = { hl.card_recent.left + pad, hl.card_recent.top + hpx(d, 48), hl.card_recent.right - pad, hl.card_recent.bottom - pad };
        ui_draw_round_rect(hdc, emp, hpx(d, 6), pal.surface_bg, pal.border_line);
        SelectObject(hdc, d->ui_font);
        SetTextColor(hdc, pal.text_secondary);
        DrawTextW(hdc, i18n_tr(STR_HOME_NO_RECENT), -1, &emp, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    } else {
        for (int32_t i = 0; i < d->recent_count; i++) {
            const HistoryEntry *e = &d->recent[i];
            RECT r = hl.rec_row[i];
            bool rhov = (d->home_hover_kind == HOME_HIT_RECENT_CARD && d->home_hover_idx == i);
            bool dhov = (d->home_hover_kind == HOME_HIT_RECENT_DEL  && d->home_hover_idx == i);
            ui_draw_round_rect(hdc, r, hpx(d, 8), rhov ? pal.btn_hover : pal.surface_bg, (rhov || dhov) ? pal.btn_active_border : pal.border_line);

            const wchar_t *sep = wcsrchr(e->file_path, L'\\');
            const wchar_t *fn = sep ? sep + 1 : e->file_path;
            wchar_t dir_only[MAX_PATH * 2] = {0};
            if (sep && sep > e->file_path) {
                size_t dl = (size_t)(sep - e->file_path);
                if (dl >= MAX_PATH * 2) dl = MAX_PATH * 2 - 1;
                wcsncpy_s(dir_only, MAX_PATH * 2, e->file_path, dl);
            }

            double frac = (e->page_count > 0) ? ((double)(e->last_page_index + 1) / (double)e->page_count) : 0.0;
            if (frac > 1.0) frac = 1.0;
            int pct = (int)lround(frac * 100.0);

            wchar_t pill[64];
            swprintf(pill, 64, i18n_tr(STR_HOME_PAGE_PILL_FMT), e->last_page_index + 1, e->page_count, pct);
            SelectObject(hdc, d->ui_font);
            SIZE psz = {0};
            GetTextExtentPoint32W(hdc, pill, (int)wcslen(pill), &psz);
            int pill_w = psz.cx + hpx(d, 16);
            RECT pill_rc = { hl.rec_del[i].left - hpx(d, 8) - pill_w, r.top + hpx(d, 10), hl.rec_del[i].left - hpx(d, 8), r.top + hpx(d, 30) };
            ui_draw_round_rect(hdc, pill_rc, hpx(d, 6), pal.btn_active_bg, pal.btn_active_border);
            SetTextColor(hdc, pal.btn_active_fg);
            DrawTextW(hdc, pill, -1, &pill_rc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);

            SelectObject(hdc, d->ui_font_bold);
            RECT nrc = { r.left + hpx(d, 12), r.top + hpx(d, 8), pill_rc.left - hpx(d, 10), r.top + hpx(d, 28) };
            SetTextColor(hdc, pal.text_primary);
            DrawTextW(hdc, fn, -1, &nrc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);

            SelectObject(hdc, d->ui_font);
            wchar_t rel[64] = {0};
            storage_format_relative_utc(e->last_opened_utc, rel, 64);
            int rel_w = rel[0] ? hpx(d, 106) : 0;
            if (rel[0]) {
                RECT tr = { hl.rec_del[i].left - hpx(d, 8) - rel_w, r.top + hpx(d, 30), hl.rec_del[i].left - hpx(d, 8), r.top + hpx(d, 48) };
                SetTextColor(hdc, pal.text_secondary);
                DrawTextW(hdc, rel, -1, &tr, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
            }

            RECT drc = { r.left + hpx(d, 12), r.top + hpx(d, 30), hl.rec_del[i].left - hpx(d, 14) - rel_w, r.top + hpx(d, 48) };
            SetTextColor(hdc, pal.text_secondary);
            DrawTextW(hdc, dir_only[0] ? dir_only : e->file_path, -1, &drc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);

            ui_draw_round_rect(hdc, hl.rec_del[i], hpx(d, 5), dhov ? pal.btn_active_bg : pal.card_bg, dhov ? pal.btn_active_border : pal.border_line);
            SetTextColor(hdc, dhov ? pal.btn_active_fg : pal.text_secondary);
            DrawTextW(hdc, L"✕", -1, &hl.rec_del[i], DT_CENTER | DT_VCENTER | DT_SINGLELINE);

            RECT pb = { r.left + hpx(d, 12), r.bottom - hpx(d, 9), r.right - hpx(d, 12), r.bottom - hpx(d, 5) };
            home_ui_draw_progress_bar(hdc, pb, frac, pal.border_line, pal.btn_active_border);
        }
    }

    SelectObject(hdc, oldf);
    RestoreDC(hdc, saved_dc);
    return hl.content_h;
}
