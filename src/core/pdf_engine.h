#ifndef NIRO_PDF_ENGINE_H
#define NIRO_PDF_ENGINE_H

#include "common.h"
#include "viewport.h"

typedef struct PdfEngineState PdfEngineState;

typedef struct PdfTextSelection {
    int32_t page_index;
    int32_t start_char;
    int32_t char_count;
} PdfTextSelection;

typedef struct PdfStudyHighlight {
    int32_t page_index;
    float x0, y0, x1, y1;
    uint8_t color_id;
} PdfStudyHighlight;

typedef struct PdfPageChar {
    uint32_t norm_cp;
    uint32_t orig_cp;
    float x0, y0, x1, y1;
} PdfPageChar;

typedef struct PdfSearchTextBuf {
    PdfPageChar *chars;
    size_t len;
    size_t cap;
} PdfSearchTextBuf;

PdfEngineState *pdf_engine_create(size_t store_limit_bytes);
void pdf_engine_destroy(PdfEngineState *eng);

bool pdf_engine_open(PdfEngineState *eng, const wchar_t *path_w, int32_t *out_page_count, float *out_p0_w, float *out_p0_h, wchar_t *err_buf, size_t err_cap);
bool pdf_engine_open_ex(
    PdfEngineState *eng,
    const wchar_t *path_w,
    const char *password_utf8,
    int32_t *out_page_count,
    float *out_p0_w,
    float *out_p0_h,
    bool *out_needs_password,
    wchar_t *err_buf,
    size_t err_cap);
void pdf_engine_close(PdfEngineState *eng);
bool pdf_engine_is_open(const PdfEngineState *eng);
int32_t pdf_engine_page_count(const PdfEngineState *eng);
const wchar_t *pdf_engine_path(const PdfEngineState *eng);

bool pdf_engine_get_page_size(PdfEngineState *eng, int32_t page_index, float *out_w, float *out_h);
void pdf_engine_empty_store(PdfEngineState *eng);
void pdf_engine_trim_memory(PdfEngineState *eng);
void pdf_engine_check_fallback_idle(PdfEngineState *eng, uint32_t idle_ms);
void pdf_engine_get_mupdf_mem(const PdfEngineState *eng, size_t *live_kb, size_t *peak_kb);
void pdf_engine_clear_interaction_cache(PdfEngineState *eng);
void pdf_engine_set_study_highlights(PdfEngineState *eng, const PdfStudyHighlight *items, int32_t count);
bool pdf_engine_get_selection_bounds(PdfEngineState *eng, const PdfTextSelection *sel, float *x0, float *y0, float *x1, float *y1);
void pdf_engine_set_auto_crop(PdfEngineState *eng, bool enabled);
bool pdf_engine_get_auto_crop(const PdfEngineState *eng);
void pdf_engine_set_smart_dark_mode(PdfEngineState *eng, bool enabled);
bool pdf_engine_get_smart_dark_mode(const PdfEngineState *eng);

/* Single-page mode (default): renders only current_page centered in viewport */
void pdf_engine_paint_single_page(
    PdfEngineState *eng,
    HDC hdc_dest,
    int dest_y_offset,
    int view_w,
    int view_h,
    ViewportLayout *vp,
    int32_t page_index,
    double scroll_x_px,
    double scroll_y_px,
    double px_per_pt,
    ReadingTheme theme,
    const SearchMatch *matches,
    int32_t match_count,
    int32_t active_match_index,
    const PdfTextSelection *selection);

/* Two-page book spread mode */
void pdf_engine_two_page_spread(int32_t page_index, int32_t page_count, int32_t *out_left, int32_t *out_right);
void pdf_engine_two_page_layout(
    const ViewportLayout *vp,
    int32_t page_index,
    int view_w,
    int view_h,
    double px_per_pt,
    double margin_px,
    double gap_px,
    double scroll_x_px,
    double scroll_y_px,
    int32_t *out_left_idx,
    int32_t *out_right_idx,
    int *out_lx,
    int *out_ly,
    int *out_lw,
    int *out_lh,
    int *out_rx,
    int *out_ry,
    int *out_rw,
    int *out_rh,
    double *out_total_w,
    double *out_total_h);
void pdf_engine_paint_two_page(
    PdfEngineState *eng,
    HDC hdc_dest,
    int dest_y_offset,
    int view_w,
    int view_h,
    ViewportLayout *vp,
    int32_t page_index,
    double scroll_x_px,
    double scroll_y_px,
    double px_per_pt,
    ReadingTheme theme,
    const SearchMatch *matches,
    int32_t match_count,
    int32_t active_match_index,
    const PdfTextSelection *selection);

/* Simplified single-page render for secondary floating windows (AppendixWindow) sharing the same engine */
void pdf_engine_render_page_to_hdc(
    PdfEngineState *eng,
    HDC hdc_dest,
    int dest_y_offset,
    int view_w,
    int view_h,
    int32_t page_index,
    int32_t rot_steps,
    double scroll_x_px,
    double scroll_y_px,
    double px_per_pt,
    ReadingTheme theme);

/* Continuous vertical scroll mode */
void pdf_engine_paint_viewport(
    PdfEngineState *eng,
    HDC hdc_dest,
    int dest_y_offset,
    int view_w,
    int view_h,
    ViewportLayout *vp,
    double scroll_x_px,
    double scroll_y_px,
    double px_per_pt,
    ReadingTheme theme,
    bool placeholder_only,
    const SearchMatch *matches,
    int32_t match_count,
    int32_t active_match_index,
    const PdfTextSelection *selection);

typedef struct PdfEngineStats {
    bool nirocore_active;
    bool fallback_active;
    bool fallback_low_integrity;
    bool fallback_job_sandbox;
    uint32_t xref_count;
    size_t xref_kb;
    int32_t nirocore_pages_rendered;
    int32_t fallback_pages_rendered;
} PdfEngineStats;

void pdf_engine_get_stats(const PdfEngineState *eng, PdfEngineStats *out);

/* Expose read-only NiroCoreDoc for lock-free multi-threaded search (NULL if fallback-only) */
struct NiroCoreDoc;
const struct NiroCoreDoc *pdf_engine_get_nirocore(const PdfEngineState *eng);

/* Fallback single-page text extraction (used by search only when NiroCore is unavailable) */
bool pdf_engine_extract_page_search_text(
    PdfEngineState *eng,
    int32_t page_index,
    bool match_case,
    bool purge_after,
    PdfSearchTextBuf *buf);

/* On-demand thumbnail bitmap for virtualized sidebar (caller owns DeleteObject) */
HBITMAP pdf_engine_render_thumbnail(
    PdfEngineState *eng,
    int32_t page_index,
    int max_w,
    int max_h,
    ReadingTheme theme,
    int *out_w,
    int *out_h);

/* Outline (bookmarks), /PageLabels, /XFA & optional /Sig plugin */
PdfOutlineNode *pdf_engine_load_outline(PdfEngineState *eng);
void pdf_engine_free_outline(PdfOutlineNode *root);
bool pdf_engine_format_page_label(PdfEngineState *eng, int32_t page_index, wchar_t *out, size_t cap);
int32_t pdf_engine_find_page_by_label(PdfEngineState *eng, const wchar_t *label_w);
bool pdf_engine_has_xfa(const PdfEngineState *eng);
bool pdf_engine_has_sig(const PdfEngineState *eng);
bool pdf_engine_verify_first_sig(const PdfEngineState *eng, int32_t *out_status, wchar_t *out_summary, size_t cap);
bool pdf_engine_verify_all_sigs(const PdfEngineState *eng, int32_t *out_status, wchar_t *out_summary, size_t cap);
bool pdf_engine_get_page_preview(PdfEngineState *eng, int32_t page_index, wchar_t *out_preview, size_t cap);

/* Coordinate conversion helper (screen-relative viewport px -> PDF page coords) */
bool pdf_engine_viewport_to_page_pt(
    PdfEngineState *eng,
    const ViewportLayout *vp,
    ViewMode mode,
    int32_t current_page,
    int view_w,
    int view_h,
    double scroll_x_px,
    double scroll_y_px,
    double px_per_pt,
    int pt_x,
    int pt_y,
    int32_t *out_page_index,
    float *out_page_x,
    float *out_page_y);

/* Lazy 1-page interaction APIs (links, text hit-test, word selection, copy) */
bool pdf_engine_hit_test_link(PdfEngineState *eng, int32_t page_index, float page_x, float page_y, PdfLinkTarget *out_link);
int32_t pdf_engine_hit_test_char(PdfEngineState *eng, int32_t page_index, float page_x, float page_y, float tolerance_pts);
bool pdf_engine_get_word_bounds(PdfEngineState *eng, int32_t page_index, int32_t char_index, int32_t *out_start, int32_t *out_count);
wchar_t *pdf_engine_copy_selection_text(PdfEngineState *eng, int32_t page_index, int32_t start_char, int32_t char_count);

/* Computes display layout of a single page inside the viewport */
void pdf_engine_single_page_layout(
    const ViewportLayout *vp,
    int32_t page_index,
    int view_w,
    int view_h,
    double px_per_pt,
    double margin_px,
    double scroll_x_px,
    double scroll_y_px,
    int *out_left,
    int *out_top,
    int *out_w,
    int *out_h,
    double *out_total_w,
    double *out_total_h);

/* Banded printing helper (capped at 300 DPI for low peak RAM) */
bool pdf_engine_render_page_for_print(PdfEngineState *eng, HDC printer_dc, int32_t page_index, int32_t rot_steps);

/* Creates an AES-128 encrypted copy of a PDF (used by --selftest) */
bool pdf_engine_create_encrypted_test_pdf(const wchar_t *src_pdf, const wchar_t *dst_pdf, const char *user_pw);

#endif /* NIRO_PDF_ENGINE_H */
