#ifndef NIRO_BENCH_INTERNAL_H
#define NIRO_BENCH_INTERNAL_H

#include "bench.h"
#include "pdf_engine.h"
#include "search_ipc.h"
#include "viewport.h"
#include "storage.h"
#include "i18n.h"
#include "version.h"
#include "niro_core.h"
#include "niro_index.h"
#include "niro_render.h"
#include "fallback_client.h"

void bt_log(HANDLE h_out, const char *fmt, ...);
HANDLE bt_get_cli_stdout(void);
int bt_run_fuzz_corpus(HANDLE h_out, const wchar_t *test_dir);

#endif /* NIRO_BENCH_INTERNAL_H */