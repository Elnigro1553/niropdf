#ifndef NIRO_VIEWPORT_H
#define NIRO_VIEWPORT_H

#include "common.h"

/* 12 bytes per page => 4,096 pages = 48 KB total */
typedef struct PageMetric {
    float w_pts;
    float h_pts;
    float y_top_pts;
} PageMetric;

typedef struct ViewportLayout {
    PageMetric *pages;
    int32_t page_count;
    int32_t rotation_steps; /* 0, 1, 2, 3 */
    float max_w_pts;
    float total_h_pts;
    float gap_pts;
} ViewportLayout;

bool viewport_init(ViewportLayout *vp, int32_t page_count, float default_w_pts, float default_h_pts);
void viewport_free(ViewportLayout *vp);
void viewport_set_rotation(ViewportLayout *vp, int32_t rotation_steps);
void viewport_update_page_size(ViewportLayout *vp, int32_t page_index, float w_pts, float h_pts);
void viewport_get_page_display_size(const ViewportLayout *vp, int32_t page_index, float *out_w, float *out_h);
int32_t viewport_page_at_y_pts(const ViewportLayout *vp, float y_pts);
void viewport_find_visible_range(
    const ViewportLayout *vp,
    double scroll_y_px,
    int view_h_px,
    double px_per_pt,
    int32_t *out_first,
    int32_t *out_last);
double viewport_get_page_y_px(const ViewportLayout *vp, int32_t page_index, double px_per_pt);
double viewport_total_height_px(const ViewportLayout *vp, double px_per_pt);
double viewport_max_width_px(const ViewportLayout *vp, double px_per_pt);

#endif /* NIRO_VIEWPORT_H */
