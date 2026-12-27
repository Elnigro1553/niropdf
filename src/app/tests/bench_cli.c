#include "bench_internal.h"

/* --- Reproducible benchmark (--bench <pdf> <query> [out_file]) --- */

int run_benchmark(const wchar_t *pdf_path, const wchar_t *query_w, const wchar_t *out_path) {
    HANDLE h_file = INVALID_HANDLE_VALUE;
    if (out_path && *out_path) {
        h_file = CreateFileW(out_path, GENERIC_WRITE, FILE_SHARE_READ, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    }
    HANDLE h_out = bt_get_cli_stdout();
    char line[512];
    DWORD wr = 0;

#define BENCH_LOG(...) do { \
    int _n = snprintf(line, sizeof(line), __VA_ARGS__); \
    if (_n > 0) { \
        if (h_file != INVALID_HANDLE_VALUE) WriteFile(h_file, line, (DWORD)_n, &wr, NULL); \
        else if (h_out && h_out != INVALID_HANDLE_VALUE) WriteFile(h_out, line, (DWORD)_n, &wr, NULL); \
    } \
} while (0)

    size_t ws0 = 0, priv0 = 0;
    niro_get_process_memory_kb(&ws0, &priv0);

    PdfEngineState *eng = pdf_engine_create(NIRO_MUPDF_STORE_BYTES);
    if (!eng) { BENCH_LOG("ERROR: pdf_engine_create failed\n"); return 1; }

    double t0 = niro_now_ms();
    int32_t page_count = 0;
    float p0w = 0, p0h = 0;
    wchar_t err[256] = {0};
    if (!pdf_engine_open(eng, pdf_path, &page_count, &p0w, &p0h, err, 256)) {
        BENCH_LOG("ERROR: open failed\n");
        pdf_engine_destroy(eng);
        return 1;
    }
    ViewportLayout vp;
    viewport_init(&vp, page_count, p0w, p0h);
    double open_ms = niro_now_ms() - t0;

    double ol_start = niro_now_ms();
    PdfOutlineNode *ol = pdf_engine_load_outline(eng);
    double ol_ms = niro_now_ms() - ol_start;
    int ol_nodes = 0;
    if (ol) {
        PdfOutlineNode *stack[256];
        int top = 0;
        stack[top++] = ol;
        while (top > 0) {
            PdfOutlineNode *n = stack[--top];
            while (n) {
                ol_nodes++;
                if (n->first_child && top < 256) stack[top++] = n->first_child;
                n = n->next_sibling;
            }
        }
        pdf_engine_free_outline(ol);
    }

    size_t mu_open_live = 0, mu_open_peak = 0;
    pdf_engine_get_mupdf_mem(eng, &mu_open_live, &mu_open_peak);
    float p2027_w = 0, p2027_h = 0;
    if (page_count > 2026) pdf_engine_get_page_size(eng, 2026, &p2027_w, &p2027_h);

    size_t ws_open = 0, priv_open = 0;
    niro_get_process_memory_kb(&ws_open, &priv_open);

    HDC screen_dc = GetDC(NULL);
    int view_w = 1024, view_h = 768;
    HDC mem_dc = CreateCompatibleDC(screen_dc);
    HBITMAP mem_bmp = CreateCompatibleBitmap(screen_dc, view_w, view_h);
    SelectObject(mem_dc, mem_bmp);

    double ppp = 96.0 / 72.0;
    int32_t deep_page = page_count > 2500 ? 2500 : page_count - 1;

    double sp1_start = niro_now_ms();
    pdf_engine_paint_single_page(eng, mem_dc, 0, view_w, view_h, &vp, 0, 0, 0, ppp, THEME_LIGHT, NULL, 0, -1, NULL);
    double sp1_ms = niro_now_ms() - sp1_start;

    size_t ws_p0 = 0, priv_p0 = 0;
    niro_get_process_memory_kb(&ws_p0, &priv_p0);

    double sp_deep_l_start = niro_now_ms();
    pdf_engine_paint_single_page(eng, mem_dc, 0, view_w, view_h, &vp, deep_page, 0, 0, ppp, THEME_LIGHT, NULL, 0, -1, NULL);
    double sp_deep_l_ms = niro_now_ms() - sp_deep_l_start;

    double sp_deep_s_start = niro_now_ms();
    pdf_engine_paint_single_page(eng, mem_dc, 0, view_w, view_h, &vp, deep_page, 0, 0, ppp, THEME_SEPIA, NULL, 0, -1, NULL);
    double sp_deep_s_ms = niro_now_ms() - sp_deep_s_start;

    double sp_deep_d_start = niro_now_ms();
    pdf_engine_paint_single_page(eng, mem_dc, 0, view_w, view_h, &vp, deep_page, 0, 0, ppp, THEME_DARK, NULL, 0, -1, NULL);
    double sp_deep_d_ms = niro_now_ms() - sp_deep_d_start;

    double deep_y = viewport_get_page_y_px(&vp, deep_page, ppp);
    double ct_deep_l_start = niro_now_ms();
    pdf_engine_paint_viewport(eng, mem_dc, 0, view_w, view_h, &vp, 0, deep_y, ppp, THEME_LIGHT, false, NULL, 0, -1, NULL);
    double ct_deep_l_ms = niro_now_ms() - ct_deep_l_start;

    pdf_engine_trim_memory(eng);
    size_t mu_idle_live = 0, mu_idle_peak = 0;
    pdf_engine_get_mupdf_mem(eng, &mu_idle_live, &mu_idle_peak);
    size_t ws_idle = 0, priv_idle = 0;
    niro_get_process_memory_kb(&ws_idle, &priv_idle);

    /* Remove cached trigram index before cold search so first run is genuinely cold */
    const NiroCoreDoc *nc = pdf_engine_get_nirocore(eng);
    if (nc) {
        wchar_t idx_path[MAX_PATH * 2] = {0};
        niro_index_path_for_doc(pdf_path, niro_core_file_size(nc), idx_path, MAX_PATH * 2);
        if (idx_path[0]) DeleteFileW(idx_path);
    }

    SearchClient *sc = search_client_create(NULL);
    search_client_start(sc, eng, query_w, 0, false);

    size_t peak_ui_ws = ws_idle, peak_ui_priv = priv_idle;
    while (search_client_is_running(sc)) {
        size_t wu = 0, pu = 0;
        niro_get_process_memory_kb(&wu, &pu);
        if (wu > peak_ui_ws) peak_ui_ws = wu;
        if (pu > peak_ui_priv) peak_ui_priv = pu;
        Sleep(15);
    }
    search_client_wait(sc);

    int32_t matches = search_client_match_count(sc);
    double first_ms = search_client_first_match_ms(sc);
    double total_ms = search_client_total_ms(sc);

    /* Warm indexed search with same query */
    search_client_start(sc, eng, query_w, 0, false);
    search_client_wait(sc);
    int32_t warm_matches = search_client_match_count(sc);
    double warm_first_ms = search_client_first_match_ms(sc);
    double warm_total_ms = search_client_total_ms(sc);

    /* Warm indexed search with a rare word */
    search_client_start(sc, eng, L"melquisedec", 0, false);
    search_client_wait(sc);
    int32_t rare_matches = search_client_match_count(sc);
    double rare_total_ms = search_client_total_ms(sc);

    PdfEngineStats st_b = {0};
    pdf_engine_get_stats(eng, &st_b);

    Sleep(100);
    pdf_engine_trim_memory(eng);
    size_t ws_after_live = 0, priv_after_live = 0;
    niro_get_process_memory_kb(&ws_after_live, &priv_after_live);

    /* Clear active search results list to reflect real closed-searchbar RAM */
    search_client_clear(sc);
    Sleep(100);
    pdf_engine_trim_memory(eng);
    size_t mu_after_live = 0, mu_after_peak = 0;
    pdf_engine_get_mupdf_mem(eng, &mu_after_live, &mu_after_peak);
    size_t ws_after = 0, priv_after = 0;
    niro_get_process_memory_kb(&ws_after, &priv_after);

    BENCH_LOG("=== NIROPDF v%s NATIVE C BENCHMARK (LEVEL 5 NIROCORE) ===\n", NIRO_VERSION_STR_A);
    BENCH_LOG("Engine stats:           nirocore=%d xref=%u (%.1f KB) nc_pages=%d fb_active=%d fb_pages=%d\n",
              (int)st_b.nirocore_active, st_b.xref_count, st_b.xref_kb / 1.0,
              st_b.nirocore_pages_rendered, (int)st_b.fallback_active, st_b.fallback_pages_rendered);
    BENCH_LOG("Pages:                  %d (p.1: %.0fx%.0f pt | p.2027: %.0fx%.0f pt)\n", page_count, p0w, p0h, p2027_w, p2027_h);
    BENCH_LOG("Open time:              %.2f ms\n", open_ms);
    BENCH_LOG("Outline load:           %.2f ms (%d nodes)\n", ol_ms, ol_nodes);
    BENCH_LOG("Single p.1 (Light):     %.2f ms\n", sp1_ms);
    BENCH_LOG("Single p.%d (Light):   %.2f ms\n", deep_page + 1, sp_deep_l_ms);
    BENCH_LOG("Single p.%d (Sepia):   %.2f ms\n", deep_page + 1, sp_deep_s_ms);
    BENCH_LOG("Single p.%d (Dark):    %.2f ms\n", deep_page + 1, sp_deep_d_ms);
    BENCH_LOG("Continuous p.%d (L):   %.2f ms\n", deep_page + 1, ct_deep_l_ms);
    BENCH_LOG("Fallback heap open:     Live %.2f MB | Peak %.2f MB\n", mu_open_live / 1024.0, mu_open_peak / 1024.0);
    BENCH_LOG("Fallback heap trim:     Live %.2f MB | Peak %.2f MB\n", mu_idle_live / 1024.0, mu_idle_peak / 1024.0);
    BENCH_LOG("Fallback heap search:   Live %.2f MB | Peak %.2f MB\n", mu_after_live / 1024.0, mu_after_peak / 1024.0);
    BENCH_LOG("Startup RAM:            WS %.2f MB | Private %.2f MB\n", ws0 / 1024.0, priv0 / 1024.0);
    BENCH_LOG("After Open+Outline RAM: WS %.2f MB | Private %.2f MB\n", ws_open / 1024.0, priv_open / 1024.0);
    BENCH_LOG("After Render p.1:       WS %.2f MB | Private %.2f MB\n", ws_p0 / 1024.0, priv_p0 / 1024.0);
    BENCH_LOG("Idle RAM (trimmed):     WS %.2f MB | Private %.2f MB\n", ws_idle / 1024.0, priv_idle / 1024.0);
    BENCH_LOG("Search cold matches:    %d\n", matches);
    BENCH_LOG("Search cold 1st match:  %.2f ms\n", first_ms);
    BENCH_LOG("Search cold total:      %.2f ms\n", total_ms);
    BENCH_LOG("Search warm matches:    %d (1st %.2f ms | total %.2f ms)\n", warm_matches, warm_first_ms, warm_total_ms);
    BENCH_LOG("Search rare 'melquisedec': %d matches (total %.2f ms)\n", rare_matches, rare_total_ms);
    BENCH_LOG("TOTAL Peak (search):    WS %.2f MB | Private %.2f MB\n", peak_ui_ws / 1024.0, peak_ui_priv / 1024.0);
    BENCH_LOG("After Search (list live): WS %.2f MB | Private %.2f MB\n", ws_after_live / 1024.0, priv_after_live / 1024.0);
    BENCH_LOG("TOTAL After Search:     WS %.2f MB | Private %.2f MB\n", ws_after / 1024.0, priv_after / 1024.0);
    BENCH_LOG("Matches array RAM:      %.2f KB (%d x 20 bytes)\n", (matches * 20.0) / 1024.0, matches);
    BENCH_LOG("Viewport array RAM:     %.2f KB (%d x 12 bytes)\n", (page_count * 12.0) / 1024.0, page_count);

    search_client_destroy(sc);
    DeleteObject(mem_bmp);
    DeleteDC(mem_dc);
    ReleaseDC(NULL, screen_dc);
    viewport_free(&vp);
    pdf_engine_destroy(eng);
    if (h_file != INVALID_HANDLE_VALUE) CloseHandle(h_file);
#undef BENCH_LOG
    return 0;
}

static bool save_bgra_bmp(const wchar_t *path_w, const uint8_t *bgra, int w, int h) {
    if (!path_w || !bgra || w <= 0 || h <= 0) return false;
    DWORD img_bytes = (DWORD)((size_t)w * (size_t)h * 4);
    BITMAPFILEHEADER bfh;
    BITMAPINFOHEADER bih;
    memset(&bfh, 0, sizeof(bfh));
    memset(&bih, 0, sizeof(bih));
    bfh.bfType = 0x4D42;
    bfh.bfOffBits = sizeof(bfh) + sizeof(bih);
    bfh.bfSize = bfh.bfOffBits + img_bytes;
    bih.biSize = sizeof(bih);
    bih.biWidth = w;
    bih.biHeight = -h; /* top-down */
    bih.biPlanes = 1;
    bih.biBitCount = 32;
    bih.biCompression = BI_RGB;
    HANDLE hf = CreateFileW(path_w, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (hf == INVALID_HANDLE_VALUE) return false;
    DWORD wr = 0;
    BOOL ok = WriteFile(hf, &bfh, sizeof(bfh), &wr, NULL) &&
              WriteFile(hf, &bih, sizeof(bih), &wr, NULL) &&
              WriteFile(hf, bgra, img_bytes, &wr, NULL);
    CloseHandle(hf);
    return ok ? true : false;
}

int run_dump_bmp(const wchar_t *pdf_path, int32_t page_num_1based, const wchar_t *out_fast_bmp, const wchar_t *out_fb_bmp) {
    HANDLE h_out = bt_get_cli_stdout();
    int32_t page_idx = page_num_1based > 0 ? page_num_1based - 1 : 0;
    double ppp = (96.0 / 72.0) * 1.5;

    bool is_enc = false;
    NiroCoreDoc *nc = niro_core_open(pdf_path, &is_enc);
    if (nc && !is_enc && page_idx < niro_core_page_count(nc)) {
        float pw = 0, ph = 0;
        niro_core_get_page_size(nc, page_idx, &pw, &ph);
        int w = (int)ceil(pw * ppp);
        int h = (int)ceil(ph * ppp);
        if (w < 1) w = 1;
        if (h < 1) h = 1;
        uint8_t *buf = (uint8_t *)calloc((size_t)w * (size_t)h * 4, 1);
        NiroRenderState *rs = niro_render_create();
        NiroRectF dummy = {0};
        NiroRenderStatus st = niro_render_page_to_bgra(rs, nc, page_idx, buf, w, h, 0, ppp, 0, 0, dummy, false, 0, h);
        bt_log(h_out, "dump-bmp fast p.%d: %dx%d status=%s\n",
               page_idx + 1, w, h, st == NIRO_RENDER_OK ? "OK" : "NEEDS_FALLBACK");
        if (buf) save_bgra_bmp(out_fast_bmp, buf, w, h);
        niro_render_destroy(rs);
        free(buf);
    }
    if (nc) niro_core_close(nc);

    FallbackClient *fc = fallback_client_create();
    if (fc) {
        int32_t pc = 0; float pw = 0, ph = 0; bool npw = false;
        if (fallback_client_open(fc, pdf_path, NULL, &pc, &pw, &ph, &npw) && page_idx < pc) {
            float bx0 = 0, by0 = 0, bx1 = 0, by1 = 0;
            fallback_client_get_page_bounds(fc, page_idx, false, &bx0, &by0, &bx1, &by1);
            int w = (int)ceil((bx1 - bx0) * ppp);
            int h = (int)ceil((by1 - by0) * ppp);
            if (w < 1) w = 1;
            if (h < 1) h = 1;
            const uint8_t *fb_px = fallback_client_render_band(fc, page_idx, w, 0, h, 0, THEME_LIGHT, false, ppp, 0.0f, &bx0, &by0, &bx1, &by1);
            bt_log(h_out, "dump-bmp fallback p.%d: %dx%d ptr=%s\n", page_idx + 1, w, h, fb_px ? "OK" : "NULL");
            if (fb_px) save_bgra_bmp(out_fb_bmp, fb_px, w, h);
        }
        fallback_client_destroy(fc);
    }
    return 0;
}

int run_compare_fallback(const wchar_t *pdf_path, int32_t page_num_1based, double *out_mae, double *out_pct_diff24) {
    if (out_mae) *out_mae = 255.0;
    if (out_pct_diff24) *out_pct_diff24 = 100.0;
    HANDLE h_out = bt_get_cli_stdout();
    int32_t page_idx = page_num_1based > 0 ? page_num_1based - 1 : 0;
    double ppp = (96.0 / 72.0) * 1.5;

    bool is_enc = false;
    NiroCoreDoc *nc = niro_core_open(pdf_path, &is_enc);
    if (!nc || is_enc || page_idx >= niro_core_page_count(nc)) {
        if (nc) niro_core_close(nc);
        if (!out_mae) bt_log(h_out, "compare-fallback: NiroCore cannot open page %d\n", page_idx + 1);
        return 1;
    }
    float pw = 0, ph = 0;
    niro_core_get_page_size(nc, page_idx, &pw, &ph);
    int w = (int)ceil(pw * ppp);
    int h = (int)ceil(ph * ppp);
    if (w < 1) w = 1;
    if (h < 1) h = 1;
    if (w > 1600 || h > 1600) {
        double sc = 1600.0 / (double)(w > h ? w : h);
        ppp *= sc;
        w = (int)ceil(pw * ppp); if (w < 1) w = 1;
        h = (int)ceil(ph * ppp); if (h < 1) h = 1;
    }

    uint8_t *fast_buf = (uint8_t *)malloc((size_t)w * (size_t)h * 4u);
    if (!fast_buf) { niro_core_close(nc); return 1; }
    memset(fast_buf, 0xFF, (size_t)w * (size_t)h * 4u);
    NiroRenderState *rs = niro_render_create();
    NiroRectF dummy = {0};
    NiroRenderStatus st = rs ? niro_render_page_to_bgra(rs, nc, page_idx, fast_buf, w, h, 0, ppp, 0, 0, dummy, false, 0, h) : NIRO_RENDER_NEEDS_FALLBACK;
    if (rs) niro_render_destroy(rs);
    niro_core_close(nc);
    if (st != NIRO_RENDER_OK) {
        free(fast_buf);
        if (!out_mae) bt_log(h_out, "compare-fallback: NiroRender returned NEEDS_FALLBACK on p.%d\n", page_idx + 1);
        return 2;
    }

    int rc = 1;
    FallbackClient *fc = fallback_client_create();
    if (fc) {
        int32_t pc = 0; float fpw = 0, fph = 0; bool npw = false;
        if (fallback_client_open(fc, pdf_path, NULL, &pc, &fpw, &fph, &npw) && page_idx < pc) {
            float bx0 = 0, by0 = 0, bx1 = 0, by1 = 0;
            fallback_client_get_page_bounds(fc, page_idx, false, &bx0, &by0, &bx1, &by1);
            const uint8_t *fb_px = fallback_client_render_band(fc, page_idx, w, 0, h, 0, THEME_LIGHT, false, ppp, 0.0f, &bx0, &by0, &bx1, &by1);
            if (fb_px) {
                double abs_sum = 0.0;
                uint64_t diff24 = 0;
                uint64_t total_px = (uint64_t)w * (uint64_t)h;
                for (uint64_t i = 0; i < total_px; i++) {
                    int db = abs((int)fast_buf[i * 4 + 0] - (int)fb_px[i * 4 + 0]);
                    int dg = abs((int)fast_buf[i * 4 + 1] - (int)fb_px[i * 4 + 1]);
                    int dr = abs((int)fast_buf[i * 4 + 2] - (int)fb_px[i * 4 + 2]);
                    abs_sum += (double)(db + dg + dr);
                    int mx = db > dg ? db : dg;
                    if (dr > mx) mx = dr;
                    if (mx > 24) diff24++;
                }
                double mae = abs_sum / ((double)total_px * 3.0);
                double pct = ((double)diff24 * 100.0) / (double)total_px;
                if (out_mae) *out_mae = mae;
                if (out_pct_diff24) *out_pct_diff24 = pct;
                if (!out_mae) {
                    bt_log(h_out, "compare-fallback p.%d (%dx%d): MAE=%.3f/255 diff>24=%.2f%%\n",
                           page_idx + 1, w, h, mae, pct);
                }
                rc = 0;
            }
        }
        fallback_client_destroy(fc);
    }
    free(fast_buf);
    return rc;
}
