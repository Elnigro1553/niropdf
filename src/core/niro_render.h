#ifndef NIRO_RENDER_H
#define NIRO_RENDER_H

#include "niro_core.h"
#include "niro_font.h"

typedef enum NiroRenderStatus {
    NIRO_RENDER_OK             = 0,
    NIRO_RENDER_NEEDS_FALLBACK = 1
} NiroRenderStatus;

typedef struct NiroRenderState NiroRenderState;

NiroRenderState *niro_render_create(void);
void niro_render_destroy(NiroRenderState *rs);
void niro_render_clear_cache(NiroRenderState *rs);
void niro_render_trim(NiroRenderState *rs);

/* Renders a full page slice into caller-owned BGRA32 buffer (buf_w x band_h).
 * Clears the page background inside [px0..px1, py0..py1] to pure white first.
 * Returns NIRO_RENDER_NEEDS_FALLBACK immediately if page uses complex features
 * (SMask, blend modes, transparency, Type3, JBIG2/JP2/CCITT, shading, patterns). */
NiroRenderStatus niro_render_page_to_bgra(
    NiroRenderState *rs,
    const NiroCoreDoc *doc,
    int32_t page_index,
    uint8_t *bits,
    int buf_w,
    int buf_h,
    int rot_steps,
    double px_per_pt,
    int origin_x,
    int origin_y,
    NiroRectF crop_override,
    bool use_crop_override,
    int band_y0,
    int band_y1);

/* Computes tight ink bounding box (in MuPDF top-down crop-relative coords)
 * without rasterizing pixels, for instant zero-RAM Auto-Crop. */
NiroRenderStatus niro_render_compute_ink_bbox(
    NiroRenderState *rs,
    const NiroCoreDoc *doc,
    int32_t page_index,
    NiroRectF *out_ink);

#endif /* NIRO_RENDER_H */
