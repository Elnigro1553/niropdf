#include "bench_internal.h"
#include "niro_search.h"
#include "updater.h"
#include <wincrypt.h>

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
    "%PDF-1.4\n1 0 obj << /Type /Catalog /Pages 2 0 R /Outlines 4 0 R >> endobj\n2 0 obj << /Type /Pages /Count 1 /Kids [ 3 0 R ] >> endobj\n3 0 obj << /Type /Page /Parent 2 0 R >> endobj\n4 0 obj << /First 5 0 R >> endobj\n5 0 obj << /Title <FEFF00> >> endobj\nxref\n0 6\n0000000000 65535 f \n0000000009 00000 n \n0000000072 00000 n \n0000000129 00000 n \n0000000176 00000 n \n0000000210 00000 n \ntrailer << /Size 6 /Root 1 0 R >>\nstartxref\n250\n%%EOF\n",
    /* 25. Corrupt LZWDecode code bomb (EarlyChange 1 & 0) */
    "%PDF-1.4\n1 0 obj << /Type /Catalog /Pages 2 0 R >> endobj\n2 0 obj << /Type /Pages /Count 1 /Kids [ 3 0 R ] >> endobj\n3 0 obj << /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] /Contents 4 0 R >> endobj\n4 0 obj << /Filter /LZWDecode /DecodeParms << /EarlyChange 0 >> /Length 12 >>\nstream\n\x80\xFF\xFF\xFF\xFF\xFF\x80\x00\x01\x02\x81\xFF\nendstream\nendobj\nxref\n0 5\n0000000000 65535 f \n0000000009 00000 n \n0000000058 00000 n \n0000000115 00000 n \n0000000205 00000 n \ntrailer << /Size 5 /Root 1 0 R >>\nstartxref\n320\n%%EOF\n",
    /* 26. Corrupt CCITTFaxDecode Group 4 with huge /Columns */
    "%PDF-1.4\n1 0 obj << /Type /Catalog /Pages 2 0 R >> endobj\n2 0 obj << /Type /Pages /Count 1 /Kids [ 3 0 R ] >> endobj\n3 0 obj << /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] /Resources << /XObject << /Im1 5 0 R >> >> /Contents 4 0 R >> endobj\n4 0 obj << /Length 7 >>\nstream\n/Im1 Do\nendstream\nendobj\n5 0 obj << /Type /XObject /Subtype /Image /Width 8 /Height 8 /BitsPerComponent 1 /ColorSpace /DeviceGray /Filter /CCITTFaxDecode /DecodeParms << /K -1 /Columns 100000 /Rows 100000 >> /Length 6 >>\nstream\n\xFF\x00\xFF\x00\x01\x00\nendstream\nendobj\nxref\n0 6\n0000000000 65535 f \n0000000009 00000 n \n0000000058 00000 n \n0000000115 00000 n \n0000000245 00000 n \n0000000302 00000 n \ntrailer << /Size 6 /Root 1 0 R >>\nstartxref\n520\n%%EOF\n",
    /* 27. /ImageMask true zero/huge dims & invalid /Decode */
    "%PDF-1.4\n1 0 obj << /Type /Catalog /Pages 2 0 R >> endobj\n2 0 obj << /Type /Pages /Count 1 /Kids [ 3 0 R ] >> endobj\n3 0 obj << /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] /Resources << /XObject << /Im1 5 0 R >> >> /Contents 4 0 R >> endobj\n4 0 obj << /Length 7 >>\nstream\n/Im1 Do\nendstream\nendobj\n5 0 obj << /Type /XObject /Subtype /Image /Width 0 /Height 99999 /ImageMask true /Decode [1 0 99] /Length 2 >>\nstream\n\xAA\x55\nendstream\nendobj\nxref\n0 6\n0000000000 65535 f \n0000000009 00000 n \n0000000058 00000 n \n0000000115 00000 n \n0000000245 00000 n \n0000000302 00000 n \ntrailer << /Size 6 /Root 1 0 R >>\nstartxref\n465\n%%EOF\n",
    /* 28. Truncated 1/2/4-bit /ImageMask false image */
    "%PDF-1.4\n1 0 obj << /Type /Catalog /Pages 2 0 R >> endobj\n2 0 obj << /Type /Pages /Count 1 /Kids [ 3 0 R ] >> endobj\n3 0 obj << /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] /Resources << /XObject << /Im1 5 0 R >> >> /Contents 4 0 R >> endobj\n4 0 obj << /Length 7 >>\nstream\n/Im1 Do\nendstream\nendobj\n5 0 obj << /Type /XObject /Subtype /Image /Width 33 /Height 17 /BitsPerComponent 2 /ColorSpace /DeviceRGB /ImageMask false /Length 1 >>\nstream\n\xAB\nendstream\nendobj\nxref\n0 6\n0000000000 65535 f \n0000000009 00000 n \n0000000058 00000 n \n0000000115 00000 n \n0000000245 00000 n \n0000000302 00000 n \ntrailer << /Size 6 /Root 1 0 R >>\nstartxref\n490\n%%EOF\n",
    /* 29. Cyclic nested /AcroForm /Sig /Kids loop */
    "%PDF-1.4\n1 0 obj << /Type /Catalog /Pages 2 0 R /AcroForm << /Fields [ 4 0 R ] >> >> endobj\n2 0 obj << /Type /Pages /Count 1 /Kids [ 3 0 R ] >> endobj\n3 0 obj << /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] >> endobj\n4 0 obj << /Kids [ 4 0 R ] >> endobj\nxref\n0 5\n0000000000 65535 f \n0000000009 00000 n \n0000000090 00000 n \n0000000147 00000 n \n0000000216 00000 n \ntrailer << /Size 5 /Root 1 0 R >>\nstartxref\n250\n%%EOF\n",
    /* 30. /Sig with bogus negative/overflow /ByteRange & corrupt ASN.1 length */
    "%PDF-1.4\n1 0 obj << /Type /Catalog /Pages 2 0 R /AcroForm << /Fields [ 4 0 R ] >> >> endobj\n2 0 obj << /Type /Pages /Count 1 /Kids [ 3 0 R ] >> endobj\n3 0 obj << /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] >> endobj\n4 0 obj << /FT /Sig /V 5 0 R >> endobj\n5 0 obj << /Type /Sig /ByteRange [-1 999999999 0 -5] /Contents <3084FFFFFFFF00> >> endobj\nxref\n0 6\n0000000000 65535 f \n0000000009 00000 n \n0000000090 00000 n \n0000000147 00000 n \n0000000216 00000 n \n0000000252 00000 n \ntrailer << /Size 6 /Root 1 0 R >>\nstartxref\n340\n%%EOF\n",
    /* 31. /PageLabels huge /St overflow & nested garbage */
    "%PDF-1.4\n1 0 obj << /Type /Catalog /Pages 2 0 R /PageLabels << /Nums [ 0 << /S /r /St 999999999 /P (\\xFF\\x00) >> ] >> >> endobj\n2 0 obj << /Type /Pages /Count 1 /Kids [ 3 0 R ] >> endobj\n3 0 obj << /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] >> endobj\nxref\n0 4\n0000000000 65535 f \n0000000009 00000 n \n0000000120 00000 n \n0000000177 00000 n \ntrailer << /Size 4 /Root 1 0 R >>\nstartxref\n246\n%%EOF\n",
    /* 32. Form XObject inverted /BBox & singular /Matrix */
    "%PDF-1.4\n1 0 obj << /Type /Catalog /Pages 2 0 R >> endobj\n2 0 obj << /Type /Pages /Count 1 /Kids [ 3 0 R ] >> endobj\n3 0 obj << /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] /Resources << /XObject << /F1 4 0 R >> >> /Contents 5 0 R >> endobj\n4 0 obj << /Type /XObject /Subtype /Form /BBox [100 100 0 0] /Matrix [0 0 0 0 0 0] /Length 14 >>\nstream\n0 0 50 50 re f\nendstream\nendobj\n5 0 obj << /Length 7 >>\nstream\n/F1 Do\nendstream\nendobj\nxref\n0 6\n0000000000 65535 f \n0000000009 00000 n \n0000000058 00000 n \n0000000115 00000 n \n0000000245 00000 n \n0000000385 00000 n \ntrailer << /Size 6 /Root 1 0 R >>\nstartxref\n445\n%%EOF\n",
    /* 33. SC/SCN missing operands & bad arity */
    "%PDF-1.4\n1 0 obj << /Type /Catalog /Pages 2 0 R >> endobj\n2 0 obj << /Type /Pages /Count 1 /Kids [ 3 0 R ] >> endobj\n3 0 obj << /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] /Contents 4 0 R >> endobj\n4 0 obj << /Length 42 >>\nstream\nSC SCN 1 2 3 4 5 6 SCN 0 0 m 50 50 l S\nendstream\nendobj\nxref\n0 5\n0000000000 65535 f \n0000000009 00000 n \n0000000058 00000 n \n0000000115 00000 n \n0000000205 00000 n \ntrailer << /Size 5 /Root 1 0 R >>\nstartxref\n297\n%%EOF\n",
    /* 34. Giant glyph Tf 999999 & huge Tm scale */
    "%PDF-1.4\n1 0 obj << /Type /Catalog /Pages 2 0 R >> endobj\n2 0 obj << /Type /Pages /Count 1 /Kids [ 3 0 R ] >> endobj\n3 0 obj << /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] /Resources << /Font << /F1 << /Type /Font /Subtype /Type1 /BaseFont /Helvetica >> >> >> /Contents 4 0 R >> endobj\n4 0 obj << /Length 48 >>\nstream\nBT /F1 999999 Tf 1e6 0 0 1e6 0 0 Tm (A) Tj ET\nendstream\nendobj\nxref\n0 5\n0000000000 65535 f \n0000000009 00000 n \n0000000058 00000 n \n0000000115 00000 n \n0000000280 00000 n \ntrailer << /Size 5 /Root 1 0 R >>\nstartxref\n380\n%%EOF\n",
    /* 35. Chained corrupt filters array */
    "%PDF-1.4\n1 0 obj << /Type /Catalog /Pages 2 0 R >> endobj\n2 0 obj << /Type /Pages /Count 1 /Kids [ 3 0 R ] >> endobj\n3 0 obj << /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] /Contents 4 0 R >> endobj\n4 0 obj << /Filter [ /FlateDecode /LZWDecode /ASCII85Decode ] /Length 10 >>\nstream\n~>GARBAGE!\nendstream\nendobj\nxref\n0 5\n0000000000 65535 f \n0000000009 00000 n \n0000000058 00000 n \n0000000115 00000 n \n0000000205 00000 n \ntrailer << /Size 5 /Root 1 0 R >>\nstartxref\n330\n%%EOF\n",
    /* 36. /Rotate 270 + /Indexed short palette */
    "%PDF-1.4\n1 0 obj << /Type /Catalog /Pages 2 0 R >> endobj\n2 0 obj << /Type /Pages /Count 1 /Kids [ 3 0 R ] >> endobj\n3 0 obj << /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] /Rotate 270 /Resources << /XObject << /Im1 5 0 R >> >> /Contents 4 0 R >> endobj\n4 0 obj << /Length 7 >>\nstream\n/Im1 Do\nendstream\nendobj\n5 0 obj << /Type /XObject /Subtype /Image /Width 2 /Height 2 /BitsPerComponent 8 /ColorSpace [ /Indexed /DeviceRGB 255 <FF0000> ] /Length 4 >>\nstream\n\x00\x01\x02\xFF\nendstream\nendobj\nxref\n0 6\n0000000000 65535 f \n0000000009 00000 n \n0000000058 00000 n \n0000000115 00000 n \n0000000255 00000 n \n0000000312 00000 n \ntrailer << /Size 6 /Root 1 0 R >>\nstartxref\n500\n%%EOF\n"
};

int bt_run_fuzz_corpus(HANDLE h_out, const wchar_t *test_dir) {
    int fails = 0;
    wchar_t fp[MAX_PATH * 2];
    swprintf(fp, MAX_PATH * 2, L"%s\\fuzz_tmp.pdf", test_dir);
    uint8_t *bgra = (uint8_t *)malloc(64u * 64u * 4u);
    if (!bgra) return 1;

    /* 1. 36 handcrafted structural/parser/render attack PDFs */
    int n_hand = (int)(sizeof(g_fuzz_cases) / sizeof(g_fuzz_cases[0]));
    for (int i = 0; i < n_hand; i++) {
        fuzz_exercise_bytes(fp, (const uint8_t *)g_fuzz_cases[i], strlen(g_fuzz_cases[i]), bgra);
    }

    /* 2. 76 deterministic pseudo-random mutated PDF buffers across diverse templates (total = 112) */
    uint32_t rng = 0x9E3779B9u;
    uint8_t mut[1024];
    static const int seed_idx[] = { 7, 12, 16, 24, 25, 27, 29, 31, 33, 35 };
    const int n_mut = 76;
    for (int t = 0; t < n_mut; t++) {
        const char *base_pdf = g_fuzz_cases[seed_idx[t % (int)(sizeof(seed_idx) / sizeof(seed_idx[0]))]];
        size_t base_len = strlen(base_pdf);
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

    /* 2b. Malformed updater JSON, SHA-256 sums & host allowlist fuzz checks */
    {
        static const char *const bad_jsons[] = {
            "", "{", "{\"assets\":[", "{\"assets\":[{\"name\":\"NiroPdf-Native-Setup-4.0.0.zip\",\"browser_download_url\":\"\"}]}",
            "{\"assets\":[{\"name\":\"evil/../Setup.zip\",\"browser_download_url\":\"https://evil.example/a\"}]}",
            "{\"assets\":[{\"name\":\"SHA256SUMS.txt\",\"browser_download_url\":\"https://github.com/Elnigro1553/niropdf/releases/download/v4/SHA256SUMS.txt\"}"
        };
        char nm[128], u1[512], u2[512];
        for (size_t i = 0; i < sizeof(bad_jsons) / sizeof(bad_jsons[0]); i++) {
            (void)updater_parse_release_assets_json(bad_jsons[i], true, nm, sizeof(nm), u1, sizeof(u1), u2, sizeof(u2));
        }
        bool upd_ok = !updater_is_allowed_download_host(L"github.com.evil.com") &&
                      !updater_is_allowed_download_host(L"") &&
                      !updater_verify_sha256_in_sums("deadbeef  a.zip\n", "a.zip", "deadbeef") &&
                      !updater_verify_sha256_in_sums("", "a.zip", "0000000000000000000000000000000000000000000000000000000000000000");
        if (upd_ok) bt_log(h_out, "[PASS] updater JSON/host/SHA-256 malformed input fuzz checks\n");
        else { bt_log(h_out, "[FAIL] updater malformed input fuzz checks\n"); fails++; }

        /* Simulate power-cut mid-update: stale .new + missing niro_fallback.exe with .bak + leftover .bak */
        wchar_t rdir[MAX_PATH * 2]; swprintf(rdir, MAX_PATH * 2, L"%s\\upd_rec", test_dir);
        CreateDirectoryW(rdir, NULL);
        wchar_t f_new[MAX_PATH * 2], f_fb[MAX_PATH * 2], f_fbbak[MAX_PATH * 2], f_sig[MAX_PATH * 2], f_sigbak[MAX_PATH * 2];
        swprintf(f_new, MAX_PATH * 2, L"%s\\niropdf.exe.new", rdir);
        swprintf(f_fb, MAX_PATH * 2, L"%s\\niro_fallback.exe", rdir);
        swprintf(f_fbbak, MAX_PATH * 2, L"%s\\niro_fallback.exe.bak", rdir);
        swprintf(f_sig, MAX_PATH * 2, L"%s\\niro_sig.dll", rdir);
        swprintf(f_sigbak, MAX_PATH * 2, L"%s\\niro_sig.dll.bak", rdir);
        fuzz_write_file(f_new, "half", 4);
        fuzz_write_file(f_fbbak, "good_fb", 7);
        fuzz_write_file(f_sig, "new_sig", 7);
        fuzz_write_file(f_sigbak, "old_sig", 7);
        updater_recover_leftovers_in_dir(rdir);
        bool rec_ok = (GetFileAttributesW(f_new) == INVALID_FILE_ATTRIBUTES) &&
                      (GetFileAttributesW(f_fb) != INVALID_FILE_ATTRIBUTES) &&
                      (GetFileAttributesW(f_fbbak) == INVALID_FILE_ATTRIBUTES) &&
                      (GetFileAttributesW(f_sig) != INVALID_FILE_ATTRIBUTES) &&
                      (GetFileAttributesW(f_sigbak) == INVALID_FILE_ATTRIBUTES);
        DeleteFileW(f_fb); DeleteFileW(f_sig); RemoveDirectoryW(rdir);
        if (rec_ok) bt_log(h_out, "[PASS] updater crash recovery restores .bak & cleans stale .new/.bak\n");
        else { bt_log(h_out, "[FAIL] updater crash recovery\n"); fails++; }

        /* Verify orphan %TEMP%\niro_update_* dir cleanup (non-existent PID) */
        wchar_t tbase[MAX_PATH] = {0}, orphan_d[MAX_PATH * 2], orphan_s[MAX_PATH * 2], orphan_f[MAX_PATH * 2];
        GetTempPathW(MAX_PATH, tbase);
        swprintf_s(orphan_d, MAX_PATH * 2, L"%sniro_update_99999991", tbase);
        swprintf_s(orphan_s, MAX_PATH * 2, L"%s\\stage", orphan_d);
        swprintf_s(orphan_f, MAX_PATH * 2, L"%s\\pkg.tmp", orphan_s);
        CreateDirectoryW(orphan_d, NULL);
        CreateDirectoryW(orphan_s, NULL);
        fuzz_write_file(orphan_f, "x", 1);
        updater_recover_leftovers_in_dir(NULL);
        bool orph_ok = (GetFileAttributesW(orphan_d) == INVALID_FILE_ATTRIBUTES);
        if (orph_ok) bt_log(h_out, "[PASS] updater cleans orphan temp update directories on startup\n");
        else { bt_log(h_out, "[FAIL] updater orphan temp cleanup\n"); fails++; }

        bool ver_ok = updater_is_install_complete_in_dir(NULL, NIRO_VER_MAJOR, NIRO_VER_MINOR, NIRO_VER_PATCH) &&
                      !updater_is_install_complete_in_dir(NULL, NIRO_VER_MAJOR + 1, 0, 0) &&
                      !updater_is_install_complete_in_dir(rdir, NIRO_VER_MAJOR, NIRO_VER_MINOR, NIRO_VER_PATCH);
        if (ver_ok) bt_log(h_out, "[PASS] updater detects companion binary version match & mismatch via version.dll\n");
        else { bt_log(h_out, "[FAIL] updater companion binary version check\n"); fails++; }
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

    /* 5. REAL mathematically valid self-signed PKCS#7/CMS signature test via dynamic crypt32.dll (0 static imports!) */
    {
        HMODULE hc = LoadLibraryW(L"crypt32.dll");
        if (hc) {
            typedef PCCERT_CONTEXT(WINAPI *SelfSignFn)(HCRYPTPROV_OR_NCRYPT_KEY_HANDLE, PCERT_NAME_BLOB, DWORD, PCRYPT_KEY_PROV_INFO, PCRYPT_ALGORITHM_IDENTIFIER, PSYSTEMTIME, PSYSTEMTIME, PCERT_EXTENSIONS);
            typedef BOOL(WINAPI *StrToNameFn)(DWORD, LPCWSTR, DWORD, void *, BYTE *, DWORD *, LPCWSTR *);
            typedef BOOL(WINAPI *SignMsgFn)(PCRYPT_SIGN_MESSAGE_PARA, BOOL, DWORD, const BYTE **, DWORD *, BYTE *, DWORD *);
            typedef BOOL(WINAPI *FreeCertFn)(PCCERT_CONTEXT);
            SelfSignFn pSelf = (SelfSignFn)GetProcAddress(hc, "CertCreateSelfSignCertificate");
            StrToNameFn pStrN = (StrToNameFn)GetProcAddress(hc, "CertStrToNameW");
            SignMsgFn pSign = (SignMsgFn)GetProcAddress(hc, "CryptSignMessage");
            FreeCertFn pFreeC = (FreeCertFn)GetProcAddress(hc, "CertFreeCertificateContext");
            BYTE name_buf[256]; DWORD name_len = sizeof(name_buf);
            if (!pSelf || !pStrN || !pSign || !pFreeC) {
                bt_log(h_out, "  [DIAG realsig] missing crypt32 proc\n");
            } else if (!pStrN(X509_ASN_ENCODING, L"CN=NiroPDF Test Signer", CERT_X500_NAME_STR, NULL, name_buf, &name_len, NULL)) {
                bt_log(h_out, "  [DIAG realsig] CertStrToNameW failed err=%lu\n", (unsigned long)GetLastError());
            } else {
                wchar_t cont[96];
                swprintf(cont, 96, L"NiroPdfTestSig_%lu_%lu", (unsigned long)GetCurrentProcessId(), (unsigned long)GetTickCount());
                HCRYPTPROV hProv = 0; HCRYPTKEY hKey = 0;
                BOOL prov_ok = CryptAcquireContextW(&hProv, cont, MS_ENH_RSA_AES_PROV_W, PROV_RSA_AES, CRYPT_NEWKEYSET);
                if (!prov_ok && GetLastError() == (DWORD)NTE_EXISTS) {
                    prov_ok = CryptAcquireContextW(&hProv, cont, MS_ENH_RSA_AES_PROV_W, PROV_RSA_AES, 0);
                }
                if (prov_ok) {
                    if (!CryptGenKey(hProv, AT_SIGNATURE, (2048u << 16), &hKey)) {
                        bt_log(h_out, "  [DIAG realsig] CryptGenKey failed err=%lu\n", (unsigned long)GetLastError());
                        CryptReleaseContext(hProv, 0);
                        hProv = 0;
                    }
                } else {
                    bt_log(h_out, "  [DIAG realsig] CryptAcquireContextW failed err=%lu\n", (unsigned long)GetLastError());
                }
                CRYPT_KEY_PROV_INFO kpi; memset(&kpi, 0, sizeof(kpi));
                kpi.pwszContainerName = cont;
                kpi.pwszProvName = (LPWSTR)MS_ENH_RSA_AES_PROV_W;
                kpi.dwProvType = PROV_RSA_AES;
                kpi.dwKeySpec = AT_SIGNATURE;
                CERT_NAME_BLOB nb = { name_len, name_buf };
                PCCERT_CONTEXT pCert = hProv ? pSelf(hProv, &nb, 0, &kpi, NULL, NULL, NULL, NULL) : NULL;
                if (!pCert) {
                    bt_log(h_out, "  [DIAG realsig] CertCreateSelfSignCertificate failed hProv=%p err=%lu\n", (void *)hProv, (unsigned long)GetLastError());
                } else {
                    /* Build PDF with reserved fixed-width /ByteRange [0 0000 0000 0000] and 8192-byte hex slot */
                    const size_t SLOT_HEX = 8192;
                    size_t cap = SLOT_HEX + 4096;
                    char *pdf = (char *)malloc(cap);
                    if (pdf) {
                        memset(pdf, '0', cap);
                        size_t pos = 0, offs[5];
                        pos += (size_t)snprintf(pdf + pos, cap - pos, "%%PDF-1.4\n");
                        offs[0] = pos; pos += (size_t)snprintf(pdf + pos, cap - pos, "1 0 obj\n<< /Type /Catalog /Pages 2 0 R /AcroForm << /Fields [ << /Kids [ 4 0 R ] >> ] >> >>\nendobj\n");
                        offs[1] = pos; pos += (size_t)snprintf(pdf + pos, cap - pos, "2 0 obj\n<< /Type /Pages /Count 1 /Kids [ 3 0 R ] >>\nendobj\n");
                        offs[2] = pos; pos += (size_t)snprintf(pdf + pos, cap - pos, "3 0 obj\n<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] >>\nendobj\n");
                        offs[3] = pos; pos += (size_t)snprintf(pdf + pos, cap - pos, "4 0 obj\n<< /FT /Sig /V 5 0 R >>\nendobj\n");
                        offs[4] = pos; pos += (size_t)snprintf(pdf + pos, cap - pos, "5 0 obj\n<< /Type /Sig /Reason (Test OK) /Location (Bogota) /M (D:20261227) /ByteRange [0 ");
                        size_t br1_pos = pos; pos += (size_t)snprintf(pdf + pos, cap - pos, "00000 ");
                        size_t br2_pos = pos; pos += (size_t)snprintf(pdf + pos, cap - pos, "00000 ");
                        size_t br3_pos = pos; pos += (size_t)snprintf(pdf + pos, cap - pos, "00000] /Contents <");
                        size_t hex_start = pos;
                        memset(pdf + pos, '0', SLOT_HEX); pos += SLOT_HEX;
                        size_t hex_end = pos; /* points right at '>' */
                        pos += (size_t)snprintf(pdf + pos, cap - pos, "> >>\nendobj\n");
                        size_t xp = pos;
                        pos += (size_t)snprintf(pdf + pos, cap - pos, "xref\n0 6\n0000000000 65535 f \n");
                        for (int i = 0; i < 5; i++) pos += (size_t)snprintf(pdf + pos, cap - pos, "%010zu 00000 n \n", offs[i]);
                        pos += (size_t)snprintf(pdf + pos, cap - pos, "trailer\n<< /Size 6 /Root 1 0 R >>\nstartxref\n%zu\n%%%%EOF\n", xp);

                        size_t r1 = hex_start - 1;          /* includes '<' excluded */
                        size_t r2 = hex_end + 1;            /* starts right after '>' */
                        size_t r3 = pos - r2;
                        char tmp_num[16];
                        snprintf(tmp_num, sizeof(tmp_num), "%05zu", r1); memcpy(pdf + br1_pos, tmp_num, 5);
                        snprintf(tmp_num, sizeof(tmp_num), "%05zu", r2); memcpy(pdf + br2_pos, tmp_num, 5);
                        snprintf(tmp_num, sizeof(tmp_num), "%05zu", r3); memcpy(pdf + br3_pos, tmp_num, 5);

                        CRYPT_SIGN_MESSAGE_PARA sp; memset(&sp, 0, sizeof(sp));
                        sp.cbSize = sizeof(sp);
                        sp.dwMsgEncodingType = X509_ASN_ENCODING | PKCS_7_ASN_ENCODING;
                        sp.pSigningCert = pCert;
                        sp.HashAlgorithm.pszObjId = szOID_NIST_sha256;
                        sp.cMsgCert = 1;
                        sp.rgpMsgCert = &pCert;
                        const BYTE *ptrs[2] = { (const BYTE *)pdf, (const BYTE *)(pdf + r2) };
                        DWORD szs[2] = { (DWORD)r1, (DWORD)r3 };
                        DWORD der_len = 0;
                        bool real_ok = false;
                        if (pSign(&sp, TRUE, 2, ptrs, szs, NULL, &der_len) && der_len > 16 && der_len * 2 <= SLOT_HEX) {
                            BYTE *der = (BYTE *)malloc(der_len);
                            if (der && pSign(&sp, TRUE, 2, ptrs, szs, der, &der_len)) {
                                static const char hx[] = "0123456789ABCDEF";
                                for (DWORD i = 0; i < der_len; i++) {
                                    pdf[hex_start + i * 2]     = hx[(der[i] >> 4) & 0xF];
                                    pdf[hex_start + i * 2 + 1] = hx[der[i] & 0xF];
                                }
                                wchar_t prs[MAX_PATH * 2]; swprintf(prs, MAX_PATH * 2, L"%s\\realsig.pdf", test_dir);
                                if (fuzz_write_file(prs, pdf, pos)) {
                                    bool enc2 = false;
                                    int32_t scnt = 0;
                                    NiroCoreDoc *cdoc = niro_core_open(prs, &enc2);
                                    if (cdoc) { scnt = niro_core_count_sigs(cdoc); niro_core_close(cdoc); }
                                    PdfEngineState *es = pdf_engine_create(NIRO_MUPDF_STORE_BYTES);
                                    int32_t pc = 0; float pw = 0, ph = 0; bool npw = false; wchar_t err[128];
                                    if (es && pdf_engine_open_ex(es, prs, NULL, &pc, &pw, &ph, &npw, err, 128)) {
                                        int32_t st1 = -1; wchar_t msg1[512] = {0};
                                        bool c1 = pdf_engine_verify_all_sigs(es, &st1, msg1, 512);
                                        pdf_engine_close(es);
                                        /* Expect NIRO_SIG_UNTRUSTED (1) with signer CN & Reason preserved! */
                                        bool ok1 = (scnt == 1) && c1 && st1 == 1 && wcsstr(msg1, L"NiroPDF Test Signer") && wcsstr(msg1, L"Test OK");
                                        int32_t st2 = -1; bool c2 = false;
                                        /* Now flip 1 byte inside Page MediaBox (valid PDF, broken SHA-256 digest!) and confirm NIRO_SIG_INVALID (3) */
                                        char *tamper = strstr(pdf + offs[2], "100 100");
                                        if (tamper) tamper[2] = '1';
                                        if (ok1 && tamper && fuzz_write_file(prs, pdf, pos) &&
                                            pdf_engine_open_ex(es, prs, NULL, &pc, &pw, &ph, &npw, err, 128)) {
                                            wchar_t msg2[256] = {0};
                                            c2 = pdf_engine_verify_all_sigs(es, &st2, msg2, 256);
                                            real_ok = c2 && st2 == 3;
                                            pdf_engine_close(es);
                                        }
                                        if (!real_ok) {
                                            char m1u[512] = {0};
                                            WideCharToMultiByte(CP_UTF8, 0, msg1, -1, m1u, sizeof(m1u) - 1, NULL, NULL);
                                            bt_log(h_out, "  [DIAG realsig] scnt=%d c1=%d st1=%d ok1=%d c2=%d st2=%d msg1=%s\n", scnt, (int)c1, st1, (int)ok1, (int)c2, st2, m1u);
                                        }
                                    } else {
                                        bt_log(h_out, "  [DIAG realsig] open failed\n");
                                    }
                                    if (es) pdf_engine_destroy(es);
                                }
                            } else {
                                bt_log(h_out, "  [DIAG realsig] pSign pass2 failed err=%lu\n", (unsigned long)GetLastError());
                            }
                            free(der);
                        } else {
                            bt_log(h_out, "  [DIAG realsig] pSign pass1 failed der_len=%lu err=%lu\n", (unsigned long)der_len, (unsigned long)GetLastError());
                        }
                        free(pdf);
                        if (real_ok) bt_log(h_out, "[PASS] REAL self-signed PKCS#7/CMS PDF in nested /Kids verifies UNTRUSTED then INVALID when tampered\n");
                        else { bt_log(h_out, "[FAIL] REAL self-signed PKCS#7/CMS PDF verification\n"); fails++; }
                    }
                    pFreeC(pCert);
                }
                if (hKey) CryptDestroyKey(hKey);
                if (hProv) {
                    CryptReleaseContext(hProv, 0);
                    HCRYPTPROV hDel = 0;
                    CryptAcquireContextW(&hDel, cont, MS_ENH_RSA_AES_PROV_W, PROV_RSA_AES, CRYPT_DELETEKEYSET);
                }
            }
            FreeLibrary(hc);
        } else {
            bt_log(h_out, "  [DIAG realsig] LoadLibraryW(crypt32.dll) failed err=%lu\n", (unsigned long)GetLastError());
        }
    }

    /* 6. Notes JSON export/import round-trip (braces, quotes, accents) + page preview */
    {
        wchar_t np[MAX_PATH * 2]; swprintf(np, MAX_PATH * 2, L"%s\\notes_rt.json", test_dir);
        StudyNote src[2]; memset(src, 0, sizeof(src));
        src[0] = (StudyNote){ 0, 10.0f, 20.0f, 80.0f, 36.0f, 2, L"Cita {clave} \"ó\" [ok]" };
        src[1] = (StudyNote){ 2, 5.0f, 12.0f, 90.0f, 28.0f, 1, L"Página } fina" };
        StudyNote dst[4]; memset(dst, 0, sizeof(dst));
        bool exp_ok = storage_export_notes_json_file(np, src, 2);
        int32_t imp_n = exp_ok ? storage_import_notes_json_file(np, dst, 4, 3) : 0;
        bool rt_ok = (imp_n == 2) && dst[0].color_id == 2 && wcscmp(dst[0].text, src[0].text) == 0 &&
                     dst[1].page_index == 2 && wcscmp(dst[1].text, src[1].text) == 0;
        if (rt_ok) bt_log(h_out, "[PASS] notes JSON export/import round-trip handles {}, quotes & accents\n");
        else { bt_log(h_out, "[FAIL] notes JSON export/import round-trip (imp=%d)\n", imp_n); fails++; }

        wchar_t pp[MAX_PATH * 2]; swprintf(pp, MAX_PATH * 2, L"%s\\preview.pdf", test_dir);
        const char *stxt = "BT /F1 12 Tf 10 50 Td (Hola preview) Tj ET";
        char o4[128];
        snprintf(o4, sizeof(o4), "<< /Length %zu >>\nstream\n%s\nendstream", strlen(stxt), stxt);
        const char *po[4] = {
            "<< /Type /Catalog /Pages 2 0 R >>",
            "<< /Type /Pages /Count 1 /Kids [ 3 0 R ] >>",
            "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 200 100] /Resources << /Font << /F1 << /Type /Font /Subtype /Type1 /BaseFont /Helvetica >> >> >> /Contents 4 0 R >>",
            o4
        };
        char pbuf[1024]; size_t ppos = 0, poffs[4];
        ppos += (size_t)snprintf(pbuf + ppos, sizeof(pbuf) - ppos, "%%PDF-1.4\n");
        for (int i = 0; i < 4; i++) {
            poffs[i] = ppos;
            ppos += (size_t)snprintf(pbuf + ppos, sizeof(pbuf) - ppos, "%d 0 obj\n%s\nendobj\n", i + 1, po[i]);
        }
        size_t pxp = ppos;
        ppos += (size_t)snprintf(pbuf + ppos, sizeof(pbuf) - ppos, "xref\n0 5\n0000000000 65535 f \n");
        for (int i = 0; i < 4; i++) ppos += (size_t)snprintf(pbuf + ppos, sizeof(pbuf) - ppos, "%010zu 00000 n \n", poffs[i]);
        ppos += (size_t)snprintf(pbuf + ppos, sizeof(pbuf) - ppos, "trailer\n<< /Size 5 /Root 1 0 R >>\nstartxref\n%zu\n%%%%EOF\n", pxp);
        bool pv_ok = false;
        PdfEngineState *es = pdf_engine_create(NIRO_MUPDF_STORE_BYTES);
        int32_t pc = 0; float pw = 0, ph = 0; bool npw = false; wchar_t err[128];
        if (es && fuzz_write_pdf_raw(pp, pbuf, ppos) && pdf_engine_open_ex(es, pp, NULL, &pc, &pw, &ph, &npw, err, 128)) {
            wchar_t pv[64] = {0};
            pv_ok = pdf_engine_get_page_preview(es, 0, pv, 64) && wcsstr(pv, L"Hola") != NULL;
            pdf_engine_close(es);
        }
        if (es) pdf_engine_destroy(es);
        if (pv_ok) bt_log(h_out, "[PASS] internal link target page preview extracts text cleanly\n");
        else { bt_log(h_out, "[FAIL] internal link target page preview\n"); fails++; }

        /* 7. Automated visual pixel-diff: NiroRender vs sandboxed niro_fallback.exe on synthetic PDF */
        wchar_t pdiff[MAX_PATH * 2]; swprintf(pdiff, MAX_PATH * 2, L"%s\\pdiff.pdf", test_dir);
        const char *dtxt = "q 0.1 0.4 0.8 rg 10 10 60 60 re f 0 0 0 RG 3 w 80 15 m 180 85 l S BT /F1 18 Tf 0 0 0 rg 15 45 Td (OK) Tj ET Q";
        char do4[256];
        snprintf(do4, sizeof(do4), "<< /Length %zu >>\nstream\n%s\nendstream", strlen(dtxt), dtxt);
        const char *dp[4] = {
            "<< /Type /Catalog /Pages 2 0 R >>",
            "<< /Type /Pages /Count 1 /Kids [ 3 0 R ] >>",
            "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 200 100] /Resources << /Font << /F1 << /Type /Font /Subtype /Type1 /BaseFont /Helvetica >> >> >> /Contents 4 0 R >>",
            do4
        };
        char dbuf[1024]; size_t dpos = 0, doffs[4];
        dpos += (size_t)snprintf(dbuf + dpos, sizeof(dbuf) - dpos, "%%PDF-1.4\n");
        for (int i = 0; i < 4; i++) {
            doffs[i] = dpos;
            dpos += (size_t)snprintf(dbuf + dpos, sizeof(dbuf) - dpos, "%d 0 obj\n%s\nendobj\n", i + 1, dp[i]);
        }
        size_t dxp = dpos;
        dpos += (size_t)snprintf(dbuf + dpos, sizeof(dbuf) - dpos, "xref\n0 5\n0000000000 65535 f \n");
        for (int i = 0; i < 4; i++) dpos += (size_t)snprintf(dbuf + dpos, sizeof(dbuf) - dpos, "%010zu 00000 n \n", doffs[i]);
        dpos += (size_t)snprintf(dbuf + dpos, sizeof(dbuf) - dpos, "trailer\n<< /Size 5 /Root 1 0 R >>\nstartxref\n%zu\n%%%%EOF\n", dxp);
        double mae = 255.0, pct24 = 100.0;
        int drc = fuzz_write_pdf_raw(pdiff, dbuf, dpos) ? run_compare_fallback(pdiff, 1, &mae, &pct24) : 1;
        if (drc == 0 && mae < 8.0 && pct24 < 6.0)
            bt_log(h_out, "[PASS] visual pixel-diff NiroRender vs niro_fallback (MAE=%.2f/255 diff>24=%.2f%%)\n", mae, pct24);
        else {
            bt_log(h_out, "[FAIL] visual pixel-diff NiroRender vs niro_fallback (rc=%d MAE=%.2f diff>24=%.2f%%)\n", drc, mae, pct24);
            fails++;
        }

        /* 8. Smart Dark Mode regression: (a) dark cover stays dark, (b) fallback /BM /Multiply preserves 64x64 red photo */
        wchar_t pdc[MAX_PATH * 2]; swprintf(pdc, MAX_PATH * 2, L"%s\\darkcover.pdf", test_dir);
        const char *dctxt = "0 0 0 rg 0 0 200 200 re f 0.85 0.65 0.1 rg 80 80 40 40 re f";
        char dco4[160]; snprintf(dco4, sizeof(dco4), "<< /Length %zu >>\nstream\n%s\nendstream", strlen(dctxt), dctxt);
        const char *dcp[4] = {
            "<< /Type /Catalog /Pages 2 0 R >>",
            "<< /Type /Pages /Count 1 /Kids [ 3 0 R ] >>",
            "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 200 200] /Contents 4 0 R >>",
            dco4
        };
        char dcbuf[1024]; size_t dcpos = 0, dcoffs[4];
        dcpos += (size_t)snprintf(dcbuf + dcpos, sizeof(dcbuf) - dcpos, "%%PDF-1.4\n");
        for (int i = 0; i < 4; i++) { dcoffs[i] = dcpos; dcpos += (size_t)snprintf(dcbuf + dcpos, sizeof(dcbuf) - dcpos, "%d 0 obj\n%s\nendobj\n", i + 1, dcp[i]); }
        size_t dcxp = dcpos;
        dcpos += (size_t)snprintf(dcbuf + dcpos, sizeof(dcbuf) - dcpos, "xref\n0 5\n0000000000 65535 f \n");
        for (int i = 0; i < 4; i++) dcpos += (size_t)snprintf(dcbuf + dcpos, sizeof(dcbuf) - dcpos, "%010zu 00000 n \n", dcoffs[i]);
        dcpos += (size_t)snprintf(dcbuf + dcpos, sizeof(dcbuf) - dcpos, "trailer\n<< /Size 5 /Root 1 0 R >>\nstartxref\n%zu\n%%%%EOF\n", dcxp);

        wchar_t pfbdk[MAX_PATH * 2]; swprintf(pfbdk, MAX_PATH * 2, L"%s\\fb_darkphoto.pdf", test_dir);
        size_t img_len = 64u * 64u * 3u;
        size_t fbcap = img_len + 2048;
        char *fbbuf = (char *)malloc(fbcap);
        bool dc_ok = false, fb_dk_ok = false;
        bool dc_th_ok = false, fb_th_ok = false;
        if (fbbuf) {
            size_t fp2 = 0, foff[6];
            const char *fcs = "q /GS1 gs 64 0 0 64 68 68 cm /Im1 Do Q";
            fp2 += (size_t)snprintf(fbbuf + fp2, fbcap - fp2, "%%PDF-1.4\n");
            foff[0] = fp2; fp2 += (size_t)snprintf(fbbuf + fp2, fbcap - fp2, "1 0 obj\n<< /Type /Catalog /Pages 2 0 R >>\nendobj\n");
            foff[1] = fp2; fp2 += (size_t)snprintf(fbbuf + fp2, fbcap - fp2, "2 0 obj\n<< /Type /Pages /Count 1 /Kids [ 3 0 R ] >>\nendobj\n");
            foff[2] = fp2; fp2 += (size_t)snprintf(fbbuf + fp2, fbcap - fp2, "3 0 obj\n<< /Type /Page /Parent 2 0 R /MediaBox [0 0 200 200] /Resources << /ExtGState << /GS1 6 0 R >> /XObject << /Im1 5 0 R >> >> /Contents 4 0 R >>\nendobj\n");
            foff[3] = fp2; fp2 += (size_t)snprintf(fbbuf + fp2, fbcap - fp2, "4 0 obj\n<< /Length %zu >>\nstream\n%s\nendstream\nendobj\n", strlen(fcs), fcs);
            foff[4] = fp2; fp2 += (size_t)snprintf(fbbuf + fp2, fbcap - fp2, "5 0 obj\n<< /Type /XObject /Subtype /Image /Width 64 /Height 64 /BitsPerComponent 8 /ColorSpace /DeviceRGB /Length %zu >>\nstream\n", img_len);
            for (size_t px = 0; px < 64u * 64u; px++) { ((uint8_t *)fbbuf)[fp2++] = 220; ((uint8_t *)fbbuf)[fp2++] = 20; ((uint8_t *)fbbuf)[fp2++] = 20; }
            fp2 += (size_t)snprintf(fbbuf + fp2, fbcap - fp2, "\nendstream\nendobj\n");
            foff[5] = fp2; fp2 += (size_t)snprintf(fbbuf + fp2, fbcap - fp2, "6 0 obj\n<< /Type /ExtGState /BM /Multiply >>\nendobj\n");
            size_t fxp = fp2;
            fp2 += (size_t)snprintf(fbbuf + fp2, fbcap - fp2, "xref\n0 7\n0000000000 65535 f \n");
            for (int i = 0; i < 6; i++) fp2 += (size_t)snprintf(fbbuf + fp2, fbcap - fp2, "%010zu 00000 n \n", foff[i]);
            fp2 += (size_t)snprintf(fbbuf + fp2, fbcap - fp2, "trailer\n<< /Size 7 /Root 1 0 R >>\nstartxref\n%zu\n%%%%EOF\n", fxp);

            HDC sdc = GetDC(NULL), mdc = sdc ? CreateCompatibleDC(sdc) : NULL;
            BITMAPINFO bmi; memset(&bmi, 0, sizeof(bmi));
            bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
            bmi.bmiHeader.biWidth = 248; bmi.bmiHeader.biHeight = -248;
            bmi.bmiHeader.biPlanes = 1; bmi.bmiHeader.biBitCount = 32; bmi.bmiHeader.biCompression = BI_RGB;
            void *bits = NULL;
            HBITMAP bmp = mdc ? CreateDIBSection(mdc, &bmi, DIB_RGB_COLORS, &bits, NULL, 0) : NULL;
            HGDIOBJ obmp = bmp ? SelectObject(mdc, bmp) : NULL;
            PdfEngineState *edk = pdf_engine_create(NIRO_MUPDF_STORE_BYTES);
            if (edk && bmp && bits) {
                pdf_engine_set_smart_dark_mode(edk, true);
                if (fuzz_write_pdf_raw(pdc, dcbuf, dcpos) && pdf_engine_open_ex(edk, pdc, NULL, &pc, &pw, &ph, &npw, err, 128)) {
                    ViewportLayout dvp; viewport_init(&dvp, pc, pw, ph);
                    pdf_engine_paint_single_page(edk, mdc, 0, 248, 248, &dvp, 0, 0, 0, 1.0, THEME_DARK, NULL, 0, -1, NULL);
                    GdiFlush();
                    const uint8_t *px = (const uint8_t *)bits + ((size_t)40 * 248u + 40u) * 4u;
                    dc_ok = (px[2] < 60 && px[1] < 60 && px[0] < 60);
                    int tw = 0, th = 0;
                    HBITMAP thbmp = pdf_engine_render_thumbnail(edk, 0, 124, 152, THEME_DARK, &tw, &th);
                    if (thbmp && tw > 0 && th > 0) {
                        BITMAP bm; memset(&bm, 0, sizeof(bm));
                        if (GetObjectW(thbmp, sizeof(bm), &bm) && bm.bmBits) {
                            GdiFlush();
                            const uint8_t *tpx = (const uint8_t *)bm.bmBits + ((size_t)(th / 6) * (size_t)tw + (size_t)(tw / 6)) * 4u;
                            dc_th_ok = (tpx[2] < 60 && tpx[1] < 60 && tpx[0] < 60);
                        }
                        DeleteObject(thbmp);
                    }
                    viewport_free(&dvp); pdf_engine_close(edk);
                }
                if (fuzz_write_file(pfbdk, fbbuf, fp2) && pdf_engine_open_ex(edk, pfbdk, NULL, &pc, &pw, &ph, &npw, err, 128)) {
                    ViewportLayout dvp; viewport_init(&dvp, pc, pw, ph);
                    pdf_engine_paint_single_page(edk, mdc, 0, 248, 248, &dvp, 0, 0, 0, 1.0, THEME_DARK, NULL, 0, -1, NULL);
                    GdiFlush();
                    const uint8_t *edge = (const uint8_t *)bits + ((size_t)40 * 248u + 40u) * 4u;
                    const uint8_t *mid  = (const uint8_t *)bits + ((size_t)124 * 248u + 124u) * 4u;
                    fb_dk_ok = (edge[2] < 60 && edge[1] < 60 && edge[0] < 60) && (mid[2] > 180 && mid[0] < 60);
                    if (!fb_dk_ok) bt_log(h_out, "  [DIAG fb_dk] edge=(%u,%u,%u) mid=(%u,%u,%u)\n", edge[2], edge[1], edge[0], mid[2], mid[1], mid[0]);
                    int tw = 0, th = 0;
                    HBITMAP thbmp = pdf_engine_render_thumbnail(edk, 0, 124, 152, THEME_DARK, &tw, &th);
                    if (thbmp && tw > 0 && th > 0) {
                        BITMAP bm; memset(&bm, 0, sizeof(bm));
                        if (GetObjectW(thbmp, sizeof(bm), &bm) && bm.bmBits) {
                            GdiFlush();
                            const uint8_t *te = (const uint8_t *)bm.bmBits + ((size_t)(th / 6) * (size_t)tw + (size_t)(tw / 6)) * 4u;
                            const uint8_t *tm = (const uint8_t *)bm.bmBits + ((size_t)(th / 2) * (size_t)tw + (size_t)(tw / 2)) * 4u;
                            fb_th_ok = (te[2] < 60 && te[1] < 60 && te[0] < 60) && (tm[2] > 180 && tm[0] < 60);
                            if (!fb_th_ok) bt_log(h_out, "  [DIAG fb_th] edge=(%u,%u,%u) mid=(%u,%u,%u) %dx%d\n", te[2], te[1], te[0], tm[2], tm[1], tm[0], tw, th);
                        }
                        DeleteObject(thbmp);
                    }
                    viewport_free(&dvp); pdf_engine_close(edk);
                }
            }
            if (edk) pdf_engine_destroy(edk);
            if (obmp) SelectObject(mdc, obmp);
            if (bmp) DeleteObject(bmp);
            if (mdc) DeleteDC(mdc);
            if (sdc) ReleaseDC(NULL, sdc);
            free(fbbuf);
        }
        if (dc_ok) bt_log(h_out, "[PASS] Smart Dark Mode keeps dark covers dark instead of inverting to white\n");
        else { bt_log(h_out, "[FAIL] Smart Dark Mode dark cover preservation\n"); fails++; }
        if (dc_th_ok) bt_log(h_out, "[PASS] Smart Dark Mode keeps dark cover thumbnails dark\n");
        else { bt_log(h_out, "[FAIL] Smart Dark Mode dark cover thumbnail preservation\n"); fails++; }
        if (fb_dk_ok) bt_log(h_out, "[PASS] Smart Dark Mode in fallback worker preserves 64x64 color photos\n");
        else { bt_log(h_out, "[FAIL] Smart Dark Mode fallback photo preservation\n"); fails++; }
        if (fb_th_ok) bt_log(h_out, "[PASS] Smart Dark Mode in fallback thumbnails preserves 64x64 color photos\n");
        else { bt_log(h_out, "[FAIL] Smart Dark Mode fallback thumbnail photo preservation\n"); fails++; }
    }

    free(bgra);
    bt_log(h_out, "[PASS] fuzz corpus executed %d malformed/mutated PDFs with 0 crashes\n", n_hand + n_mut);
    return fails;
}
