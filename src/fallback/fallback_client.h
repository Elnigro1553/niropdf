#ifndef NIRO_FALLBACK_CLIENT_H
#define NIRO_FALLBACK_CLIENT_H

#include "common.h"
#include "fallback_proto.h"

typedef struct FallbackClient FallbackClient;

FallbackClient *fallback_client_create(void);
void fallback_client_destroy(FallbackClient *fc);

bool fallback_client_is_running(const FallbackClient *fc);
bool fallback_client_is_low_integrity(const FallbackClient *fc);
bool fallback_client_has_job_sandbox(const FallbackClient *fc);
void fallback_client_shutdown(FallbackClient *fc);

bool fallback_client_open(
    FallbackClient *fc,
    const wchar_t *path_w,
    const char *password_utf8,
    int32_t *out_page_count,
    float *out_p0_w,
    float *out_p0_h,
    bool *out_needs_password);

void fallback_client_close_doc(FallbackClient *fc);
void fallback_client_trim(FallbackClient *fc);
void fallback_client_get_mem(FallbackClient *fc, size_t *live_kb, size_t *peak_kb);

bool fallback_client_get_page_bounds(FallbackClient *fc, int32_t page_index, bool auto_crop,
                                     float *x0, float *y0, float *x1, float *y1);

/* Renders page band into returned shared-memory pointer (valid until next render/shutdown). */
const uint8_t *fallback_client_render_band_ex(
    FallbackClient *fc,
    int32_t page_index,
    int view_w,
    int band_y,
    int band_h,
    int rot_steps,
    int theme,
    bool auto_crop,
    bool smart_dark,
    double px_per_pt,
    float origin_x,
    float *out_bx0,
    float *out_by0,
    float *out_bx1,
    float *out_by1);

const uint8_t *fallback_client_render_band(
    FallbackClient *fc,
    int32_t page_index,
    int view_w,
    int band_y,
    int band_h,
    int rot_steps,
    int theme,
    bool auto_crop,
    double px_per_pt,
    float origin_x,
    float *out_bx0,
    float *out_by0,
    float *out_bx1,
    float *out_by1);

const uint8_t *fallback_client_render_thumb_ex(
    FallbackClient *fc,
    int32_t page_index,
    int max_w,
    int max_h,
    int theme,
    bool smart_dark,
    int *out_w,
    int *out_h);

const uint8_t *fallback_client_render_thumb(
    FallbackClient *fc,
    int32_t page_index,
    int max_w,
    int max_h,
    int theme,
    int *out_w,
    int *out_h);

FbTextChar *fallback_client_extract_text(FallbackClient *fc, int32_t page_index, int32_t *out_count);
FbLinkRec  *fallback_client_load_links(FallbackClient *fc, int32_t page_index, int32_t *out_count);
PdfOutlineNode *fallback_client_load_outline(FallbackClient *fc);

bool fallback_client_create_encrypted_test_pdf(
    FallbackClient *fc,
    const wchar_t *src_pdf,
    const wchar_t *dst_pdf,
    const char *user_pw);

#endif /* NIRO_FALLBACK_CLIENT_H */
