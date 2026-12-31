#ifndef NIRO_SEARCH_OVERLAY_H
#define NIRO_SEARCH_OVERLAY_H

#include "common.h"

#define IDC_SO_EDIT       1020
#define IDC_SO_PREV       1021
#define IDC_SO_NEXT       1022
#define IDC_SO_MATCH_CASE 1023
#define IDC_SO_LABEL      1024
#define IDC_SO_CLOSE      1025
#define IDC_SO_RESULTS    1026
#define IDC_SO_WHOLE_WORD 1027

#define WM_APP_SEARCH_TEXT_CHANGED (WM_APP + 30)

typedef struct SearchOverlay SearchOverlay;

SearchOverlay *search_overlay_create(HWND owner, HFONT font, ReadingTheme theme, double dpi_scale);
void search_overlay_destroy(SearchOverlay *ov);

void search_overlay_layout(SearchOverlay *ov, RECT viewport_rc, bool visible);
void search_overlay_apply_theme(SearchOverlay *ov, ReadingTheme theme);
void search_overlay_refresh_lang(SearchOverlay *ov);
void search_overlay_set_match_case(SearchOverlay *ov, bool match_case);
void search_overlay_set_whole_word(SearchOverlay *ov, bool whole_word);
void search_overlay_set_status(SearchOverlay *ov, const wchar_t *text);
HWND search_overlay_get_edit(const SearchOverlay *ov);
void search_overlay_focus_edit(SearchOverlay *ov);

#endif /* NIRO_SEARCH_OVERLAY_H */
