#ifndef NIRO_SIDEBAR_H
#define NIRO_SIDEBAR_H

#include "common.h"
#include "pdf_engine.h"
#include "search_ipc.h"
#include "storage.h"

#define WM_APP_SIDEBAR_GOTO        (WM_APP + 10)
#define WM_APP_SIDEBAR_MATCH       (WM_APP + 11)
#define WM_APP_SIDEBAR_NOTE_GOTO   (WM_APP + 12)
#define WM_APP_SIDEBAR_NOTE_ACTION (WM_APP + 13) /* wParam: 0=export_md, 1=edit, 2=del, 10..13=color 0..3; lParam=idx */

typedef struct SidebarState SidebarState;

SidebarState *sidebar_create(HWND parent, HFONT font);
void sidebar_destroy(SidebarState *sb);

void sidebar_set_visible(SidebarState *sb, bool visible, PdfEngineState *eng, int32_t page_count, int32_t current_page);
bool sidebar_is_visible(const SidebarState *sb);
int sidebar_width(const SidebarState *sb);
void sidebar_set_width(SidebarState *sb, int width_px);
void sidebar_layout(SidebarState *sb, int x, int y, int w, int h, double dpi_scale);
void sidebar_apply_theme(SidebarState *sb, ReadingTheme theme);
void sidebar_refresh_lang(SidebarState *sb);

void sidebar_set_document(SidebarState *sb, PdfEngineState *eng, int32_t page_count, int32_t current_page);
void sidebar_clear_document(SidebarState *sb);
void sidebar_sync_page(SidebarState *sb, int32_t current_page);
void sidebar_on_thumb_timer(SidebarState *sb, PdfEngineState *eng, ReadingTheme theme);
void sidebar_invalidate_thumbs(SidebarState *sb);

void sidebar_set_search_client(SidebarState *sb, SearchClient *sc);
void sidebar_refresh_results(SidebarState *sb, int32_t active_match);
void sidebar_open_results_tab(SidebarState *sb, PdfEngineState *eng, int32_t page_count, int32_t current_page);
void sidebar_set_notes(SidebarState *sb, const StudyNote *notes, int32_t count);
HWND sidebar_get_filter_edit(const SidebarState *sb);

/* Handles WM_NOTIFY from NiroSidebarOutline virtualized panel */
bool sidebar_handle_notify(SidebarState *sb, NMHDR *nm);

#endif /* NIRO_SIDEBAR_H */
