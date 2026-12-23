#ifndef NIRO_SIDEBAR_H
#define NIRO_SIDEBAR_H

#include "common.h"
#include "pdf_engine.h"

#define WM_APP_SIDEBAR_GOTO (WM_APP + 10)

typedef struct SidebarState SidebarState;

SidebarState *sidebar_create(HWND parent, HFONT font);
void sidebar_destroy(SidebarState *sb);

void sidebar_set_visible(SidebarState *sb, bool visible, PdfEngineState *eng, int32_t page_count, int32_t current_page);
bool sidebar_is_visible(const SidebarState *sb);
int sidebar_width(const SidebarState *sb);
void sidebar_set_width(SidebarState *sb, int width_px);
void sidebar_layout(SidebarState *sb, int x, int y, int w, int h, double dpi_scale);
void sidebar_apply_theme(SidebarState *sb, ReadingTheme theme);

void sidebar_set_document(SidebarState *sb, PdfEngineState *eng, int32_t page_count, int32_t current_page);
void sidebar_clear_document(SidebarState *sb);
void sidebar_sync_page(SidebarState *sb, int32_t current_page);
void sidebar_on_thumb_timer(SidebarState *sb, PdfEngineState *eng, ReadingTheme theme);
void sidebar_invalidate_thumbs(SidebarState *sb);

/* Handles WM_NOTIFY from SysTreeView32 */
bool sidebar_handle_notify(SidebarState *sb, NMHDR *nm);

#endif /* NIRO_SIDEBAR_H */
