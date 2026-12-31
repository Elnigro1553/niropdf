#ifndef NIRO_HOME_UI_H
#define NIRO_HOME_UI_H

#include "common.h"
#include "storage.h"

enum {
    HOME_HIT_NONE = 0,
    HOME_HIT_OPEN,
    HOME_HIT_CONTINUE,
    HOME_HIT_SETTINGS,
    HOME_HIT_LANG,
    HOME_HIT_ASSOC_PDF,
    HOME_HIT_UPDATE,
    HOME_HIT_NEW_SESSION,
    HOME_HIT_SESS_PLAY,
    HOME_HIT_SESS_EDIT,
    HOME_HIT_SESS_DEL,
    HOME_HIT_CLEAR_HIST,
    HOME_HIT_RECENT_CARD,
    HOME_HIT_RECENT_DEL
};

typedef struct HomeViewData {
    ReadingTheme theme;
    double dpi_scale;
    HFONT ui_font;
    HFONT ui_font_bold;
    HFONT title_font;

    const HistoryEntry *recent;
    int32_t recent_count;

    const ReadingSessionPlan *sessions;
    int32_t session_count;
    int32_t active_session_idx;
    bool session_running;

    int home_scroll_y;
    int home_hover_kind;
    int home_hover_idx;
    bool checking_update;
    wchar_t available_update_tag[32];
} HomeViewData;

void home_ui_draw_progress_bar(HDC hdc, RECT bar_rc, double frac, COLORREF track_col, COLORREF fill_col);
int  home_ui_hit_test(const HomeViewData *data, RECT vp_rect, int mx, int my, int *out_idx);
int  home_ui_paint(const HomeViewData *data, HDC hdc, RECT local_vr);

#endif /* NIRO_HOME_UI_H */
