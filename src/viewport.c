#include "viewport.h"

static void viewport_recompute_offsets(ViewportLayout *vp) {
    if (!vp->pages || vp->page_count <= 0)
        return;
    bool swap = (vp->rotation_steps == 1 || vp->rotation_steps == 3);
    float y = vp->gap_pts;
    float max_w = 0.0f;
    for (int32_t i = 0; i < vp->page_count; i++) {
        float dw = swap ? vp->pages[i].h_pts : vp->pages[i].w_pts;
        float dh = swap ? vp->pages[i].w_pts : vp->pages[i].h_pts;
        vp->pages[i].y_top_pts = y;
        if (dw > max_w) max_w = dw;
        y += dh + vp->gap_pts;
    }
    vp->max_w_pts = max_w;
    vp->total_h_pts = y;
}

bool viewport_init(ViewportLayout *vp, int32_t page_count, float default_w_pts, float default_h_pts) {
    memset(vp, 0, sizeof(*vp));
    if (page_count <= 0)
        return false;

    if (default_w_pts <= 1.0f) default_w_pts = 612.0f;
    if (default_h_pts <= 1.0f) default_h_pts = 792.0f;

    vp->pages = (PageMetric *)malloc((size_t)page_count * sizeof(PageMetric));
    if (!vp->pages)
        return false;

    vp->page_count = page_count;
    vp->rotation_steps = 0;
    vp->gap_pts = NIRO_PAGE_GAP_PTS;
    vp->max_w_pts = default_w_pts;

    float y = vp->gap_pts;
    for (int32_t i = 0; i < page_count; i++) {
        vp->pages[i].w_pts = default_w_pts;
        vp->pages[i].h_pts = default_h_pts;
        vp->pages[i].y_top_pts = y;
        y += default_h_pts + vp->gap_pts;
    }
    vp->total_h_pts = y;
    return true;
}

void viewport_free(ViewportLayout *vp) {
    free(vp->pages);
    memset(vp, 0, sizeof(*vp));
}

void viewport_set_rotation(ViewportLayout *vp, int32_t rotation_steps) {
    int32_t norm = ((rotation_steps % 4) + 4) % 4;
    if (vp->rotation_steps == norm)
        return;
    vp->rotation_steps = norm;
    viewport_recompute_offsets(vp);
}

void viewport_get_page_display_size(const ViewportLayout *vp, int32_t page_index, float *out_w, float *out_h) {
    if (!vp->pages || page_index < 0 || page_index >= vp->page_count) {
        if (out_w) *out_w = 612.0f;
        if (out_h) *out_h = 792.0f;
        return;
    }
    bool swap = (vp->rotation_steps == 1 || vp->rotation_steps == 3);
    float w = vp->pages[page_index].w_pts;
    float h = vp->pages[page_index].h_pts;
    if (out_w) *out_w = swap ? h : w;
    if (out_h) *out_h = swap ? w : h;
}

void viewport_update_page_size(ViewportLayout *vp, int32_t page_index, float w_pts, float h_pts) {
    if (!vp->pages || page_index < 0 || page_index >= vp->page_count)
        return;
    if (w_pts <= 1.0f || h_pts <= 1.0f)
        return;

    PageMetric *pm = &vp->pages[page_index];
    float dw_raw = fabsf(pm->w_pts - w_pts);
    float dh_raw = fabsf(pm->h_pts - h_pts);
    if (dw_raw < 0.25f && dh_raw < 0.25f)
        return;

    bool swap = (vp->rotation_steps == 1 || vp->rotation_steps == 3);
    float old_disp_h = swap ? pm->w_pts : pm->h_pts;
    pm->w_pts = w_pts;
    pm->h_pts = h_pts;
    float new_disp_w = swap ? h_pts : w_pts;
    float new_disp_h = swap ? w_pts : h_pts;
    if (new_disp_w > vp->max_w_pts)
        vp->max_w_pts = new_disp_w;

    float delta_h = new_disp_h - old_disp_h;
    if (fabsf(delta_h) >= 0.25f) {
        for (int32_t i = page_index + 1; i < vp->page_count; i++) {
            vp->pages[i].y_top_pts += delta_h;
        }
        vp->total_h_pts += delta_h;
    }
}

int32_t viewport_page_at_y_pts(const ViewportLayout *vp, float y_pts) {
    if (!vp->pages || vp->page_count <= 0)
        return 0;
    if (y_pts <= vp->pages[0].y_top_pts)
        return 0;

    int32_t lo = 0;
    int32_t hi = vp->page_count - 1;
    while (lo < hi) {
        int32_t mid = lo + (hi - lo + 1) / 2;
        if (vp->pages[mid].y_top_pts <= y_pts)
            lo = mid;
        else
            hi = mid - 1;
    }
    return lo;
}

void viewport_find_visible_range(
    const ViewportLayout *vp,
    double scroll_y_px,
    int view_h_px,
    double px_per_pt,
    int32_t *out_first,
    int32_t *out_last)
{
    if (!vp->pages || vp->page_count <= 0 || px_per_pt <= 0.0) {
        *out_first = 0;
        *out_last = -1;
        return;
    }

    float y_top = (float)(scroll_y_px / px_per_pt);
    float y_bot = (float)((scroll_y_px + (double)(view_h_px > 0 ? view_h_px : 1)) / px_per_pt);

    int32_t first = viewport_page_at_y_pts(vp, y_top);
    if (first > 0 && vp->pages[first].y_top_pts > y_top)
        first--;

    int32_t last = first;
    while (last + 1 < vp->page_count && vp->pages[last + 1].y_top_pts <= y_bot) {
        last++;
    }

    *out_first = first;
    *out_last = last;
}

double viewport_get_page_y_px(const ViewportLayout *vp, int32_t page_index, double px_per_pt) {
    if (!vp->pages || page_index < 0 || page_index >= vp->page_count)
        return 0.0;
    return (double)vp->pages[page_index].y_top_pts * px_per_pt;
}

double viewport_total_height_px(const ViewportLayout *vp, double px_per_pt) {
    return (double)vp->total_h_pts * px_per_pt;
}

double viewport_max_width_px(const ViewportLayout *vp, double px_per_pt) {
    return (double)(vp->max_w_pts + vp->gap_pts * 2.0f) * px_per_pt;
}
