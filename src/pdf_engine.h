#ifndef NIRO_PDF_ENGINE_H
#define NIRO_PDF_ENGINE_H

#include "common.h"
#include "viewport.h"

typedef struct PdfEngineState PdfEngineState;

PdfEngineState *pdf_engine_create(size_t store_limit_bytes);
void pdf_engine_destroy(PdfEngineState *eng);

bool pdf_engine_open(PdfEngineState *eng, const wchar_t *path_w, int32_t *out_page_count, float *out_p0_w, float *out_p0_h, wchar_t *err_buf, size_t err_cap);
void pdf_engine_close(PdfEngineState *eng);
bool pdf_engine_is_open(const PdfEngineState *eng);
int32_t pdf_engine_page_count(const PdfEngineState *eng);
const wchar_t *pdf_engine_path(const PdfEngineState *eng);

bool pdf_engine_get_page_size(PdfEngineState *eng, int32_t page_index, float *out_w, float *out_h);
void pdf_engine_empty_store(PdfEngineState *eng);
void pdf_engine_trim_memory(PdfEngineState *eng);

/*
 * Renders the visible viewport using a single reusable DIBSection band of
 * width x NIRO_BAND_HEIGHT (BGRA32 top-down, zero extra copy).
 */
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
    int32_t active_match_index);

#endif /* NIRO_PDF_ENGINE_H */
