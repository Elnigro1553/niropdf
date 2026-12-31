#ifndef NIRO_BENCH_H
#define NIRO_BENCH_H

#include "common.h"

int run_benchmark(const wchar_t *pdf_path, const wchar_t *query_w, const wchar_t *out_path);
int run_selftest(void);
int run_dump_bmp(const wchar_t *pdf_path, int32_t page_num_1based, const wchar_t *out_fast_bmp, const wchar_t *out_fb_bmp);
int run_compare_fallback(const wchar_t *pdf_path, int32_t page_num_1based, double *out_mae, double *out_pct_diff24);

#endif /* NIRO_BENCH_H */
