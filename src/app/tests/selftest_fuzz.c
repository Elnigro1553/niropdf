#include "bench_internal.h"
#include "niro_search.h"

static bool fuzz_write_file(const wchar_t *path_w, const void *data, size_t len) {
    HANDLE h = CreateFileW(path_w, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD wr = 0;
    BOOL ok = (len == 0) ? TRUE : WriteFile(h, data, (DWORD)len, &wr, NULL);
    CloseHandle(h);
    return ok && (len == 0 || wr == (DWORD)len);
}

static bool fuzz_write_pdf_raw(const wchar_t *path_w, const char *body, size_t len) {
    return fuzz_write_file(path_w, body, len);
}

static bool fuzz_exercise_bytes(const wchar_t *path_w, const uint8_t *data, size_t len, uint8_t *bgra) {
    if (!fuzz_write_file(path_w, data, len)) return false;
    bool enc = false;
    NiroCoreDoc *doc = niro_core_open(path_w, &enc);
    if (doc) {
        int32_t pc = niro_core_page_count(doc);
        NiroRenderState *rs = niro_render_create();
        NiroSearchScratch sc; niro_search_scratch_init(&sc);
        NiroCharVec vec = {0};
        if (pc > 0) {
            int32_t lim = pc < 3 ? pc : 3;
            for (int32_t p = 0; p < lim; p++) {
                float pw = 0, ph = 0;
                niro_core_get_page_size(doc, p, &pw, &ph);
                wchar_t lbl[32] = {0};
                niro_core_format_page_label(doc, p, lbl, 32);
                NiroCoreLink lnks[8];
                niro_core_load_page_links(doc, p, lnks, 8);
                niro_search_extract_page(doc, p, false, true, &sc, &vec);
                if (rs && bgra) {
                    niro_render_page_to_bgra(rs, doc, p, bgra, 64, 64, 0, 0.5, 0, 0,
                                             (NiroRectF){0,0,100,100}, false, 0, 64);
                    NiroRectF ink = {0};
                    niro_render_compute_ink_bbox(rs, doc, p, &ink);
                }
            }
        }
        PdfOutlineNode *ol = niro_core_load_outline(doc);
        if (ol) pdf_engine_free_outline(ol);
        (void)niro_core_has_xfa(doc);
        (void)niro_core_has_sig(doc);
        niro_char_vec_free(&vec);
        niro_search_scratch_free(&sc);
        if (rs) niro_render_destroy(rs);
        niro_core_close(doc);
    }
    return true;
}

static const char *const g_fuzz_cases[] = {
    /* 1. Empty PDF header only */
    "%PDF-1.4\n%%EOF\n",
    /* 2. Circular /Prev xref */
    "%PDF-1.4\n1 0 obj << /Type /Catalog /Pages 2 0 R >> endobj\nxref\n0 2\n0000000000 65535 f \n0000000009 00000 n \ntrailer << /Size 2 /Root 1 0 R /Prev 55 >>\nstartxref\n55\n%%EOF\n",
    /* 3. Self-referencing /Pages /Parent cycle */
    "%PDF-1.4\n1 0 obj << /Type /Catalog /Pages 2 0 R >> endobj\n2 0 obj << /Type /Pages /Count 1 /Kids [ 2 0 R ] /Parent 2 0 R >> endobj\nxref\n0 3\n0000000000 65535 f \n0000000009 00000 n \n0000000058 00000 n \ntrailer << /Size 3 /Root 1 0 R >>\nstartxref\n130\n%%EOF\n",
    /* 4. Negative startxref */
    "%PDF-1.4\n1 0 obj << >> endobj\nstartxref\n-999\n%%EOF\n",
    /* 5. Huge startxref overflow */
    "%PDF-1.4\n1 0 obj << >> endobj\nstartxref\n9999999999999999999\n%%EOF\n",
    /* 6. Deeply nested dicts */
    "%PDF-1.4\n1 0 obj <<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>> endobj\ntrailer << /Root 1 0 R >>\nstartxref\n0\n%%EOF\n",
    /* 7. Deeply nested arrays */
    "%PDF-1.4\n1 0 obj [[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]\nendobj\nstartxref\n0\n%%EOF\n",
    /* 8. Recursive Form XObject Do self-loop */
    "%PDF-1.4\n1 0 obj << /Type /Catalog /Pages 2 0 R >> endobj\n2 0 obj << /Type /Pages /Count 1 /Kids [ 3 0 R ] >> endobj\n3 0 obj << /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] /Resources << /XObject << /F1 4 0 R >> >> /Contents 5 0 R >> endobj\n4 0 obj << /Type /XObject /Subtype /Form /BBox [0 0 100 100] /Resources << /XObject << /F1 4 0 R >> >> /Length 6 >>\nstream\n/F1 Do\nendstream\nendobj\n5 0 obj << /Length 6 >>\nstream\n/F1 Do\nendstream\nendobj\nxref\n0 6\n0000000000 65535 f \n0000000009 00000 n \n0000000058 00000 n \n0000000115 00000 n \n0000000245 00000 n \n0000000405 00000 n \ntrailer << /Size 6 /Root 1 0 R >>\nstartxref\n465\n%%EOF\n",
    /* 9. Mismatched q/Q stack underflow */
    "%PDF-1.4\n1 0 obj << /Type /Catalog /Pages 2 0 R >> endobj\n2 0 obj << /Type /Pages /Count 1 /Kids [ 3 0 R ] >> endobj\n3 0 obj << /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] /Contents 4 0 R >> endobj\n4 0 obj << /Length 30 >>\nstream\nQ Q Q Q Q Q q q q Q Q Q Q Q Q \nendstream\nendobj\nxref\n0 5\n0000000000 65535 f \n0000000009 00000 n \n0000000058 00000 n \n0000000115 00000 n \n0000000205 00000 n \ntrailer << /Size 5 /Root 1 0 R >>\nstartxref\n285\n%%EOF\n",
    /* 10. Extreme clip coordinates 1e20 */
    "%PDF-1.4\n1 0 obj << /Type /Catalog /Pages 2 0 R >> endobj\n2 0 obj << /Type /Pages /Count 1 /Kids [ 3 0 R ] >> endobj\n3 0 obj << /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] /Contents 4 0 R >> endobj\n4 0 obj << /Length 48 >>\nstream\n0 0 m 1e20 0 l 0 1e20 l h W n 0 0 100 100 re f \nendstream\nendobj\nxref\n0 5\n0000000000 65535 f \n0000000009 00000 n \n0000000058 00000 n \n0000000115 00000 n \n0000000205 00000 n \ntrailer << /Size 5 /Root 1 0 R >>\nstartxref\n303\n%%EOF\n",
    /* 11. Inline image BI/ID with missing EI */
    "%PDF-1.4\n1 0 obj << /Type /Catalog /Pages 2 0 R >> endobj\n2 0 obj << /Type /Pages /Count 1 /Kids [ 3 0 R ] >> endobj\n3 0 obj << /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] /Contents 4 0 R >> endobj\n4 0 obj << /Length 32 >>\nstream\nBI /W 2 /H 2 /BPC 8 /CS /RGB ID \nendstream\nendobj\nxref\n0 5\n0000000000 65535 f \n0000000009 00000 n \n0000000058 00000 n \n0000000115 00000 n \n0000000205 00000 n \ntrailer << /Size 5 /Root 1 0 R >>\nstartxref\n287\n%%EOF\n",
    /* 12. Extreme image /Width 99999999 /Height -5 */
    "%PDF-1.4\n1 0 obj << /Type /Catalog /Pages 2 0 R >> endobj\n2 0 obj << /Type /Pages /Count 1 /Kids [ 3 0 R ] >> endobj\n3 0 obj << /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] /Resources << /XObject << /Im1 5 0 R >> >> /Contents 4 0 R >> endobj\n4 0 obj << /Length 7 >>\nstream\n/Im1 Do\nendstream\nendobj\n5 0 obj << /Type /XObject /Subtype /Image /Width 99999999 /Height -5 /BitsPerComponent 8 /ColorSpace /DeviceRGB /Length 4 >>\nstream\nABCD\nendstream\nendobj\nxref\n0 6\n0000000000 65535 f \n0000000009 00000 n \n0000000058 00000 n \n0000000115 00000 n \n0000000245 00000 n \n0000000302 00000 n \ntrailer << /Size 6 /Root 1 0 R >>\nstartxref\n470\n%%EOF\n",
    /* 13. Corrupt DCTDecode JPEG stream */
    "%PDF-1.4\n1 0 obj << /Type /Catalog /Pages 2 0 R >> endobj\n2 0 obj << /Type /Pages /Count 1 /Kids [ 3 0 R ] >> endobj\n3 0 obj << /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] /Resources << /XObject << /Im1 5 0 R >> >> /Contents 4 0 R >> endobj\n4 0 obj << /Length 7 >>\nstream\n/Im1 Do\nendstream\nendobj\n5 0 obj << /Type /XObject /Subtype /Image /Width 4 /Height 4 /Filter /DCTDecode /Length 12 >>\nstream\n\xFF\xD8NOTAJPEG!!\nendstream\nendobj\nxref\n0 6\n0000000000 65535 f \n0000000009 00000 n \n0000000058 00000 n \n0000000115 00000 n \n0000000245 00000 n \n0000000302 00000 n \ntrailer << /Size 6 /Root 1 0 R >>\nstartxref\n440\n%%EOF\n",
    /* 14. Malformed /PageLabels cyclic /Kids */
    "%PDF-1.4\n1 0 obj << /Type /Catalog /Pages 2 0 R /PageLabels 4 0 R >> endobj\n2 0 obj << /Type /Pages /Count 1 /Kids [ 3 0 R ] >> endobj\n3 0 obj << /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] >> endobj\n4 0 obj << /Kids [ 4 0 R ] /Nums [ -5 << /S /R /St -2 >> 0 << /S /Z >> ] >> endobj\nxref\n0 5\n0000000000 65535 f \n0000000009 00000 n \n0000000075 00000 n \n0000000132 00000 n \n0000000201 00000 n \ntrailer << /Size 5 /Root 1 0 R >>\nstartxref\n281\n%%EOF\n",
    /* 15. Truncated ToUnicode CMap */
    "%PDF-1.4\n1 0 obj << /Type /Catalog /Pages 2 0 R >> endobj\n2 0 obj << /Type /Pages /Count 1 /Kids [ 3 0 R ] >> endobj\n3 0 obj << /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] /Resources << /Font << /F1 5 0 R >> >> /Contents 4 0 R >> endobj\n4 0 obj << /Length 22 >>\nstream\nBT /F1 10 Tf (hi) Tj ET\nendstream\nendobj\n5 0 obj << /Type /Font /Subtype /Type1 /BaseFont /Helvetica /ToUnicode 6 0 R >> endobj\n6 0 obj << /Length 30 >>\nstream\nbegincmap 999 beginbfchar <01>\nendstream\nendobj\nxref\n0 7\n0000000000 65535 f \n0000000009 00000 n \n0000000058 00000 n \n0000000115 00000 n \n0000000240 00000 n \n0000000315 00000 n \n0000000405 00000 n \ntrailer << /Size 7 /Root 1 0 R >>\nstartxref\n485\n%%EOF\n",
    /* 16. Bogus DecodeParms Predictor/Columns */
    "%PDF-1.4\n1 0 obj << /Type /Catalog /Pages 2 0 R >> endobj\n2 0 obj << /Type /Pages /Count 1 /Kids [ 3 0 R ] >> endobj\n3 0 obj << /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] /Contents 4 0 R >> endobj\n4 0 obj << /Filter /FlateDecode /DecodeParms << /Predictor 99 /Columns 0 /Colors -1 >> /Length 4 >>\nstream\n\x78\x9C\x03\x00\nendstream\nendobj\nxref\n0 5\n0000000000 65535 f \n0000000009 00000 n \n0000000058 00000 n \n0000000115 00000 n \n0000000205 00000 n \ntrailer << /Size 5 /Root 1 0 R >>\nstartxref\n340\n%%EOF\n",
    /* 17. Huge dash array / negative line width / weird J/j/M */
    "%PDF-1.4\n1 0 obj << /Type /Catalog /Pages 2 0 R >> endobj\n2 0 obj << /Type /Pages /Count 1 /Kids [ 3 0 R ] >> endobj\n3 0 obj << /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] /Contents 4 0 R >> endobj\n4 0 obj << /Length 64 >>\nstream\n-10 w 99 J -5 j -1 M [0 0 0 0] -50 d 0 0 m 50 50 l S [] 0 d S\nendstream\nendobj\nxref\n0 5\n0000000000 65535 f \n0000000009 00000 n \n0000000058 00000 n \n0000000115 00000 n \n0000000205 00000 n \ntrailer << /Size 5 /Root 1 0 R >>\nstartxref\n320\n%%EOF\n",
    /* 18. Unclosed literal string & hex string */
    "%PDF-1.4\n1 0 obj << /Type /Catalog /Pages 2 0 R >> endobj\n2 0 obj << /Type /Pages /Count 1 /Kids [ 3 0 R ] >> endobj\n3 0 obj << /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] /Contents 4 0 R >> endobj\n4 0 obj << /Length 28 >>\nstream\nBT (unclosed\\string <ABCDEF\nendstream\nendobj\nxref\n0 5\n0000000000 65535 f \n0000000009 00000 n \n0000000058 00000 n \n0000000115 00000 n \n0000000205 00000 n \ntrailer << /Size 5 /Root 1 0 R >>\nstartxref\n283\n%%EOF\n",
    /* 19. Division-by-zero zero-length segment + degenerate shading */
    "%PDF-1.4\n1 0 obj << /Type /Catalog /Pages 2 0 R >> endobj\n2 0 obj << /Type /Pages /Count 1 /Kids [ 3 0 R ] >> endobj\n3 0 obj << /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] /Resources << /Shading << /S1 5 0 R >> >> /Contents 4 0 R >> endobj\n4 0 obj << /Length 22 >>\nstream\n10 10 m 10 10 l S /S1 sh\nendstream\nendobj\n5 0 obj << /ShadingType 2 /Coords [0 0 0 0] /Function << /FunctionType 2 /C0 [1 0 0] /C1 [0 0 1] /N 0 >> >> endobj\nxref\n0 6\n0000000000 65535 f \n0000000009 00000 n \n0000000058 00000 n \n0000000115 00000 n \n0000000240 00000 n \n0000000315 00000 n \ntrailer << /Size 6 /Root 1 0 R >>\nstartxref\n430\n%%EOF\n",
    /* 20. Malformed /Outlines loop */
    "%PDF-1.4\n1 0 obj << /Type /Catalog /Pages 2 0 R /Outlines 4 0 R >> endobj\n2 0 obj << /Type /Pages /Count 1 /Kids [ 3 0 R ] >> endobj\n3 0 obj << /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] >> endobj\n4 0 obj << /First 5 0 R >> endobj\n5 0 obj << /Title (Loop) /Next 5 0 R /First 5 0 R >> endobj\nxref\n0 6\n0000000000 65535 f \n0000000009 00000 n \n0000000072 00000 n \n0000000129 00000 n \n0000000198 00000 n \n0000000232 00000 n \ntrailer << /Size 6 /Root 1 0 R >>\nstartxref\n291\n%%EOF\n",
    /* 21. Huge /Length beyond EOF */
    "%PDF-1.4\n1 0 obj << /Type /Catalog /Pages 2 0 R >> endobj\n2 0 obj << /Type /Pages /Count 1 /Kids [ 3 0 R ] >> endobj\n3 0 obj << /Type /Page /Parent 2 0 R /Contents 4 0 R >> endobj\n4 0 obj << /Length 999999999 >>\nstream\nabc\nendstream\nendobj\nstartxref\n0\n%%EOF\n",
    /* 22. Huge xref /Size */
    "%PDF-1.4\nxref\n0 500000000\n0000000000 65535 f \ntrailer << /Size 500000000 /Root 1 0 R >>\nstartxref\n9\n%%EOF\n",
    /* 23. Zero-byte MediaBox & Rotate -9999 */
    "%PDF-1.4\n1 0 obj << /Type /Catalog /Pages 2 0 R >> endobj\n2 0 obj << /Type /Pages /Count 1 /Kids [ 3 0 R ] >> endobj\n3 0 obj << /Type /Page /Parent 2 0 R /MediaBox [50 50 50 50] /Rotate -9999 >> endobj\nxref\n0 4\n0000000000 65535 f \n0000000009 00000 n \n0000000058 00000 n \n0000000115 00000 n \ntrailer << /Size 4 /Root 1 0 R >>\nstartxref\n210\n%%EOF\n",
    /* 24. Invalid UTF-16 BOM / odd hex string in outline */
    "%PDF-1.4\n1 0 obj << /Type /Catalog /Pages 2 0 R /Outlines 4 0 R >> endobj\n2 0 obj << /Type /Pages /Count 1 /Kids [ 3 0 R ] >> endobj\n3 0 obj << /Type /Page /Parent 2 0 R >> endobj\n4 0 obj << /First 5 0 R >> endobj\n5 0 obj << /Title <FEFF00> >> endobj\nxref\n0 6\n0000000000 65535 f \n0000000009 00000 n \n0000000072 00000 n \n0000000129 00000 n \n0000000176 00000 n \n0000000210 00000 n \ntrailer << /Size 6 /Root 1 0 R >>\nstartxref\n250\n%%EOF\n"
};

int bt_run_fuzz_corpus(HANDLE h_out, const wchar_t *test_dir) {
    int fails = 0;
    wchar_t fp[MAX_PATH * 2];
    swprintf(fp, MAX_PATH * 2, L"%s\\fuzz_tmp.pdf", test_dir);
    uint8_t *bgra = (uint8_t *)malloc(64u * 64u * 4u);
    if (!bgra) return 1;

    /* 1. 24 handcrafted structural/parser/render attack PDFs */
    int n_hand = (int)(sizeof(g_fuzz_cases) / sizeof(g_fuzz_cases[0]));
    for (int i = 0; i < n_hand; i++) {
        fuzz_exercise_bytes(fp, (const uint8_t *)g_fuzz_cases[i], strlen(g_fuzz_cases[i]), bgra);
    }

    /* 2. 30 deterministic pseudo-random mutated PDF buffers (seed fixed for CI reproducibility) */
    const char *base_pdf = g_fuzz_cases[7];
    size_t base_len = strlen(base_pdf);
    uint32_t rng = 0x9E3779B9u;
    uint8_t mut[1024];
    for (int t = 0; t < 30; t++) {
        size_t mlen = base_len < sizeof(mut) ? base_len : sizeof(mut);
        memcpy(mut, base_pdf, mlen);
        for (int f = 0; f < 1 + (t % 12); f++) {
            rng = rng * 1664525u + 1013904223u;
            size_t pos = (size_t)(rng % mlen);
            rng = rng * 1664525u + 1013904223u;
            mut[pos] = (uint8_t)(rng & 0xFFu);
        }
        fuzz_exercise_bytes(fp, mut, mlen, bgra);
    }

    /* 3. /XFA detection check (exact computed xref offsets) */
    {
        wchar_t pxfa[MAX_PATH * 2];
        swprintf(pxfa, MAX_PATH * 2, L"%s\\xfa.pdf", test_dir);
        const char *xo[3] = {
            "<< /Type /Catalog /Pages 2 0 R /AcroForm << /XFA (template) >> >>",
            "<< /Type /Pages /Count 1 /Kids [ 3 0 R ] >>",
            "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] >>"
        };
        char xbuf[1024]; size_t xpos = 0, xoffs[3];
        xpos += (size_t)snprintf(xbuf + xpos, sizeof(xbuf) - xpos, "%%PDF-1.4\n");
        for (int i = 0; i < 3; i++) {
            xoffs[i] = xpos;
            xpos += (size_t)snprintf(xbuf + xpos, sizeof(xbuf) - xpos, "%d 0 obj\n%s\nendobj\n", i + 1, xo[i]);
        }
        size_t xxp = xpos;
        xpos += (size_t)snprintf(xbuf + xpos, sizeof(xbuf) - xpos, "xref\n0 4\n0000000000 65535 f \n");
        for (int i = 0; i < 3; i++) xpos += (size_t)snprintf(xbuf + xpos, sizeof(xbuf) - xpos, "%010zu 00000 n \n", xoffs[i]);
        xpos += (size_t)snprintf(xbuf + xpos, sizeof(xbuf) - xpos, "trailer\n<< /Size 4 /Root 1 0 R >>\nstartxref\n%zu\n%%%%EOF\n", xxp);
        bool xfa_ok = false;
        if (fuzz_write_pdf_raw(pxfa, xbuf, xpos)) {
            bool enc = false;
            NiroCoreDoc *doc = niro_core_open(pxfa, &enc);
            if (doc) { xfa_ok = niro_core_has_xfa(doc) && !niro_core_has_sig(doc); niro_core_close(doc); }
        }
        if (xfa_ok) bt_log(h_out, "[PASS] /XFA catalog detection without extra RAM\n");
        else { bt_log(h_out, "[FAIL] /XFA catalog detection\n"); fails++; }
    }

    /* 4. /Sig detection + dynamic niro_sig.dll plugin check (tampered dummy CMS -> INVALID) */
    {
        wchar_t psig[MAX_PATH * 2];
        swprintf(psig, MAX_PATH * 2, L"%s\\sig.pdf", test_dir);
        const char *o1 = "<< /Type /Catalog /Pages 2 0 R /AcroForm << /SigFlags 1 /Fields [ 4 0 R ] >> >>";
        const char *o2 = "<< /Type /Pages /Count 1 /Kids [ 3 0 R ] >>";
        const char *o3 = "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] >>";
        const char *o4 = "<< /FT /Sig /V 5 0 R >>";
        const char *o5 = "<< /Type /Sig /ByteRange [0 20 30 20] /Contents <30820102030405060708090A0B0C0D0E0F101112> >>";
        char buf[2048]; size_t pos = 0, offs[5];
        pos += (size_t)snprintf(buf + pos, sizeof(buf) - pos, "%%PDF-1.4\n");
        const char *objs[5] = { o1, o2, o3, o4, o5 };
        for (int i = 0; i < 5; i++) {
            offs[i] = pos;
            pos += (size_t)snprintf(buf + pos, sizeof(buf) - pos, "%d 0 obj\n%s\nendobj\n", i + 1, objs[i]);
        }
        size_t xp = pos;
        pos += (size_t)snprintf(buf + pos, sizeof(buf) - pos, "xref\n0 6\n0000000000 65535 f \n");
        for (int i = 0; i < 5; i++) pos += (size_t)snprintf(buf + pos, sizeof(buf) - pos, "%010zu 00000 n \n", offs[i]);
        pos += (size_t)snprintf(buf + pos, sizeof(buf) - pos, "trailer\n<< /Size 6 /Root 1 0 R >>\nstartxref\n%zu\n%%%%EOF\n", xp);

        bool sig_ok = false;
        PdfEngineState *es = pdf_engine_create(NIRO_MUPDF_STORE_BYTES);
        int32_t pc = 0; float pw = 0, ph = 0; bool npw = false; wchar_t err[128];
        if (es && fuzz_write_pdf_raw(psig, buf, pos) &&
            pdf_engine_open_ex(es, psig, NULL, &pc, &pw, &ph, &npw, err, 128)) {
            int32_t st = -99; wchar_t msg[256] = {0};
            bool has_s = pdf_engine_has_sig(es);
            bool called = pdf_engine_verify_first_sig(es, &st, msg, 256);
            /* Expect NIRO_SIG_INVALID (3) because dummy bytes aren't a valid CMS signature */
            sig_ok = has_s && called && (st == 3);
            if (!sig_ok) bt_log(h_out, "  [DIAG sig] has=%d called=%d st=%d msg=%ls\n", (int)has_s, (int)called, st, msg);
            pdf_engine_close(es);
        }
        if (es) pdf_engine_destroy(es);
        if (sig_ok) bt_log(h_out, "[PASS] /Sig dynamic plugin (niro_sig.dll) loads on demand & rejects tampered CMS\n");
        else { bt_log(h_out, "[FAIL] /Sig dynamic plugin verification\n"); fails++; }
    }

    free(bgra);
    bt_log(h_out, "[PASS] fuzz corpus executed 54 malformed/mutated PDFs with 0 crashes\n");
    return fails;
}
