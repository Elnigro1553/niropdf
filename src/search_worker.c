#include "common.h"
#include "mupdf/fitz.h"
#include "mupdf/pdf.h"

/*
 * Ephemeral search worker process.
 * Invoked as: niropdf.exe --search-worker <pdf_path> <query_utf8_hex> <start_page> <match_case>
 * Streams compact 20-byte SearchMatch structs over binary stdout pipe and calls ExitProcess(0),
 * guaranteeing 100% RAM reclamation by the Windows kernel when the search finishes.
 */

typedef struct CharBuf {
    uint32_t *norm;
    fz_quad *quads;
    size_t len;
    size_t cap;
} CharBuf;

static bool charbuf_reserve(CharBuf *cb, size_t need) {
    if (need <= cb->cap) return true;
    size_t ncap = cb->cap ? cb->cap : 4096;
    while (ncap < need) ncap *= 2;
    uint32_t *nn = (uint32_t *)realloc(cb->norm, ncap * sizeof(uint32_t));
    if (!nn) return false;
    cb->norm = nn;
    fz_quad *nq = (fz_quad *)realloc(cb->quads, ncap * sizeof(fz_quad));
    if (!nq) return false;
    cb->quads = nq;
    cb->cap = ncap;
    return true;
}

static bool charbuf_push(CharBuf *cb, uint32_t c, fz_quad q) {
    if (!charbuf_reserve(cb, cb->len + 1)) return false;
    cb->norm[cb->len] = c;
    cb->quads[cb->len] = q;
    cb->len++;
    return true;
}

static bool write_all(HANDLE h_out, const void *buf, DWORD bytes) {
    const uint8_t *p = (const uint8_t *)buf;
    while (bytes > 0) {
        DWORD written = 0;
        if (!WriteFile(h_out, p, bytes, &written, NULL) || written == 0)
            return false;
        p += written;
        bytes -= written;
    }
    return true;
}

static bool send_packet(HANDLE h_out, SearchPktType type, uint32_t count, uint32_t page_done, const SearchMatch *matches) {
    SearchIpcPacketHeader hdr;
    hdr.magic = NIRO_IPC_MAGIC;
    hdr.type = (uint32_t)type;
    hdr.count = count;
    hdr.page_done = page_done;
    if (!write_all(h_out, &hdr, sizeof(hdr)))
        return false;
    if (count > 0 && matches) {
        if (!write_all(h_out, matches, count * (DWORD)sizeof(SearchMatch)))
            return false;
    }
    return true;
}

static size_t build_normalized_query(const wchar_t *query_w, bool match_case, uint32_t **out_q) {
    size_t wlen = wcslen(query_w);
    uint32_t *q = (uint32_t *)malloc((wlen + 1) * sizeof(uint32_t));
    if (!q) return 0;

    size_t qlen = 0;
    bool last_space = true; /* trim leading spaces */
    for (size_t i = 0; i < wlen; i++) {
        uint32_t cp = (uint32_t)query_w[i];
        if (cp >= 0xD800 && cp <= 0xDBFF && i + 1 < wlen) {
            uint32_t lo = (uint32_t)query_w[i + 1];
            if (lo >= 0xDC00 && lo <= 0xDFFF) {
                cp = 0x10000 + (((cp - 0xD800) << 10) | (lo - 0xDC00));
                i++;
            }
        }
        if (cp == 0 || cp == 0x00AD) continue;
        if (niro_is_space(cp)) {
            if (!last_space) {
                q[qlen++] = ' ';
                last_space = true;
            }
            continue;
        }
        last_space = false;
        q[qlen++] = niro_normalize_char(cp, match_case);
    }
    while (qlen > 0 && q[qlen - 1] == ' ') qlen--;
    *out_q = q;
    return qlen;
}

static fz_rect quad_to_rect(fz_quad q) {
    fz_rect r;
    r.x0 = q.ul.x; if (q.ur.x < r.x0) r.x0 = q.ur.x; if (q.ll.x < r.x0) r.x0 = q.ll.x; if (q.lr.x < r.x0) r.x0 = q.lr.x;
    r.y0 = q.ul.y; if (q.ur.y < r.y0) r.y0 = q.ur.y; if (q.ll.y < r.y0) r.y0 = q.ll.y; if (q.lr.y < r.y0) r.y0 = q.lr.y;
    r.x1 = q.ul.x; if (q.ur.x > r.x1) r.x1 = q.ur.x; if (q.ll.x > r.x1) r.x1 = q.ll.x; if (q.lr.x > r.x1) r.x1 = q.lr.x;
    r.y1 = q.ul.y; if (q.ur.y > r.y1) r.y1 = q.ur.y; if (q.ll.y > r.y1) r.y1 = q.ll.y; if (q.lr.y > r.y1) r.y1 = q.lr.y;
    return r;
}

static bool worker_open_ctx_and_doc(
    NiroMuHeap *mu_heap,
    fz_alloc_context *mu_alloc,
    fz_context **out_ctx,
    fz_document **out_doc,
    const char *pdf_path_u8,
    int32_t *out_page_count)
{
    mu_heap->heap = HeapCreate(0, 0, 0);
    mu_heap->live_bytes = 0;
    mu_heap->peak_bytes = 0;
    if (!mu_heap->heap) return false;

    mu_alloc->user = mu_heap;
    mu_alloc->malloc = niro_mu_malloc;
    mu_alloc->realloc = niro_mu_realloc;
    mu_alloc->free = niro_mu_free;

    fz_context *ctx = fz_new_context(mu_alloc, NULL, NIRO_WORKER_STORE_BYTES);
    if (!ctx) {
        HeapDestroy(mu_heap->heap);
        mu_heap->heap = NULL;
        return false;
    }
    fz_register_document_handlers(ctx);

    fz_document *doc = NULL;
    int32_t page_count = 0;
    fz_try(ctx) {
        doc = fz_open_document(ctx, pdf_path_u8);
        page_count = fz_count_pages(ctx, doc);
    }
    fz_catch(ctx) {
        if (doc) fz_drop_document(ctx, doc);
        doc = NULL;
    }
    if (!doc || page_count <= 0) {
        fz_drop_context(ctx);
        HeapDestroy(mu_heap->heap);
        mu_heap->heap = NULL;
        return false;
    }

    *out_ctx = ctx;
    *out_doc = doc;
    if (out_page_count) *out_page_count = page_count;
    return true;
}

static void worker_close_ctx_and_doc(NiroMuHeap *mu_heap, fz_context **ctx, fz_document **doc) {
    if (*doc && *ctx) {
        fz_drop_document(*ctx, *doc);
        *doc = NULL;
    }
    if (*ctx) {
        fz_drop_context(*ctx);
        *ctx = NULL;
    }
    if (mu_heap->heap) {
        HeapDestroy(mu_heap->heap);
        mu_heap->heap = NULL;
    }
    mu_heap->live_bytes = 0;
}

static void worker_purge_caches(NiroMuHeap *mu_heap, fz_context *ctx, fz_document *doc) {
    if (!ctx) return;
    fz_empty_store(ctx);
    fz_purge_glyph_cache(ctx);
    if (doc) {
        pdf_document *pdoc = pdf_specifics(ctx, doc);
        if (pdoc) {
            pdf_clear_xref(ctx, pdoc);
            pdf_clear_xref(ctx, pdoc);
        }
    }
    if (mu_heap->heap) HeapCompact(mu_heap->heap, 0);
}

int run_search_worker(int argc, wchar_t **argv) {
    HANDLE h_out = GetStdHandle(STD_OUTPUT_HANDLE);
    if (!h_out || h_out == INVALID_HANDLE_VALUE)
        return 1;

    if (argc < 6) {
        send_packet(h_out, SEARCH_PKT_ERROR, 0, 0, NULL);
        return 1;
    }

    const wchar_t *pdf_path_w = argv[2];
    const wchar_t *query_hex  = argv[3];
    int32_t start_page        = (int32_t)_wtoi(argv[4]);
    bool match_case           = (_wtoi(argv[5]) != 0);

    char *pdf_path_u8 = niro_wide_to_utf8(pdf_path_w);
    char *query_u8 = niro_hex_decode_utf8(query_hex);
    wchar_t *query_w = query_u8 ? niro_utf8_to_wide(query_u8) : NULL;
    free(query_u8);

    if (!pdf_path_u8 || !query_w) {
        free(pdf_path_u8);
        free(query_w);
        send_packet(h_out, SEARCH_PKT_ERROR, 0, 0, NULL);
        return 1;
    }

    uint32_t *qnorm = NULL;
    size_t qlen = build_normalized_query(query_w, match_case, &qnorm);
    free(query_w);

    if (qlen == 0) {
        free(qnorm);
        free(pdf_path_u8);
        send_packet(h_out, SEARCH_PKT_DONE, 0, 0, NULL);
        return 0;
    }

    NiroMuHeap mu_heap = {0};
    fz_alloc_context mu_alloc = {0};
    fz_context *ctx = NULL;
    fz_document *doc = NULL;
    int32_t page_count = 0;

    if (!worker_open_ctx_and_doc(&mu_heap, &mu_alloc, &ctx, &doc, pdf_path_u8, &page_count)) {
        free(qnorm);
        free(pdf_path_u8);
        send_packet(h_out, SEARCH_PKT_ERROR, 0, 0, NULL);
        return 1;
    }

    if (start_page < 0 || start_page >= page_count)
        start_page = 0;

    if (!send_packet(h_out, SEARCH_PKT_HEADER, 0, (uint32_t)page_count, NULL)) {
        worker_close_ctx_and_doc(&mu_heap, &ctx, &doc);
        free(qnorm);
        free(pdf_path_u8);
        return 0;
    }

    worker_purge_caches(&mu_heap, ctx, doc);

    CharBuf cb = {0};
    charbuf_reserve(&cb, 8192);

    SearchMatch batch[64];
    uint32_t batch_count = 0;
    bool sent_first = false;
    bool pipe_ok = true;

    fz_stext_options opts;
    memset(&opts, 0, sizeof(opts));
    opts.flags = FZ_STEXT_DEHYPHENATE; /* NO FZ_STEXT_PRESERVE_IMAGES => skip image decode */

    for (int32_t step = 0; step < page_count && pipe_ok; step++) {
        int32_t pidx = (start_page + step) % page_count;

        /* Periodically destroy & recreate the private MuPDF heap to return 100% of fragmented pages to Windows */
        if (step > 0 && (step % NIRO_SEARCH_RECYCLE_PAGES) == 0) {
            worker_close_ctx_and_doc(&mu_heap, &ctx, &doc);
            HeapCompact(GetProcessHeap(), 0);
            if (!worker_open_ctx_and_doc(&mu_heap, &mu_alloc, &ctx, &doc, pdf_path_u8, NULL)) {
                break;
            }
        }

        cb.len = 0;
        fz_page *page = NULL;
        fz_stext_page *stext = NULL;
        fz_device *dev = NULL;

        fz_try(ctx) {
            page = fz_load_page(ctx, doc, pidx);
            fz_rect pbox = fz_bound_page(ctx, page);
            stext = fz_new_stext_page(ctx, pbox);
            dev = fz_new_stext_device(ctx, stext, &opts);
            fz_run_page_contents(ctx, page, dev, fz_identity, NULL);
            fz_close_device(ctx, dev);

            bool last_space = true;
            for (fz_stext_block *blk = stext->first_block; blk; blk = blk->next) {
                if (blk->type != FZ_STEXT_BLOCK_TEXT) continue;
                for (fz_stext_line *ln = blk->u.t.first_line; ln; ln = ln->next) {
                    for (fz_stext_char *ch = ln->first_char; ch; ch = ch->next) {
                        uint32_t cp = (uint32_t)ch->c;
                        if (cp == 0 || cp == 0x00AD) continue;
                        if (niro_is_space(cp)) {
                            if (!last_space) {
                                charbuf_push(&cb, ' ', ch->quad);
                                last_space = true;
                            }
                            continue;
                        }
                        last_space = false;
                        charbuf_push(&cb, niro_normalize_char(cp, match_case), ch->quad);
                    }
                    if (!last_space) {
                        fz_quad zero_q = {0};
                        charbuf_push(&cb, ' ', zero_q);
                        last_space = true;
                    }
                }
            }
        }
        fz_always(ctx) {
            fz_drop_device(ctx, dev);
            fz_drop_stext_page(ctx, stext);
            fz_drop_page(ctx, page);
        }
        fz_catch(ctx) {
            /* Skip corrupt page and keep scanning */
        }

        if (cb.len >= qlen) {
            size_t limit = cb.len - qlen;
            uint32_t first_q = qnorm[0];
            for (size_t i = 0; i <= limit; ) {
                if (cb.norm[i] == first_q &&
                    (qlen == 1 || memcmp(&cb.norm[i], qnorm, qlen * sizeof(uint32_t)) == 0))
                {
                    /* Merge consecutive quads on same baseline into 1 SearchMatch rect */
                    fz_rect mr = quad_to_rect(cb.quads[i]);
                    for (size_t j = 1; j < qlen; j++) {
                        fz_rect cr = quad_to_rect(cb.quads[i + j]);
                        if (cr.x1 <= cr.x0 && cr.y1 <= cr.y0) continue;
                        /* If jumped to a new line, flush current rect and start next */
                        if (fabsf(cr.y0 - mr.y0) > (mr.y1 - mr.y0) * 0.8f && (mr.x1 > mr.x0)) {
                            SearchMatch m = { pidx, mr.x0, mr.y0, mr.x1, mr.y1 };
                            batch[batch_count++] = m;
                            if (!sent_first || batch_count == 64) {
                                pipe_ok = send_packet(h_out, SEARCH_PKT_MATCHES, batch_count, (uint32_t)(step + 1), batch);
                                batch_count = 0;
                                sent_first = true;
                                if (!pipe_ok) break;
                            }
                            mr = cr;
                        } else {
                            if (cr.x0 < mr.x0) mr.x0 = cr.x0;
                            if (cr.y0 < mr.y0) mr.y0 = cr.y0;
                            if (cr.x1 > mr.x1) mr.x1 = cr.x1;
                            if (cr.y1 > mr.y1) mr.y1 = cr.y1;
                        }
                    }
                    if (!pipe_ok) break;

                    SearchMatch m = { pidx, mr.x0, mr.y0, mr.x1, mr.y1 };
                    batch[batch_count++] = m;
                    if (!sent_first || batch_count == 64) {
                        pipe_ok = send_packet(h_out, SEARCH_PKT_MATCHES, batch_count, (uint32_t)(step + 1), batch);
                        batch_count = 0;
                        sent_first = true;
                        if (!pipe_ok) break;
                    }
                    i += qlen;
                } else {
                    i++;
                }
            }
        }

        if (((step + 1) % NIRO_SEARCH_EMPTY_STORE_PAGES) == 0) {
            worker_purge_caches(&mu_heap, ctx, doc);
            if (batch_count > 0 && pipe_ok) {
                pipe_ok = send_packet(h_out, SEARCH_PKT_MATCHES, batch_count, (uint32_t)(step + 1), batch);
                batch_count = 0;
            } else if (pipe_ok) {
                pipe_ok = send_packet(h_out, SEARCH_PKT_PROGRESS, 0, (uint32_t)(step + 1), NULL);
            }
        }
    }

    if (pipe_ok && batch_count > 0) {
        pipe_ok = send_packet(h_out, SEARCH_PKT_MATCHES, batch_count, (uint32_t)page_count, batch);
    }
    if (pipe_ok) {
        send_packet(h_out, SEARCH_PKT_DONE, 0, (uint32_t)page_count, NULL);
    }

    free(cb.norm);
    free(cb.quads);
    worker_close_ctx_and_doc(&mu_heap, &ctx, &doc);
    free(qnorm);
    free(pdf_path_u8);
    return 0;
}
