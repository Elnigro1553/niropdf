#ifndef NIRO_BENCH_H
#define NIRO_BENCH_H

#include "common.h"

int run_benchmark(const wchar_t *pdf_path, const wchar_t *query_w, const wchar_t *out_path);
int run_selftest(void);

#endif /* NIRO_BENCH_H */
