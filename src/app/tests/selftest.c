#include "bench_internal.h"
#include "updater.h"

void bt_log(HANDLE h_out, const char *fmt, ...) {
    char buf[512];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    if (n > 0) {
        DWORD wr = 0;
        if (h_out && h_out != INVALID_HANDLE_VALUE) WriteFile(h_out, buf, (DWORD)n, &wr, NULL);
    }
}

static bool write_bytes_file(const wchar_t *path_w, const void *data, size_t len) {
    HANDLE h = CreateFileW(path_w, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD wr = 0;
    BOOL ok = (len == 0) ? TRUE : WriteFile(h, data, (DWORD)len, &wr, NULL);
    CloseHandle(h);
    return ok && (len == 0 || wr == (DWORD)len);
}

/* Generates a valid 3-page WinAnsi Spanish PDF with exact xref offsets */
static bool create_mini_spanish_pdf(const wchar_t *path_w) {
    char buf[8192];
    size_t pos = 0;
    size_t offs[10];
    int nobj = 0;

    pos += (size_t)snprintf(buf + pos, sizeof(buf) - pos, "%%PDF-1.4\n");

    offs[nobj++] = pos;
    pos += (size_t)snprintf(buf + pos, sizeof(buf) - pos, "1 0 obj\n<< /Type /Catalog /Pages 2 0 R >>\nendobj\n");

    offs[nobj++] = pos;
    pos += (size_t)snprintf(buf + pos, sizeof(buf) - pos, "2 0 obj\n<< /Type /Pages /Count 3 /Kids [ 4 0 R 6 0 R 8 0 R ] >>\nendobj\n");

    offs[nobj++] = pos;
    pos += (size_t)snprintf(buf + pos, sizeof(buf) - pos, "3 0 obj\n<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica /Encoding /WinAnsiEncoding >>\nendobj\n");

    /* WinAnsi bytes: e9=é, fa=ú, f1=ñ, f3=ó */
    const char *pages_txt[3] = {
        "BT /F1 14 Tf 50 700 Td (Hola Jes\xfa" "s y ni\xf1" "o en el cami\xf3" "n) Tj ET",
        "BT /F1 14 Tf 50 700 Td (Segunda p\xe1" "gina: Jesus sin tilde y nino sin ene) Tj ET",
        "BT /F1 14 Tf 50 700 Td (Tercera pagina limpia para impresion) Tj ET"
    };
    for (int i = 0; i < 3; i++) {
        int pobj = 4 + i * 2;
        int cobj = pobj + 1;
        size_t slen = strlen(pages_txt[i]);
        offs[nobj++] = pos;
        pos += (size_t)snprintf(buf + pos, sizeof(buf) - pos,
            "%d 0 obj\n<< /Type /Page /Parent 2 0 R /MediaBox [0 0 400 800] /Resources << /Font << /F1 3 0 R >> >> /Contents %d 0 R >>\nendobj\n",
            pobj, cobj);
        offs[nobj++] = pos;
        pos += (size_t)snprintf(buf + pos, sizeof(buf) - pos,
            "%d 0 obj\n<< /Length %zu >>\nstream\n%s\nendstream\nendobj\n",
            cobj, slen, pages_txt[i]);
    }

    size_t xref_pos = pos;
    pos += (size_t)snprintf(buf + pos, sizeof(buf) - pos, "xref\n0 %d\n0000000000 65535 f \n", nobj + 1);
    for (int i = 0; i < nobj; i++) {
        pos += (size_t)snprintf(buf + pos, sizeof(buf) - pos, "%010zu 00000 n \n", offs[i]);
    }
    pos += (size_t)snprintf(buf + pos, sizeof(buf) - pos,
        "trailer\n<< /Size %d /Root 1 0 R >>\nstartxref\n%zu\n%%%%EOF\n",
        nobj + 1, xref_pos);

    return write_bytes_file(path_w, buf, pos);
}

/* Helper to emit a valid PDF-1.4 file with arbitrary numbered objects (1..count) */
static bool write_objs_pdf(const wchar_t *path_w, const char **objs, int count) {
    char *buf = (char *)malloc(65536);
    if (!buf) return false;
    size_t pos = 0;
    size_t offs[32];
    if (count > 31) { free(buf); return false; }
    pos += (size_t)snprintf(buf + pos, 65536 - pos, "%%PDF-1.4\n");
    for (int i = 0; i < count; i++) {
        offs[i] = pos;
        pos += (size_t)snprintf(buf + pos, 65536 - pos, "%d 0 obj\n%s\nendobj\n", i + 1, objs[i]);
    }
    size_t xref_pos = pos;
    pos += (size_t)snprintf(buf + pos, 65536 - pos, "xref\n0 %d\n0000000000 65535 f \n", count + 1);
    for (int i = 0; i < count; i++) {
        pos += (size_t)snprintf(buf + pos, 65536 - pos, "%010zu 00000 n \n", offs[i]);
    }
    pos += (size_t)snprintf(buf + pos, 65536 - pos,
        "trailer\n<< /Size %d /Root 1 0 R >>\nstartxref\n%zu\n%%%%EOF\n", count + 1, xref_pos);
    bool ok = write_bytes_file(path_w, buf, pos);
    free(buf);
    return ok;
}

static bool create_hyphen_pdf(const wchar_t *path_w) {
    const char *cs = "BT /F1 14 Tf 40 700 Td (Hola Je-) Tj 0 -18 Td (s\xfas!) Tj ET";
    char cobj[512];
    snprintf(cobj, sizeof(cobj), "<< /Length %zu >>\nstream\n%s\nendstream", strlen(cs), cs);
    const char *objs[5] = {
        "<< /Type /Catalog /Pages 2 0 R >>",
        "<< /Type /Pages /Count 1 /Kids [ 4 0 R ] >>",
        "<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica /Encoding /WinAnsiEncoding >>",
        "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 400 800] /Resources << /Font << /F1 3 0 R >> >> /Contents 5 0 R >>",
        cobj
    };
    return write_objs_pdf(path_w, objs, 5);
}

static bool create_shading_pdf(const wchar_t *path_w) {
    const char *cs = "q /Sh1 sh Q q /Sh2 sh Q";
    char cobj[256];
    snprintf(cobj, sizeof(cobj), "<< /Length %zu >>\nstream\n%s\nendstream", strlen(cs), cs);
    const char *objs[8] = {
        "<< /Type /Catalog /Pages 2 0 R >>",
        "<< /Type /Pages /Count 1 /Kids [ 3 0 R ] >>",
        "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 200 200] /Resources << /Shading << /Sh1 6 0 R /Sh2 7 0 R >> >> /Contents 4 0 R >>",
        cobj,
        "<< /FunctionType 2 /Domain [0 1] /C0 [1 0 0] /C1 [0 0 1] /N 1 >>",
        "<< /ShadingType 2 /ColorSpace /DeviceRGB /Coords [0 0 200 0] /BBox [0 100 200 200] /Extend [true true] /Function 5 0 R >>",
        "<< /ShadingType 3 /ColorSpace /DeviceRGB /Coords [100 50 0 100 50 45] /BBox [0 0 200 100] /Extend [false false] /Function 5 0 R >>",
        "<< >>"
    };
    return write_objs_pdf(path_w, objs, 7);
}

static bool create_alpha_smask_pdf(const wchar_t *path_w) {
    /* 2x1 RGB blue/blue image with 2x1 grayscale SMask (1=near-transparent, 255=opaque); avoid NUL bytes for %s */
    const unsigned char img_raw[6] = { 1, 1, 255, 1, 1, 255 };
    const unsigned char sm_raw[2]  = { 1, 255 };
    char img_obj[256], sm_obj[256], cobj[256];
    snprintf(img_obj, sizeof(img_obj),
        "<< /Type /XObject /Subtype /Image /Width 2 /Height 1 /ColorSpace /DeviceRGB /BitsPerComponent 8 /SMask 6 0 R /Length 6 >>\nstream\n%c%c%c%c%c%c\nendstream",
        img_raw[0], img_raw[1], img_raw[2], img_raw[3], img_raw[4], img_raw[5]);
    snprintf(sm_obj, sizeof(sm_obj),
        "<< /Type /XObject /Subtype /Image /Width 2 /Height 1 /ColorSpace /DeviceGray /BitsPerComponent 8 /Length 2 >>\nstream\n%c%c\nendstream",
        sm_raw[0], sm_raw[1]);
    const char *cs = "q /GS1 gs 1 0 0 rg 0 100 100 100 re f Q q 200 0 0 100 0 0 cm /Im1 Do Q";
    snprintf(cobj, sizeof(cobj), "<< /Length %zu >>\nstream\n%s\nendstream", strlen(cs), cs);
    const char *objs[7] = {
        "<< /Type /Catalog /Pages 2 0 R >>",
        "<< /Type /Pages /Count 1 /Kids [ 3 0 R ] >>",
        "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 200 200] /Resources << /ExtGState << /GS1 7 0 R >> /XObject << /Im1 5 0 R >> >> /Contents 4 0 R >>",
        cobj,
        img_obj,
        sm_obj,
        "<< /Type /ExtGState /ca 0.5 /CA 0.5 >>"
    };
    return write_objs_pdf(path_w, objs, 7);
}

static bool create_blend_multiply_pdf(const wchar_t *path_w) {
    const char *cs = "q /GS1 gs 0.5 0.2 0.8 rg 20 20 100 100 re f Q";
    char cobj[256];
    snprintf(cobj, sizeof(cobj), "<< /Length %zu >>\nstream\n%s\nendstream", strlen(cs), cs);
    const char *objs[5] = {
        "<< /Type /Catalog /Pages 2 0 R >>",
        "<< /Type /Pages /Count 1 /Kids [ 3 0 R ] >>",
        "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 200 200] /Resources << /ExtGState << /GS1 5 0 R >> >> /Contents 4 0 R >>",
        cobj,
        "<< /Type /ExtGState /BM /Multiply >>"
    };
    return write_objs_pdf(path_w, objs, 5);
}

static bool create_corrupt_stream_pdf(const wchar_t *path_w) {
    const char *objs[4] = {
        "<< /Type /Catalog /Pages 2 0 R >>",
        "<< /Type /Pages /Count 1 /Kids [ 3 0 R ] >>",
        "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 200 200] /Contents 4 0 R >>",
        "<< /Filter /FlateDecode /Length 12 >>\nstream\nNOTVALIDZLIB\nendstream"
    };
    return write_objs_pdf(path_w, objs, 4);
}

static bool create_unicode_tounicode_pdf(const wchar_t *path_w) {
    const char *cmap =
        "/CIDInit /ProcSet findresource begin\n12 dict begin\nbegincmap\n"
        "1 begincodespacerange\n<01> <09>\nendcodespacerange\n"
        "9 beginbfchar\n"
        "<01> <00E1>\n<02> <0072>\n<03> <0062>\n<04> <006F>\n<05> <006C>\n"
        "<06> <03B1>\n<07> <03B2>\n<08> <03B3>\n<09> <043C>\n"
        "endbfchar\nendcmap\n";
    char cmobj[1024], cobj[256];
    snprintf(cmobj, sizeof(cmobj), "<< /Length %zu >>\nstream\n%s\nendstream", strlen(cmap), cmap);
    const char *cs = "BT /F1 14 Tf 30 700 Td <0102030405200607082009> Tj ET";
    snprintf(cobj, sizeof(cobj), "<< /Length %zu >>\nstream\n%s\nendstream", strlen(cs), cs);
    const char *objs[6] = {
        "<< /Type /Catalog /Pages 2 0 R >>",
        "<< /Type /Pages /Count 1 /Kids [ 3 0 R ] >>",
        "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 400 800] /Resources << /Font << /F1 5 0 R >> >> /Contents 4 0 R >>",
        cobj,
        "<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica /Encoding /WinAnsiEncoding /ToUnicode 6 0 R >>",
        cmobj
    };
    return write_objs_pdf(path_w, objs, 6);
}

static bool create_annot_ap_pdf(const wchar_t *path_w) {
    const char *ap_cs = "1 0 0 rg 0 0 100 50 re f";
    char apobj[256];
    snprintf(apobj, sizeof(apobj),
        "<< /Type /XObject /Subtype /Form /BBox [0 0 100 50] /Length %zu >>\nstream\n%s\nendstream",
        strlen(ap_cs), ap_cs);
    const char *objs[5] = {
        "<< /Type /Catalog /Pages 2 0 R >>",
        "<< /Type /Pages /Count 1 /Kids [ 3 0 R ] >>",
        "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 200 200] /Annots [ 4 0 R ] >>",
        "<< /Type /Annot /Subtype /FreeText /Rect [40 80 140 130] /F 4 /AP << /N 5 0 R >> >>",
        apobj
    };
    return write_objs_pdf(path_w, objs, 5);
}

static bool create_aa_triangle_pdf(const wchar_t *path_w) {
    const char *cs = "0 g 20 20 m 180 160 l 20 160 l h f";
    char cobj[256];
    snprintf(cobj, sizeof(cobj), "<< /Length %zu >>\nstream\n%s\nendstream", strlen(cs), cs);
    const char *objs[4] = {
        "<< /Type /Catalog /Pages 2 0 R >>",
        "<< /Type /Pages /Count 1 /Kids [ 3 0 R ] >>",
        "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 200 200] /Contents 4 0 R >>",
        cobj
    };
    return write_objs_pdf(path_w, objs, 4);
}

static bool create_tri_clip_pdf(const wchar_t *path_w) {
    /* Triangular clip (20,20)-(180,20)-(100,180) then fill whole 200x200 red */
    const char *cs = "q 20 20 m 180 20 l 100 180 l h W n 1 0 0 rg 0 0 200 200 re f Q";
    char cobj[256];
    snprintf(cobj, sizeof(cobj), "<< /Length %zu >>\nstream\n%s\nendstream", strlen(cs), cs);
    const char *objs[4] = {
        "<< /Type /Catalog /Pages 2 0 R >>",
        "<< /Type /Pages /Count 1 /Kids [ 3 0 R ] >>",
        "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 200 200] /Contents 4 0 R >>",
        cobj
    };
    return write_objs_pdf(path_w, objs, 4);
}

static bool create_dash_stroke_pdf(const wchar_t *path_w) {
    const char *cs = "q 0 0 0 RG 6 w 0 J [20 20] 0 d 20 100 m 180 100 l S Q";
    char cobj[256];
    snprintf(cobj, sizeof(cobj), "<< /Length %zu >>\nstream\n%s\nendstream", strlen(cs), cs);
    const char *objs[4] = {
        "<< /Type /Catalog /Pages 2 0 R >>",
        "<< /Type /Pages /Count 1 /Kids [ 3 0 R ] >>",
        "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 200 200] /Contents 4 0 R >>",
        cobj
    };
    return write_objs_pdf(path_w, objs, 4);
}

static bool create_indexed_img_pdf(const wchar_t *path_w) {
    /* 2x1 Indexed image: idx 0 = red (FF0000), idx 1 = blue (0000FF) */
    const char *cs = "q 200 0 0 200 0 0 cm /Im1 Do Q";
    char cobj[256];
    snprintf(cobj, sizeof(cobj), "<< /Length %zu >>\nstream\n%s\nendstream", strlen(cs), cs);
    const char *img_obj =
        "<< /Type /XObject /Subtype /Image /Width 2 /Height 1 /BitsPerComponent 8 "
        "/ColorSpace [/Indexed /DeviceRGB 1 <FF00000000FF>] /Length 2 >>\nstream\n\x01\x02\nendstream";
    /* Use ASCII hex? No, raw bytes 0x00 and 0x01; write manually below */
    (void)img_obj;
    char *buf = (char *)malloc(8192);
    if (!buf) return false;
    size_t pos = 0, offs[5];
    pos += (size_t)snprintf(buf + pos, 8192 - pos, "%%PDF-1.4\n");
    offs[0] = pos; pos += (size_t)snprintf(buf + pos, 8192 - pos, "1 0 obj\n<< /Type /Catalog /Pages 2 0 R >>\nendobj\n");
    offs[1] = pos; pos += (size_t)snprintf(buf + pos, 8192 - pos, "2 0 obj\n<< /Type /Pages /Count 1 /Kids [ 3 0 R ] >>\nendobj\n");
    offs[2] = pos; pos += (size_t)snprintf(buf + pos, 8192 - pos,
        "3 0 obj\n<< /Type /Page /Parent 2 0 R /MediaBox [0 0 200 200] /Resources << /XObject << /Im1 5 0 R >> >> /Contents 4 0 R >>\nendobj\n");
    offs[3] = pos; pos += (size_t)snprintf(buf + pos, 8192 - pos, "4 0 obj\n%s\nendobj\n", cobj);
    offs[4] = pos; pos += (size_t)snprintf(buf + pos, 8192 - pos,
        "5 0 obj\n<< /Type /XObject /Subtype /Image /Width 2 /Height 1 /BitsPerComponent 8 "
        "/ColorSpace [/Indexed /DeviceRGB 1 <FF00000000FF>] /Length 2 >>\nstream\n");
    buf[pos++] = 0; buf[pos++] = 1;
    pos += (size_t)snprintf(buf + pos, 8192 - pos, "\nendstream\nendobj\n");
    size_t xp = pos;
    pos += (size_t)snprintf(buf + pos, 8192 - pos, "xref\n0 6\n0000000000 65535 f \n");
    for (int i = 0; i < 5; i++) pos += (size_t)snprintf(buf + pos, 8192 - pos, "%010zu 00000 n \n", offs[i]);
    pos += (size_t)snprintf(buf + pos, 8192 - pos, "trailer\n<< /Size 6 /Root 1 0 R >>\nstartxref\n%zu\n%%%%EOF\n", xp);
    bool ok = write_bytes_file(path_w, buf, pos);
    free(buf);
    return ok;
}

static bool create_inline_img_pdf(const wchar_t *path_w) {
    /* 2x1 RGB inline image: left green, right blue */
    char *buf = (char *)malloc(4096);
    if (!buf) return false;
    char cs_pre[] = "q 200 0 0 200 0 0 cm BI /W 2 /H 1 /BPC 8 /CS /RGB ID ";
    const char cs_post[] = " EI Q";
    size_t cs_len = strlen(cs_pre) + 6 + strlen(cs_post);
    size_t pos = 0, offs[4];
    pos += (size_t)snprintf(buf + pos, 4096 - pos, "%%PDF-1.4\n");
    offs[0] = pos; pos += (size_t)snprintf(buf + pos, 4096 - pos, "1 0 obj\n<< /Type /Catalog /Pages 2 0 R >>\nendobj\n");
    offs[1] = pos; pos += (size_t)snprintf(buf + pos, 4096 - pos, "2 0 obj\n<< /Type /Pages /Count 1 /Kids [ 3 0 R ] >>\nendobj\n");
    offs[2] = pos; pos += (size_t)snprintf(buf + pos, 4096 - pos,
        "3 0 obj\n<< /Type /Page /Parent 2 0 R /MediaBox [0 0 200 200] /Contents 4 0 R >>\nendobj\n");
    offs[3] = pos; pos += (size_t)snprintf(buf + pos, 4096 - pos, "4 0 obj\n<< /Length %zu >>\nstream\n%s", cs_len, cs_pre);
    buf[pos++] = 0; ((uint8_t *)buf)[pos++] = 255; buf[pos++] = 0;
    buf[pos++] = 0; buf[pos++] = 0; ((uint8_t *)buf)[pos++] = 255;
    pos += (size_t)snprintf(buf + pos, 4096 - pos, "%s\nendstream\nendobj\n", cs_post);
    size_t xp = pos;
    pos += (size_t)snprintf(buf + pos, 4096 - pos, "xref\n0 5\n0000000000 65535 f \n");
    for (int i = 0; i < 4; i++) pos += (size_t)snprintf(buf + pos, 4096 - pos, "%010zu 00000 n \n", offs[i]);
    pos += (size_t)snprintf(buf + pos, 4096 - pos, "trailer\n<< /Size 5 /Root 1 0 R >>\nstartxref\n%zu\n%%%%EOF\n", xp);
    bool ok = write_bytes_file(path_w, buf, pos);
    free(buf);
    return ok;
}

static bool create_form_merge_pdf(const wchar_t *path_w) {
    /* Page defines /GS1 (ca=1) and /Im1? Even simpler: Page defines /GS1 (red-fill?) no, /GS1 /ca=0.5, Form defines /GS2 (ca=1) and uses /GS1! */
    const char *fcs = "q /GS1 gs 0 1 0 rg 0 0 200 200 re f Q";
    char fobj[256];
    snprintf(fobj, sizeof(fobj),
        "<< /Type /XObject /Subtype /Form /BBox [0 0 200 200] /Resources << /ExtGState << /GS2 7 0 R >> >> /Length %zu >>\nstream\n%s\nendstream",
        strlen(fcs), fcs);
    const char *pcs = "/Fm1 Do";
    char cobj[128];
    snprintf(cobj, sizeof(cobj), "<< /Length %zu >>\nstream\n%s\nendstream", strlen(pcs), pcs);
    const char *objs[7] = {
        "<< /Type /Catalog /Pages 2 0 R >>",
        "<< /Type /Pages /Count 1 /Kids [ 3 0 R ] >>",
        "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 200 200] /Resources << /ExtGState << /GS1 6 0 R >> /XObject << /Fm1 5 0 R >> >> /Contents 4 0 R >>",
        cobj,
        fobj,
        "<< /Type /ExtGState /ca 0.5 >>",
        "<< /Type /ExtGState /ca 1.0 >>"
    };
    return write_objs_pdf(path_w, objs, 7);
}

static bool create_page_labels_pdf(const wchar_t *path_w) {
    /* 5 pages: 0..1 lowercase roman (i, ii), 2..3 prefix A- + decimal starting at 3 (A-3, A-4), 4 uppercase alpha (A) */
    const char *cs = "BT /F1 12 Tf 40 700 Td (Page label test) Tj ET";
    char cobj[128];
    snprintf(cobj, sizeof(cobj), "<< /Length %zu >>\nstream\n%s\nendstream", strlen(cs), cs);
    const char *objs[9] = {
        "<< /Type /Catalog /Pages 2 0 R /PageLabels << /Nums [ 0 << /S /r >> 2 << /P (A-) /S /D /St 3 >> 4 << /S /A >> ] >> >>",
        "<< /Type /Pages /Count 5 /Kids [ 4 0 R 5 0 R 6 0 R 7 0 R 8 0 R ] >>",
        "<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica /Encoding /WinAnsiEncoding >>",
        "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 200 200] /Resources << /Font << /F1 3 0 R >> >> /Contents 9 0 R >>",
        "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 200 200] /Resources << /Font << /F1 3 0 R >> >> /Contents 9 0 R >>",
        "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 200 200] /Resources << /Font << /F1 3 0 R >> >> /Contents 9 0 R >>",
        "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 200 200] /Resources << /Font << /F1 3 0 R >> >> /Contents 9 0 R >>",
        "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 200 200] /Resources << /Font << /F1 3 0 R >> >> /Contents 9 0 R >>",
        cobj
    };
    return write_objs_pdf(path_w, objs, 9);
}

static bool create_smart_dark_photo_pdf(const wchar_t *path_w) {
    /* 64x64 bright red RGB photo image (should stay red, NOT turn dark cyan, in Dark Mode) */
    const size_t img_len = 64u * 64u * 3u;
    size_t cap = img_len + 4096u;
    char *buf = (char *)malloc(cap);
    if (!buf) return false;
    const char *cs = "q 160 0 0 160 20 20 cm /Im1 Do Q";
    size_t pos = 0, offs[5];
    pos += (size_t)snprintf(buf + pos, cap - pos, "%%PDF-1.4\n");
    offs[0] = pos; pos += (size_t)snprintf(buf + pos, cap - pos, "1 0 obj\n<< /Type /Catalog /Pages 2 0 R >>\nendobj\n");
    offs[1] = pos; pos += (size_t)snprintf(buf + pos, cap - pos, "2 0 obj\n<< /Type /Pages /Count 1 /Kids [ 3 0 R ] >>\nendobj\n");
    offs[2] = pos; pos += (size_t)snprintf(buf + pos, cap - pos,
        "3 0 obj\n<< /Type /Page /Parent 2 0 R /MediaBox [0 0 200 200] /Resources << /XObject << /Im1 5 0 R >> >> /Contents 4 0 R >>\nendobj\n");
    offs[3] = pos; pos += (size_t)snprintf(buf + pos, cap - pos,
        "4 0 obj\n<< /Length %zu >>\nstream\n%s\nendstream\nendobj\n", strlen(cs), cs);
    offs[4] = pos; pos += (size_t)snprintf(buf + pos, cap - pos,
        "5 0 obj\n<< /Type /XObject /Subtype /Image /Width 64 /Height 64 /BitsPerComponent 8 /ColorSpace /DeviceRGB /Length %zu >>\nstream\n", img_len);
    for (size_t i = 0; i < 64u * 64u; i++) {
        ((uint8_t *)buf)[pos++] = 250; buf[pos++] = 10; buf[pos++] = 10;
    }
    pos += (size_t)snprintf(buf + pos, cap - pos, "\nendstream\nendobj\n");
    size_t xp = pos;
    pos += (size_t)snprintf(buf + pos, cap - pos, "xref\n0 6\n0000000000 65535 f \n");
    for (int i = 0; i < 5; i++) pos += (size_t)snprintf(buf + pos, cap - pos, "%010zu 00000 n \n", offs[i]);
    pos += (size_t)snprintf(buf + pos, cap - pos, "trailer\n<< /Size 6 /Root 1 0 R >>\nstartxref\n%zu\n%%%%EOF\n", xp);
    bool ok = write_bytes_file(path_w, buf, pos);
    free(buf);
    return ok;
}

static void delete_dir_contents(const wchar_t *dir) {
    wchar_t pat[MAX_PATH * 2];
    swprintf(pat, MAX_PATH * 2, L"%s\\*", dir);
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(pat, &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0) continue;
        wchar_t full[MAX_PATH * 2];
        swprintf(full, MAX_PATH * 2, L"%s\\%s", dir, fd.cFileName);
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            delete_dir_contents(full);
            RemoveDirectoryW(full);
        } else {
            DeleteFileW(full);
        }
    } while (FindNextFileW(h, &fd));
    FindClose(h);
}

HANDLE bt_get_cli_stdout(void) {
    HANDLE h_out = GetStdHandle(STD_OUTPUT_HANDLE);
    if (!h_out || h_out == INVALID_HANDLE_VALUE) {
        AttachConsole(ATTACH_PARENT_PROCESS);
        h_out = GetStdHandle(STD_OUTPUT_HANDLE);
    }
    return h_out;
}

int run_selftest(void) {
    HANDLE h_out = bt_get_cli_stdout();
    int fails = 0;

#define ST_CHECK(cond, msg) do { \
    if (cond) { bt_log(h_out, "[PASS] %s\n", msg); } \
    else { bt_log(h_out, "[FAIL] %s\n", msg); fails++; } \
} while (0)

    wchar_t tmp_base[MAX_PATH] = {0};
    GetTempPathW(MAX_PATH, tmp_base);
    wchar_t test_dir[MAX_PATH * 2];
    swprintf(test_dir, MAX_PATH * 2, L"%sniro_selftest_%lu", tmp_base, (unsigned long)GetCurrentProcessId());
    CreateDirectoryW(test_dir, NULL);

    /* Isolate LOCALAPPDATA so user settings/history are never touched */
    wchar_t old_local[MAX_PATH] = {0};
    GetEnvironmentVariableW(L"LOCALAPPDATA", old_local, MAX_PATH);
    SetEnvironmentVariableW(L"LOCALAPPDATA", test_dir);

    bt_log(h_out, "=== NIROPDF v%s SELFTEST ===\n", NIRO_VERSION_STR_A);

    /* 1. Storage JSON round-trip & corruption resilience */
    AppSettings s_in = { THEME_DARK, VIEW_CONTINUOUS, LANG_EN, false, true };
    storage_save_settings(&s_in);
    AppSettings s_out;
    storage_load_settings(&s_out);
    ST_CHECK(s_out.theme == THEME_DARK && s_out.view_mode == VIEW_CONTINUOUS && s_out.language == LANG_EN,
             "storage settings.json round-trip");

    HistoryEntry h1; memset(&h1, 0, sizeof(h1));
    wcscpy_s(h1.file_path, MAX_PATH * 2, L"C:\\Libros\\Biblia \"Spa\"\\test.pdf");
    h1.last_page_index = 41; h1.page_count = 100; h1.zoom_mode = ZOOM_FIT_PAGE; h1.zoom = 1.25; h1.rotation_steps = 1;
    storage_upsert_history(&h1);

    HistoryEntry h2; memset(&h2, 0, sizeof(h2));
    wcscpy_s(h2.file_path, MAX_PATH * 2, L"C:\\Libros\\Segundo.pdf");
    h2.last_page_index = 2; h2.page_count = 10; h2.zoom_mode = ZOOM_MANUAL; h2.zoom = 1.5; h2.rotation_steps = 0;
    storage_upsert_history(&h2);

    HistoryEntry list[NIRO_MAX_HISTORY];
    int32_t hn = storage_load_history(list, NIRO_MAX_HISTORY);
    ST_CHECK(hn == 2 && wcscmp(list[0].file_path, h2.file_path) == 0 && wcscmp(list[1].file_path, h1.file_path) == 0,
             "storage history.json ordering & escaped quotes");

    storage_remove_history(h2.file_path);
    hn = storage_load_history(list, NIRO_MAX_HISTORY);
    ST_CHECK(hn == 1 && list[0].last_page_index == 41, "storage history.json remove single entry");

    i18n_set_language(LANG_ES);
    wchar_t rel_es[64] = {0};
    storage_format_relative_utc(list[0].last_opened_utc, rel_es, 64);
    i18n_set_language(LANG_EN);
    wchar_t rel_en[64] = {0};
    storage_format_relative_utc(list[0].last_opened_utc, rel_en, 64);
    ST_CHECK(wcsncmp(rel_es, L"Hoy,", 4) == 0 && wcsncmp(rel_en, L"Today,", 6) == 0,
             "storage relative timestamp localization ES/EN");

    /* Settings round-trip with VIEW_TWO_PAGE & auto_crop */
    AppSettings st_in = { THEME_SEPIA, VIEW_TWO_PAGE, LANG_EN, true };
    storage_save_settings(&st_in);
    AppSettings st_out;
    storage_load_settings(&st_out);
    ST_CHECK(st_out.theme == THEME_SEPIA && st_out.view_mode == VIEW_TWO_PAGE &&
             st_out.language == LANG_EN && st_out.auto_crop == true,
             "storage settings.json round-trip (Book view + auto_crop)");

    /* Open tabs round-trip */
    OpenTabsSession ots_in; memset(&ots_in, 0, sizeof(ots_in));
    ots_in.count = 2; ots_in.active_index = 1;
    wcscpy_s(ots_in.paths[0], MAX_PATH * 2, L"C:\\a.pdf");
    wcscpy_s(ots_in.paths[1], MAX_PATH * 2, L"C:\\b.pdf");
    storage_save_open_tabs(&ots_in);
    OpenTabsSession ots_out;
    bool ots_ok = storage_load_open_tabs(&ots_out);
    ST_CHECK(ots_ok && ots_out.count == 2 && ots_out.active_index == 1, "storage open_tabs.json round-trip");

    /* Appendices multi-doc */
    AppendixEntry ap[2]; memset(ap, 0, sizeof(ap));
    wcscpy_s(ap[0].name, 128, L"Índice"); ap[0].start_page_index = 5;
    wcscpy_s(ap[1].name, 128, L"Notas");  ap[1].start_page_index = 9;
    storage_save_appendices(L"C:\\doc1.pdf", ap, 2);
    storage_save_appendices(L"C:\\doc2.pdf", ap, 1);
    AppendixEntry ap_out[4];
    ST_CHECK(storage_load_appendices(L"C:\\doc1.pdf", ap_out, 4) == 2 &&
             storage_load_appendices(L"C:\\doc2.pdf", ap_out, 4) == 1,
             "storage appendices.json multi-document");

    /* Sessions round-trip */
    ReadingSessionPlan sp; memset(&sp, 0, sizeof(sp));
    session_generate_id(sp.id);
    wcscpy_s(sp.name, 128, L"Estudio");
    sp.target_minutes = 45;
    session_add_second(&sp);
    storage_save_sessions(&sp, 1);
    ReadingSessionPlan sp_out[4];
    ST_CHECK(storage_load_sessions(sp_out, 4) == 1 && sp_out[0].today_seconds == 1 && sp_out[0].target_minutes == 45,
             "storage sessions.json round-trip");

    /* Corrupted/truncated JSON resilience */
    wchar_t bad_hist[MAX_PATH * 2];
    swprintf(bad_hist, MAX_PATH * 2, L"%s\\LectorPdf\\history.json", test_dir);
    const char *corrupt = "[{\"FilePath\":\"C:\\\\a\\\"b\\u00e1.pdf\",\"LastPageIndex\":9,\"PageCount\":10},{\"FilePath\":\"trunc";
    write_bytes_file(bad_hist, corrupt, strlen(corrupt));
    hn = storage_load_history(list, NIRO_MAX_HISTORY);
    ST_CHECK(hn == 1, "storage JSON corruption & \\u00e1 escape resilience");

    /* 2. Viewport math (4096 pages mixed heights + rotation) */
    ViewportLayout vp;
    viewport_init(&vp, 4096, 612.0f, 792.0f);
    viewport_update_page_size(&vp, 100, 400.0f, 600.0f);
    viewport_set_rotation(&vp, 1);
    float dw = 0, dh = 0;
    viewport_get_page_display_size(&vp, 100, &dw, &dh);
    int32_t p_hit = viewport_page_at_y_pts(&vp, (float)(viewport_get_page_y_px(&vp, 2500, 1.0) + 10.0));
    int32_t vis0 = 0, vis1 = 0;
    viewport_find_visible_range(&vp, viewport_get_page_y_px(&vp, 500, 1.0), 800, 1.0, &vis0, &vis1);
    ST_CHECK(fabsf(dw - 600.0f) < 0.1f && fabsf(dh - 400.0f) < 0.1f && p_hit == 2500 && vis0 <= 500 && vis1 >= 500,
             "viewport 4096-page math, binary search, and rotation");
    viewport_free(&vp);

    /* 3. PDF Engine resilience & features */
    PdfEngineState *eng = pdf_engine_create(NIRO_MUPDF_STORE_BYTES);
    ST_CHECK(eng != NULL, "pdf_engine_create");

    wchar_t p_empty[MAX_PATH * 2], p_junk[MAX_PATH * 2], p_trunc[MAX_PATH * 2], p_valid[MAX_PATH * 2], p_enc[MAX_PATH * 2];
    swprintf(p_empty, MAX_PATH * 2, L"%s\\empty.pdf", test_dir);
    swprintf(p_junk,  MAX_PATH * 2, L"%s\\junk.pdf",  test_dir);
    swprintf(p_trunc, MAX_PATH * 2, L"%s\\trunc.pdf", test_dir);
    swprintf(p_valid, MAX_PATH * 2, L"%s\\valid.pdf", test_dir);
    swprintf(p_enc,   MAX_PATH * 2, L"%s\\enc.pdf",   test_dir);

    write_bytes_file(p_empty, "", 0);
    write_bytes_file(p_junk,  "not a pdf at all!", 17);
    write_bytes_file(p_trunc, "%PDF-1.4\n1 0 obj\n<< /Type /Catalog", 34);

    int32_t pc = 0; float pw = 0, ph = 0; bool npw = false; wchar_t err[256] = {0};
    ST_CHECK(!pdf_engine_open_ex(eng, p_empty, NULL, &pc, &pw, &ph, &npw, err, 256), "reject 0-byte PDF cleanly");
    ST_CHECK(!pdf_engine_open_ex(eng, p_junk,  NULL, &pc, &pw, &ph, &npw, err, 256), "reject garbage PDF cleanly");
    ST_CHECK(!pdf_engine_open_ex(eng, p_trunc, NULL, &pc, &pw, &ph, &npw, err, 256), "reject truncated PDF cleanly");

    ST_CHECK(create_mini_spanish_pdf(p_valid), "generate synthetic 3-page Spanish PDF");
    bool opened = pdf_engine_open_ex(eng, p_valid, NULL, &pc, &pw, &ph, &npw, err, 256);
    ST_CHECK(opened && pc == 3 && fabsf(pw - 400.0f) < 1.0f && fabsf(ph - 800.0f) < 1.0f, "open valid 3-page PDF");
    PdfEngineStats st_open = {0};
    pdf_engine_get_stats(eng, &st_open);
    ST_CHECK(opened && st_open.nirocore_active && !st_open.fallback_active && st_open.xref_count > 0,
             "NiroCore opens normal PDF with zero MuPDF fallback");

    /* Render Light / Sepia / Dark + thumbnail */
    if (opened) {
        ViewportLayout dvp;
        viewport_init(&dvp, pc, pw, ph);
        HDC sdc = GetDC(NULL);
        HDC mdc = CreateCompatibleDC(sdc);
        HBITMAP mbmp = CreateCompatibleBitmap(sdc, 512, 512);
        SelectObject(mdc, mbmp);
        for (int rot = 0; rot < 4; rot++) {
            viewport_set_rotation(&dvp, rot);
            pdf_engine_paint_single_page(eng, mdc, 0, 512, 512, &dvp, 0, 0, 0, 0.8, (ReadingTheme)(rot % 3), NULL, 0, -1, NULL);
        }
        pdf_engine_paint_viewport(eng, mdc, 0, 512, 512, &dvp, 0, 0, 0.5, THEME_LIGHT, false, NULL, 0, -1, NULL);
        int tw = 0, th = 0;
        HBITMAP tb = pdf_engine_render_thumbnail(eng, 0, 120, 160, THEME_DARK, &tw, &th);
        ST_CHECK(tb != NULL && tw > 0 && th > 0, "render single/continuous/rotated/themed + thumbnail");
        if (tb) DeleteObject(tb);
        /* Two-page book spread layout & render */
        viewport_set_rotation(&dvp, 0);
        int32_t li = -1, ri = -1;
        int lx = 0, ly = 0, lw = 0, lh = 0, rx = 0, ry = 0, rw = 0, rh = 0;
        pdf_engine_two_page_layout(&dvp, 0, 1024, 768, 0.5, 24.0, 12.0, 0.0, 0.0,
                                   &li, &ri, &lx, &ly, &lw, &lh, &rx, &ry, &rw, &rh, NULL, NULL);
        pdf_engine_paint_two_page(eng, mdc, 0, 512, 512, &dvp, 0, 0, 0, 0.4, THEME_LIGHT, NULL, 0, -1, NULL);
        ST_CHECK(li == 0 && ri == 1 && lw > 0 && rw > 0 && rx >= lx + lw,
                 "two-page book spread layout & render");

        /* Auto-crop white margins */
        float raw_w = 0.0f, raw_h = 0.0f, crop_w = 0.0f, crop_h = 0.0f;
        pdf_engine_get_page_size(eng, 0, &raw_w, &raw_h);
        pdf_engine_set_auto_crop(eng, true);
        pdf_engine_get_page_size(eng, 0, &crop_w, &crop_h);
        pdf_engine_paint_single_page(eng, mdc, 0, 512, 512, &dvp, 0, 0, 0, 0.8, THEME_LIGHT, NULL, 0, -1, NULL);
        pdf_engine_set_auto_crop(eng, false);
        ST_CHECK(pdf_engine_get_auto_crop(eng) == false && crop_w > 16.0f && crop_h > 16.0f &&
                 (crop_w < raw_w || crop_h < raw_h),
                 "auto-crop white margins shrinks effective page bounds");

        PdfEngineStats st_ren = {0};
        pdf_engine_get_stats(eng, &st_ren);
        ST_CHECK(st_ren.nirocore_pages_rendered > 0 && st_ren.fallback_pages_rendered == 0 && !st_ren.fallback_active,
                 "NiroRender handles single/two-page/continuous/auto-crop/thumbnails without fallback");

        DeleteObject(mbmp);
        DeleteDC(mdc);
        ReleaseDC(NULL, sdc);
        viewport_free(&dvp);

        /* Accent-insensitive search respecting ñ + context snippets */
        SearchClient *sc = search_client_create(NULL);
        search_client_start(sc, eng, L"jesus", 0, false);
        search_client_wait(sc);
        int32_t m_jesus = search_client_match_count(sc);
        bool snip_ok = false;
        int32_t smc = 0;
        const SearchMatch *sm = search_client_lock_matches(sc, &smc);
        const SearchSnippet *sn = search_client_get_snippets_locked(sc);
        if (sm && sn && smc >= 1) {
            size_t slen = wcslen(sn[0].text);
            snip_ok = (slen >= 5 && sn[0].match_len >= 5 &&
                       (size_t)sn[0].match_start + (size_t)sn[0].match_len <= slen);
        }
        search_client_unlock_matches(sc);

        search_client_start(sc, eng, L"niño", 0, false);
        search_client_wait(sc);
        int32_t m_nino_tilde = search_client_match_count(sc);

        search_client_start(sc, eng, L"nino", 0, false);
        search_client_wait(sc);
        int32_t m_nino_plain = search_client_match_count(sc);

        /* Verify wrapped search (start_page=1 -> [p.1, p.2, p.0]) renders yellow highlight pixels on p.0 */
        bool hl_yellow_ok = false;
        search_client_start(sc, eng, L"jesus", 1, false);
        search_client_wait(sc);
        int32_t wmc = 0;
        const SearchMatch *wm = search_client_lock_matches(sc, &wmc);
        if (wm && wmc == 2) {
            ViewportLayout hvp;
            viewport_init(&hvp, pc, pw, ph);
            BITMAPINFO bmi; memset(&bmi, 0, sizeof(bmi));
            bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
            bmi.bmiHeader.biWidth = 512;
            bmi.bmiHeader.biHeight = -512;
            bmi.bmiHeader.biPlanes = 1;
            bmi.bmiHeader.biBitCount = 32;
            bmi.bmiHeader.biCompression = BI_RGB;
            void *hbits = NULL;
            HDC hsdc = GetDC(NULL);
            HBITMAP hbmp = CreateDIBSection(hsdc, &bmi, DIB_RGB_COLORS, &hbits, NULL, 0);
            HDC hmdc = CreateCompatibleDC(hsdc);
            if (hbmp && hbits && hmdc) {
                SelectObject(hmdc, hbmp);
                pdf_engine_paint_single_page(eng, hmdc, 0, 512, 512, &hvp, 0, 0, 0, 0.8, THEME_LIGHT, wm, wmc, 1, NULL);
                const uint8_t *px = (const uint8_t *)hbits;
                int yellow_px = 0;
                for (int i = 0; i < 512 * 512; i++) {
                    uint8_t b = px[i * 4 + 0], g = px[i * 4 + 1], r = px[i * 4 + 2];
                    if (r > 220 && g > 170 && b < 160) yellow_px++;
                }
                hl_yellow_ok = (yellow_px > 20);
            }
            if (hmdc) DeleteDC(hmdc);
            if (hbmp) DeleteObject(hbmp);
            ReleaseDC(NULL, hsdc);
            viewport_free(&hvp);
        }
        search_client_unlock_matches(sc);
        search_client_destroy(sc);

        ST_CHECK(m_jesus == 2 && m_nino_tilde == 1 && m_nino_plain == 1,
                 "accent-insensitive search (jesus=2) respecting ñ (niño=1, nino=1)");
        ST_CHECK(snip_ok, "search context snippets non-empty with valid highlight bounds");
        ST_CHECK(hl_yellow_ok, "wrapped search renders yellow highlight pixels on target page");

        /* Char hit-test & text copy */
        int32_t cidx = pdf_engine_hit_test_char(eng, 0, 55.0f, 98.0f, 30.0f);
        wchar_t *copied = (cidx >= 0) ? pdf_engine_copy_selection_text(eng, 0, 0, 4) : NULL;
        ST_CHECK(cidx >= 0 && copied != NULL && wcslen(copied) == 4, "char hit-test & selection text copy");
        free(copied);
    }

    /* Trigram bloom filter index unit test */
    {
        NiroTrigramIndex tidx;
        bool b_ok = niro_index_builder_init(&tidx, 3, 123456ULL);
        const uint32_t p0_txt[] = { 'h','o','l','a',' ','j','e','s','u','s' };
        const uint32_t p1_txt[] = { 's','e','g','u','n','d','a',' ','p','a','g' };
        const uint32_t p2_txt[] = { 't','e','r','c','e','r','a',' ','l','i','m' };
        const uint32_t q_hit[]  = { 'j','e','s','u','s' };
        const uint32_t q_miss[] = { 'z','z','q','x','k' };
        if (b_ok) {
            niro_index_builder_add_page_norm(&tidx, 0, p0_txt, sizeof(p0_txt)/sizeof(p0_txt[0]));
            niro_index_builder_add_page_norm(&tidx, 1, p1_txt, sizeof(p1_txt)/sizeof(p1_txt[0]));
            niro_index_builder_add_page_norm(&tidx, 2, p2_txt, sizeof(p2_txt)/sizeof(p2_txt[0]));
            b_ok = niro_index_builder_save(&tidx, p_valid);
            niro_index_builder_free(&tidx);
        }
        NiroIndexView iv = {0};
        bool v_ok = b_ok && niro_index_open_view(p_valid, 123456ULL, 3, &iv);
        bool match_ok = v_ok &&
                        niro_index_page_may_match(&iv, 0, q_hit, 5) &&
                        !niro_index_page_may_match(&iv, 1, q_miss, 5) &&
                        !niro_index_page_may_match(&iv, 2, q_miss, 5);
        if (v_ok) niro_index_close_view(&iv);
        ST_CHECK(match_ok, "niro_index trigram bloom save/reload/filter");
    }

    /* Encrypted AES-128 PDF password flow (via sandboxed niro_fallback.exe) */
    bool enc_created = pdf_engine_create_encrypted_test_pdf(p_valid, p_enc, "niro123");
    ST_CHECK(enc_created, "create AES-128 encrypted test PDF");
    if (enc_created) {
        npw = false;
        bool r_none = pdf_engine_open_ex(eng, p_enc, NULL, &pc, &pw, &ph, &npw, err, 256);
        ST_CHECK(!r_none && npw, "encrypted PDF requests password when NULL");

        npw = false;
        bool r_bad = pdf_engine_open_ex(eng, p_enc, "wrong", &pc, &pw, &ph, &npw, err, 256);
        ST_CHECK(!r_bad && npw, "encrypted PDF rejects wrong password");

        npw = false;
        bool r_ok = pdf_engine_open_ex(eng, p_enc, "niro123", &pc, &pw, &ph, &npw, err, 256);
        PdfEngineStats st_enc = {0};
        pdf_engine_get_stats(eng, &st_enc);
        bt_log(h_out, "[INFO] fallback sandbox: active=%d low_integrity=%d job_sandbox=%d\n",
               (int)st_enc.fallback_active, (int)st_enc.fallback_low_integrity, (int)st_enc.fallback_job_sandbox);
        ST_CHECK(r_ok && !npw && pc == 3 && st_enc.fallback_active,
                 "encrypted PDF opens with valid password inside fallback worker");
        pdf_engine_close(eng);
        PdfEngineStats st_closed = {0};
        pdf_engine_get_stats(eng, &st_closed);
        ST_CHECK(!st_closed.fallback_active, "fallback worker terminated on document close");
    }

    pdf_engine_destroy(eng);

    /* Expanded NiroCore corpus: hyphenation, Shading, ca/SMask, fallback BM, corrupt stream, Unicode ToUnicode */
    {
        wchar_t p_hyph[MAX_PATH * 2], p_shad[MAX_PATH * 2], p_smask[MAX_PATH * 2];
        wchar_t p_bm[MAX_PATH * 2], p_badz[MAX_PATH * 2], p_uni[MAX_PATH * 2];
        swprintf(p_hyph,  MAX_PATH * 2, L"%s\\hyph.pdf",  test_dir);
        swprintf(p_shad,  MAX_PATH * 2, L"%s\\shad.pdf",  test_dir);
        swprintf(p_smask, MAX_PATH * 2, L"%s\\smask.pdf", test_dir);
        swprintf(p_bm,    MAX_PATH * 2, L"%s\\bm.pdf",    test_dir);
        swprintf(p_badz,  MAX_PATH * 2, L"%s\\badz.pdf",  test_dir);
        swprintf(p_uni,   MAX_PATH * 2, L"%s\\uni.pdf",   test_dir);

        PdfEngineState *e2 = pdf_engine_create(NIRO_MUPDF_STORE_BYTES);
        /* 1. Hyphenated line-break search ("Je-\nsús" -> "jesus") */
        bool hyph_ok = false;
        int32_t hyph_cnt = -1;
        if (create_hyphen_pdf(p_hyph) && pdf_engine_open_ex(e2, p_hyph, NULL, &pc, &pw, &ph, &npw, err, 256)) {
            SearchClient *sc2 = search_client_create(NULL);
            search_client_start(sc2, e2, L"jesus", 0, false);
            search_client_wait(sc2);
            hyph_cnt = search_client_match_count(sc2);
            /* Split across 2 lines yields 2 highlight rects on page 0 for the single word */
            int32_t hmc = 0;
            const SearchMatch *hm = search_client_lock_matches(sc2, &hmc);
            hyph_ok = (hm && hmc >= 1 && hm[0].page_index == 0 && hyph_cnt == 2);
            search_client_unlock_matches(sc2);
            search_client_destroy(sc2);
            pdf_engine_close(e2);
        }
        if (!hyph_ok) bt_log(h_out, "  [DIAG hyph] count=%d\n", hyph_cnt);
        ST_CHECK(hyph_ok, "hyphenated line-break search joins 'Je-\\nsus' -> 'jesus'");

        /* 2. Native Type 2 Axial & Type 3 Radial Shading (zero fallback) */
        bool shad_ok = false;
        if (create_shading_pdf(p_shad) && pdf_engine_open_ex(e2, p_shad, NULL, &pc, &pw, &ph, &npw, err, 256)) {
            ViewportLayout svp; viewport_init(&svp, pc, pw, ph);
            int px0 = 0, py0 = 0, ppw = 0, pph = 0;
            pdf_engine_single_page_layout(&svp, 0, 260, 260, 1.0, 24.0, 0.0, 0.0, &px0, &py0, &ppw, &pph, NULL, NULL);
            BITMAPINFO bmi; memset(&bmi, 0, sizeof(bmi));
            bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
            bmi.bmiHeader.biWidth = 260; bmi.bmiHeader.biHeight = -260;
            bmi.bmiHeader.biPlanes = 1; bmi.bmiHeader.biBitCount = 32; bmi.bmiHeader.biCompression = BI_RGB;
            void *sbits = NULL; HDC ssdc = GetDC(NULL);
            HBITMAP sbmp = CreateDIBSection(ssdc, &bmi, DIB_RGB_COLORS, &sbits, NULL, 0);
            HDC smdc = CreateCompatibleDC(ssdc);
            if (sbmp && sbits && smdc) {
                SelectObject(smdc, sbmp);
                pdf_engine_paint_single_page(e2, smdc, 0, 260, 260, &svp, 0, 0, 0, 1.0, THEME_LIGHT, NULL, 0, -1, NULL);
                const uint8_t *px = (const uint8_t *)sbits;
                const uint8_t *pl = px + ((py0 + 50) * 260 + (px0 + 10)) * 4;
                const uint8_t *pr = px + ((py0 + 50) * 260 + (px0 + 190)) * 4;
                const uint8_t *pcen = px + ((py0 + 150) * 260 + (px0 + 100)) * 4;
                PdfEngineStats st_s = {0}; pdf_engine_get_stats(e2, &st_s);
                shad_ok = (st_s.fallback_pages_rendered == 0 && !st_s.fallback_active &&
                           pl[2] > 200 && pl[0] < 60 && pr[0] > 200 && pr[2] < 60 && pcen[2] > 200);
                if (!shad_ok) bt_log(h_out, "  [DIAG shad] off=(%d,%d) fb=%d act=%d pl=(%u,%u,%u) pr=(%u,%u,%u) pcen=(%u,%u,%u)\n",
                    px0, py0, st_s.fallback_pages_rendered, (int)st_s.fallback_active,
                    pl[2], pl[1], pl[0], pr[2], pr[1], pr[0], pcen[2], pcen[1], pcen[0]);
            }
            if (smdc) DeleteDC(smdc); if (sbmp) DeleteObject(sbmp);
            ReleaseDC(NULL, ssdc); viewport_free(&svp);
            pdf_engine_close(e2);
        }
        ST_CHECK(shad_ok, "native Type 2 axial & Type 3 radial shading render without fallback");

        /* 3. Native ExtGState ca=0.5 & 8-bit grayscale Image /SMask (zero fallback) */
        bool smask_ok = false;
        if (create_alpha_smask_pdf(p_smask) && pdf_engine_open_ex(e2, p_smask, NULL, &pc, &pw, &ph, &npw, err, 256)) {
            ViewportLayout svp; viewport_init(&svp, pc, pw, ph);
            int px0 = 0, py0 = 0, ppw = 0, pph = 0;
            pdf_engine_single_page_layout(&svp, 0, 260, 260, 1.0, 24.0, 0.0, 0.0, &px0, &py0, &ppw, &pph, NULL, NULL);
            BITMAPINFO bmi; memset(&bmi, 0, sizeof(bmi));
            bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
            bmi.bmiHeader.biWidth = 260; bmi.bmiHeader.biHeight = -260;
            bmi.bmiHeader.biPlanes = 1; bmi.bmiHeader.biBitCount = 32; bmi.bmiHeader.biCompression = BI_RGB;
            void *sbits = NULL; HDC ssdc = GetDC(NULL);
            HBITMAP sbmp = CreateDIBSection(ssdc, &bmi, DIB_RGB_COLORS, &sbits, NULL, 0);
            HDC smdc = CreateCompatibleDC(ssdc);
            if (sbmp && sbits && smdc) {
                SelectObject(smdc, sbmp);
                pdf_engine_paint_single_page(e2, smdc, 0, 260, 260, &svp, 0, 0, 0, 1.0, THEME_LIGHT, NULL, 0, -1, NULL);
                const uint8_t *px = (const uint8_t *)sbits;
                const uint8_t *p_red = px + ((py0 + 50) * 260 + (px0 + 50)) * 4;
                const uint8_t *p_tr = px + ((py0 + 150) * 260 + (px0 + 50)) * 4;
                const uint8_t *p_bl = px + ((py0 + 150) * 260 + (px0 + 150)) * 4;
                PdfEngineStats st_m = {0}; pdf_engine_get_stats(e2, &st_m);
                smask_ok = (st_m.fallback_pages_rendered == 0 && !st_m.fallback_active &&
                            p_red[2] > 235 && p_red[1] > 100 && p_red[1] < 160 &&
                            p_tr[0] > 240 && p_tr[1] > 240 && p_tr[2] > 240 &&
                            p_bl[0] > 235 && p_bl[2] < 20);
                if (!smask_ok) bt_log(h_out, "  [DIAG smask] off=(%d,%d) fb=%d act=%d red=(%u,%u,%u) tr=(%u,%u,%u) bl=(%u,%u,%u)\n",
                    px0, py0, st_m.fallback_pages_rendered, (int)st_m.fallback_active,
                    p_red[2], p_red[1], p_red[0], p_tr[2], p_tr[1], p_tr[0], p_bl[2], p_bl[1], p_bl[0]);
            }
            if (smdc) DeleteDC(smdc); if (sbmp) DeleteObject(sbmp);
            ReleaseDC(NULL, ssdc); viewport_free(&svp);
            pdf_engine_close(e2);
        }
        ST_CHECK(smask_ok, "native ExtGState ca=0.5 & 8-bit Image /SMask render without fallback");

        /* 4. Complex ExtGState (/BM /Multiply) delegates cleanly to sandboxed fallback worker */
        bool bm_ok = false;
        if (create_blend_multiply_pdf(p_bm) && pdf_engine_open_ex(e2, p_bm, NULL, &pc, &pw, &ph, &npw, err, 256)) {
            ViewportLayout svp; viewport_init(&svp, pc, pw, ph);
            HDC ssdc = GetDC(NULL); HDC smdc = CreateCompatibleDC(ssdc);
            HBITMAP sbmp = CreateCompatibleBitmap(ssdc, 200, 200); SelectObject(smdc, sbmp);
            pdf_engine_paint_single_page(e2, smdc, 0, 200, 200, &svp, 0, 0, 0, 1.0, THEME_LIGHT, NULL, 0, -1, NULL);
            PdfEngineStats st_bm = {0}; pdf_engine_get_stats(e2, &st_bm);
            bm_ok = (st_bm.fallback_pages_rendered >= 1 && st_bm.fallback_low_integrity && st_bm.fallback_job_sandbox);
            DeleteObject(sbmp); DeleteDC(smdc); ReleaseDC(NULL, ssdc); viewport_free(&svp);
            pdf_engine_close(e2);
            PdfEngineStats st_bmc = {0}; pdf_engine_get_stats(e2, &st_bmc);
            bm_ok = bm_ok && !st_bmc.fallback_active;
        }
        ST_CHECK(bm_ok, "complex /BM /Multiply delegates to sandboxed fallback and closes cleanly");

        /* 5. Corrupt Flate stream resilience (no crash/leak under ASAN) */
        bool badz_ok = create_corrupt_stream_pdf(p_badz);
        if (badz_ok && pdf_engine_open_ex(e2, p_badz, NULL, &pc, &pw, &ph, &npw, err, 256)) {
            ViewportLayout svp; viewport_init(&svp, pc, pw, ph);
            HDC ssdc = GetDC(NULL); HDC smdc = CreateCompatibleDC(ssdc);
            HBITMAP sbmp = CreateCompatibleBitmap(ssdc, 200, 200); SelectObject(smdc, sbmp);
            pdf_engine_paint_single_page(e2, smdc, 0, 200, 200, &svp, 0, 0, 0, 1.0, THEME_LIGHT, NULL, 0, -1, NULL);
            DeleteObject(sbmp); DeleteDC(smdc); ReleaseDC(NULL, ssdc); viewport_free(&svp);
            pdf_engine_close(e2);
        }
        ST_CHECK(badz_ok, "corrupt FlateDecode stream handled safely without crash");

        /* 6. Multilingual Unicode /ToUnicode (Spanish + Greek + Cyrillic) */
        bool uni_ok = false;
        if (create_unicode_tounicode_pdf(p_uni) && pdf_engine_open_ex(e2, p_uni, NULL, &pc, &pw, &ph, &npw, err, 256)) {
            SearchClient *sc2 = search_client_create(NULL);
            search_client_start(sc2, e2, L"arbol", 0, false); search_client_wait(sc2);
            int32_t m1 = search_client_match_count(sc2);
            search_client_start(sc2, e2, L"\x03B1\x03B2\x03B3", 0, false); search_client_wait(sc2);
            int32_t m2 = search_client_match_count(sc2);
            search_client_start(sc2, e2, L"\x043C", 0, false); search_client_wait(sc2);
            int32_t m3 = search_client_match_count(sc2);
            search_client_destroy(sc2);
            pdf_engine_close(e2);
            uni_ok = (m1 == 1 && m2 == 1 && m3 == 1);
        }
        ST_CHECK(uni_ok, "multilingual Unicode /ToUnicode search (Spanish + Greek + Cyrillic)");

        /* 7. storage notes.json round-trip */
        {
            StudyNote n_in[2];
            memset(n_in, 0, sizeof(n_in));
            n_in[0].page_index = 2; n_in[0].x0 = 10; n_in[0].y0 = 20; n_in[0].x1 = 120; n_in[0].y1 = 38; n_in[0].color_id = 1;
            wcscpy_s(n_in[0].text, 256, L"Cita clave: \"Jesús\"");
            n_in[1].page_index = 5; n_in[1].x0 = 15; n_in[1].y0 = 40; n_in[1].x1 = 90; n_in[1].y1 = 56; n_in[1].color_id = 0;
            storage_save_notes(p_valid, n_in, 2);
            StudyNote n_out[4];
            int32_t nc = storage_load_notes(p_valid, n_out, 4);
            storage_save_notes(p_valid, NULL, 0);
            int32_t nc_after = storage_load_notes(p_valid, n_out, 4);
            ST_CHECK(nc == 2 && n_out[0].page_index == 2 && n_out[0].color_id == 1 &&
                     wcscmp(n_out[0].text, L"Cita clave: \"Jesús\"") == 0 && nc_after == 0,
                     "storage notes.json round-trip");
        }

        /* 8. Native /Annots /AP /N appearance stream render (zero fallback) */
        bool ap_ok = false;
        wchar_t p_ap[MAX_PATH * 2];
        swprintf(p_ap, MAX_PATH * 2, L"%s\\ap.pdf", test_dir);
        if (create_annot_ap_pdf(p_ap) && pdf_engine_open_ex(e2, p_ap, NULL, &pc, &pw, &ph, &npw, err, 256)) {
            ViewportLayout svp; viewport_init(&svp, pc, pw, ph);
            int px0 = 0, py0 = 0, ppw = 0, pph = 0;
            pdf_engine_single_page_layout(&svp, 0, 260, 260, 1.0, 24.0, 0.0, 0.0, &px0, &py0, &ppw, &pph, NULL, NULL);
            BITMAPINFO bmi; memset(&bmi, 0, sizeof(bmi));
            bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
            bmi.bmiHeader.biWidth = 260; bmi.bmiHeader.biHeight = -260;
            bmi.bmiHeader.biPlanes = 1; bmi.bmiHeader.biBitCount = 32; bmi.bmiHeader.biCompression = BI_RGB;
            void *sbits = NULL; HDC ssdc = GetDC(NULL);
            HBITMAP sbmp = CreateDIBSection(ssdc, &bmi, DIB_RGB_COLORS, &sbits, NULL, 0);
            HDC smdc = CreateCompatibleDC(ssdc);
            if (sbmp && sbits && smdc) {
                SelectObject(smdc, sbmp);
                pdf_engine_paint_single_page(e2, smdc, 0, 260, 260, &svp, 0, 0, 0, 1.0, THEME_LIGHT, NULL, 0, -1, NULL);
                const uint8_t *px = (const uint8_t *)sbits;
                /* Rect [40 80 140 130] in 200x200 Y-up => Y-down [70..120], X [40..140] */
                const uint8_t *pin = px + ((py0 + 95) * 260 + (px0 + 90)) * 4;
                PdfEngineStats st_ap = {0}; pdf_engine_get_stats(e2, &st_ap);
                ap_ok = (st_ap.fallback_pages_rendered == 0 && !st_ap.fallback_active &&
                         pin[2] > 235 && pin[1] < 20 && pin[0] < 20);
            }
            if (smdc) DeleteDC(smdc); if (sbmp) DeleteObject(sbmp);
            ReleaseDC(NULL, ssdc); viewport_free(&svp);
            pdf_engine_close(e2);
        }
        ST_CHECK(ap_ok, "native /Annots /AP /N appearance stream render without fallback");

        /* 9. Antialiased polygon fill produces smooth intermediate edge coverage */
        bool aa_ok = false;
        wchar_t p_aa[MAX_PATH * 2];
        swprintf(p_aa, MAX_PATH * 2, L"%s\\aa.pdf", test_dir);
        if (create_aa_triangle_pdf(p_aa) && pdf_engine_open_ex(e2, p_aa, NULL, &pc, &pw, &ph, &npw, err, 256)) {
            ViewportLayout svp; viewport_init(&svp, pc, pw, ph);
            BITMAPINFO bmi; memset(&bmi, 0, sizeof(bmi));
            bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
            bmi.bmiHeader.biWidth = 260; bmi.bmiHeader.biHeight = -260;
            bmi.bmiHeader.biPlanes = 1; bmi.bmiHeader.biBitCount = 32; bmi.bmiHeader.biCompression = BI_RGB;
            void *sbits = NULL; HDC ssdc = GetDC(NULL);
            HBITMAP sbmp = CreateDIBSection(ssdc, &bmi, DIB_RGB_COLORS, &sbits, NULL, 0);
            HDC smdc = CreateCompatibleDC(ssdc);
            if (sbmp && sbits && smdc) {
                SelectObject(smdc, sbmp);
                pdf_engine_paint_single_page(e2, smdc, 0, 260, 260, &svp, 0, 0, 0, 1.0, THEME_LIGHT, NULL, 0, -1, NULL);
                const uint8_t *px = (const uint8_t *)sbits;
                int gray_edges = 0;
                for (int y = 30; y < 230; y++) {
                    for (int x = 30; x < 230; x++) {
                        const uint8_t *c = px + (y * 260 + x) * 4;
                        if (c[0] == c[1] && c[1] == c[2] && c[0] >= 10 && c[0] <= 245) gray_edges++;
                    }
                }
                PdfEngineStats st_aa = {0}; pdf_engine_get_stats(e2, &st_aa);
                aa_ok = (st_aa.fallback_pages_rendered == 0 && !st_aa.fallback_active && gray_edges > 10);
            }
            if (smdc) DeleteDC(smdc); if (sbmp) DeleteObject(sbmp);
            ReleaseDC(NULL, ssdc); viewport_free(&svp);
            pdf_engine_close(e2);
        }
        ST_CHECK(aa_ok, "antialiased polygon fill produces smooth edge coverage");

        /* 10. Non-rectangular triangular clip mask (W n) */
        bool clip_ok = false;
        wchar_t p_clip[MAX_PATH * 2];
        swprintf(p_clip, MAX_PATH * 2, L"%s\\clip.pdf", test_dir);
        if (create_tri_clip_pdf(p_clip) && pdf_engine_open_ex(e2, p_clip, NULL, &pc, &pw, &ph, &npw, err, 256)) {
            ViewportLayout svp; viewport_init(&svp, pc, pw, ph);
            int px0 = 0, py0 = 0, ppw = 0, pph = 0;
            pdf_engine_single_page_layout(&svp, 0, 260, 260, 1.0, 24.0, 0.0, 0.0, &px0, &py0, &ppw, &pph, NULL, NULL);
            BITMAPINFO bmi; memset(&bmi, 0, sizeof(bmi));
            bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER); bmi.bmiHeader.biWidth = 260; bmi.bmiHeader.biHeight = -260;
            bmi.bmiHeader.biPlanes = 1; bmi.bmiHeader.biBitCount = 32; bmi.bmiHeader.biCompression = BI_RGB;
            void *sbits = NULL; HDC ssdc = GetDC(NULL);
            HBITMAP sbmp = CreateDIBSection(ssdc, &bmi, DIB_RGB_COLORS, &sbits, NULL, 0);
            HDC smdc = CreateCompatibleDC(ssdc);
            if (sbmp && sbits && smdc) {
                SelectObject(smdc, sbmp);
                pdf_engine_paint_single_page(e2, smdc, 0, 260, 260, &svp, 0, 0, 0, 1.0, THEME_LIGHT, NULL, 0, -1, NULL);
                const uint8_t *px = (const uint8_t *)sbits;
                /* PDF Y-up triangle (20,20)-(180,20)-(100,180) => Y-down apex (100,20), base y=180 */
                const uint8_t *p_in  = px + ((py0 + 120) * 260 + (px0 + 100)) * 4;
                const uint8_t *p_out = px + ((py0 + 30)  * 260 + (px0 + 30))  * 4;
                PdfEngineStats st_c = {0}; pdf_engine_get_stats(e2, &st_c);
                clip_ok = (st_c.fallback_pages_rendered == 0 && !st_c.fallback_active &&
                           p_in[2] > 235 && p_in[0] < 20 && p_out[0] > 240 && p_out[2] > 240);
            }
            if (smdc) DeleteDC(smdc); if (sbmp) DeleteObject(sbmp);
            ReleaseDC(NULL, ssdc); viewport_free(&svp);
            pdf_engine_close(e2);
        }
        ST_CHECK(clip_ok, "non-rectangular triangular clip mask (W n) clips without fallback");

        /* 11. Dashed stroke operator (d) & butt line cap (J) */
        bool dash_ok = false;
        wchar_t p_dash[MAX_PATH * 2];
        swprintf(p_dash, MAX_PATH * 2, L"%s\\dash.pdf", test_dir);
        if (create_dash_stroke_pdf(p_dash) && pdf_engine_open_ex(e2, p_dash, NULL, &pc, &pw, &ph, &npw, err, 256)) {
            ViewportLayout svp; viewport_init(&svp, pc, pw, ph);
            int px0 = 0, py0 = 0, ppw = 0, pph = 0;
            pdf_engine_single_page_layout(&svp, 0, 260, 260, 1.0, 24.0, 0.0, 0.0, &px0, &py0, &ppw, &pph, NULL, NULL);
            BITMAPINFO bmi; memset(&bmi, 0, sizeof(bmi));
            bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER); bmi.bmiHeader.biWidth = 260; bmi.bmiHeader.biHeight = -260;
            bmi.bmiHeader.biPlanes = 1; bmi.bmiHeader.biBitCount = 32; bmi.bmiHeader.biCompression = BI_RGB;
            void *sbits = NULL; HDC ssdc = GetDC(NULL);
            HBITMAP sbmp = CreateDIBSection(ssdc, &bmi, DIB_RGB_COLORS, &sbits, NULL, 0);
            HDC smdc = CreateCompatibleDC(ssdc);
            if (sbmp && sbits && smdc) {
                SelectObject(smdc, sbmp);
                pdf_engine_paint_single_page(e2, smdc, 0, 260, 260, &svp, 0, 0, 0, 1.0, THEME_LIGHT, NULL, 0, -1, NULL);
                const uint8_t *px = (const uint8_t *)sbits;
                const uint8_t *p_on  = px + ((py0 + 100) * 260 + (px0 + 30)) * 4;
                const uint8_t *p_gap = px + ((py0 + 100) * 260 + (px0 + 50)) * 4;
                PdfEngineStats st_d = {0}; pdf_engine_get_stats(e2, &st_d);
                dash_ok = (st_d.fallback_pages_rendered == 0 && !st_d.fallback_active &&
                           p_on[0] < 40 && p_gap[0] > 235);
            }
            if (smdc) DeleteDC(smdc); if (sbmp) DeleteObject(sbmp);
            ReleaseDC(NULL, ssdc); viewport_free(&svp);
            pdf_engine_close(e2);
        }
        ST_CHECK(dash_ok, "dashed stroke operator (d) leaves gaps and renders without fallback");

        /* 12. Indexed color space image */
        bool idx_ok = false;
        wchar_t p_idx[MAX_PATH * 2];
        swprintf(p_idx, MAX_PATH * 2, L"%s\\indexed.pdf", test_dir);
        if (create_indexed_img_pdf(p_idx) && pdf_engine_open_ex(e2, p_idx, NULL, &pc, &pw, &ph, &npw, err, 256)) {
            ViewportLayout svp; viewport_init(&svp, pc, pw, ph);
            int px0 = 0, py0 = 0, ppw = 0, pph = 0;
            pdf_engine_single_page_layout(&svp, 0, 260, 260, 1.0, 24.0, 0.0, 0.0, &px0, &py0, &ppw, &pph, NULL, NULL);
            BITMAPINFO bmi; memset(&bmi, 0, sizeof(bmi));
            bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER); bmi.bmiHeader.biWidth = 260; bmi.bmiHeader.biHeight = -260;
            bmi.bmiHeader.biPlanes = 1; bmi.bmiHeader.biBitCount = 32; bmi.bmiHeader.biCompression = BI_RGB;
            void *sbits = NULL; HDC ssdc = GetDC(NULL);
            HBITMAP sbmp = CreateDIBSection(ssdc, &bmi, DIB_RGB_COLORS, &sbits, NULL, 0);
            HDC smdc = CreateCompatibleDC(ssdc);
            if (sbmp && sbits && smdc) {
                SelectObject(smdc, sbmp);
                pdf_engine_paint_single_page(e2, smdc, 0, 260, 260, &svp, 0, 0, 0, 1.0, THEME_LIGHT, NULL, 0, -1, NULL);
                const uint8_t *px = (const uint8_t *)sbits;
                const uint8_t *pl = px + ((py0 + 100) * 260 + (px0 + 50)) * 4;
                const uint8_t *pr = px + ((py0 + 100) * 260 + (px0 + 150)) * 4;
                PdfEngineStats st_i = {0}; pdf_engine_get_stats(e2, &st_i);
                idx_ok = (st_i.fallback_pages_rendered == 0 && !st_i.fallback_active &&
                          pl[2] > 235 && pl[0] < 20 && pr[0] > 235 && pr[2] < 20);
            }
            if (smdc) DeleteDC(smdc); if (sbmp) DeleteObject(sbmp);
            ReleaseDC(NULL, ssdc); viewport_free(&svp);
            pdf_engine_close(e2);
        }
        ST_CHECK(idx_ok, "Indexed color space image renders palette without fallback");

        /* 13. Inline image (BI ... ID ... EI) */
        bool inl_ok = false;
        wchar_t p_inl[MAX_PATH * 2];
        swprintf(p_inl, MAX_PATH * 2, L"%s\\inline.pdf", test_dir);
        if (create_inline_img_pdf(p_inl) && pdf_engine_open_ex(e2, p_inl, NULL, &pc, &pw, &ph, &npw, err, 256)) {
            ViewportLayout svp; viewport_init(&svp, pc, pw, ph);
            int px0 = 0, py0 = 0, ppw = 0, pph = 0;
            pdf_engine_single_page_layout(&svp, 0, 260, 260, 1.0, 24.0, 0.0, 0.0, &px0, &py0, &ppw, &pph, NULL, NULL);
            BITMAPINFO bmi; memset(&bmi, 0, sizeof(bmi));
            bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER); bmi.bmiHeader.biWidth = 260; bmi.bmiHeader.biHeight = -260;
            bmi.bmiHeader.biPlanes = 1; bmi.bmiHeader.biBitCount = 32; bmi.bmiHeader.biCompression = BI_RGB;
            void *sbits = NULL; HDC ssdc = GetDC(NULL);
            HBITMAP sbmp = CreateDIBSection(ssdc, &bmi, DIB_RGB_COLORS, &sbits, NULL, 0);
            HDC smdc = CreateCompatibleDC(ssdc);
            if (sbmp && sbits && smdc) {
                SelectObject(smdc, sbmp);
                pdf_engine_paint_single_page(e2, smdc, 0, 260, 260, &svp, 0, 0, 0, 1.0, THEME_LIGHT, NULL, 0, -1, NULL);
                const uint8_t *px = (const uint8_t *)sbits;
                const uint8_t *pl = px + ((py0 + 100) * 260 + (px0 + 50)) * 4;
                const uint8_t *pr = px + ((py0 + 100) * 260 + (px0 + 150)) * 4;
                PdfEngineStats st_n = {0}; pdf_engine_get_stats(e2, &st_n);
                inl_ok = (st_n.fallback_pages_rendered == 0 && !st_n.fallback_active &&
                          pl[1] > 235 && pl[2] < 20 && pr[0] > 235 && pr[1] < 20);
            }
            if (smdc) DeleteDC(smdc); if (sbmp) DeleteObject(sbmp);
            ReleaseDC(NULL, ssdc); viewport_free(&svp);
            pdf_engine_close(e2);
        }
        ST_CHECK(inl_ok, "inline image (BI/ID/EI) renders without fallback");

        /* 14. Form XObject resource inheritance merge */
        bool fm_ok = false;
        wchar_t p_fm[MAX_PATH * 2];
        swprintf(p_fm, MAX_PATH * 2, L"%s\\fmerge.pdf", test_dir);
        if (create_form_merge_pdf(p_fm) && pdf_engine_open_ex(e2, p_fm, NULL, &pc, &pw, &ph, &npw, err, 256)) {
            ViewportLayout svp; viewport_init(&svp, pc, pw, ph);
            int px0 = 0, py0 = 0, ppw = 0, pph = 0;
            pdf_engine_single_page_layout(&svp, 0, 260, 260, 1.0, 24.0, 0.0, 0.0, &px0, &py0, &ppw, &pph, NULL, NULL);
            BITMAPINFO bmi; memset(&bmi, 0, sizeof(bmi));
            bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER); bmi.bmiHeader.biWidth = 260; bmi.bmiHeader.biHeight = -260;
            bmi.bmiHeader.biPlanes = 1; bmi.bmiHeader.biBitCount = 32; bmi.bmiHeader.biCompression = BI_RGB;
            void *sbits = NULL; HDC ssdc = GetDC(NULL);
            HBITMAP sbmp = CreateDIBSection(ssdc, &bmi, DIB_RGB_COLORS, &sbits, NULL, 0);
            HDC smdc = CreateCompatibleDC(ssdc);
            if (sbmp && sbits && smdc) {
                SelectObject(smdc, sbmp);
                pdf_engine_paint_single_page(e2, smdc, 0, 260, 260, &svp, 0, 0, 0, 1.0, THEME_LIGHT, NULL, 0, -1, NULL);
                const uint8_t *px = (const uint8_t *)sbits;
                const uint8_t *pcen = px + ((py0 + 100) * 260 + (px0 + 100)) * 4;
                PdfEngineStats st_f = {0}; pdf_engine_get_stats(e2, &st_f);
                /* ca=0.5 green over white => (127, 255, 127) */
                fm_ok = (st_f.fallback_pages_rendered == 0 && !st_f.fallback_active &&
                         pcen[1] > 235 && pcen[2] > 100 && pcen[2] < 160);
            }
            if (smdc) DeleteDC(smdc); if (sbmp) DeleteObject(sbmp);
            ReleaseDC(NULL, ssdc); viewport_free(&svp);
            pdf_engine_close(e2);
        }
        ST_CHECK(fm_ok, "Form XObject merges /Resources without wiping parent entries");

        /* 15. Smart Dark Mode preserves color photo pixels (alpha==254 skipped) */
        bool dk_ok = false;
        wchar_t p_dk[MAX_PATH * 2];
        swprintf(p_dk, MAX_PATH * 2, L"%s\\darkphoto.pdf", test_dir);
        if (create_smart_dark_photo_pdf(p_dk) && pdf_engine_open_ex(e2, p_dk, NULL, &pc, &pw, &ph, &npw, err, 256)) {
            ViewportLayout svp; viewport_init(&svp, pc, pw, ph);
            int px0 = 0, py0 = 0, ppw = 0, pph = 0;
            pdf_engine_single_page_layout(&svp, 0, 260, 260, 1.0, 24.0, 0.0, 0.0, &px0, &py0, &ppw, &pph, NULL, NULL);
            BITMAPINFO bmi; memset(&bmi, 0, sizeof(bmi));
            bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER); bmi.bmiHeader.biWidth = 260; bmi.bmiHeader.biHeight = -260;
            bmi.bmiHeader.biPlanes = 1; bmi.bmiHeader.biBitCount = 32; bmi.bmiHeader.biCompression = BI_RGB;
            void *sbits = NULL; HDC ssdc = GetDC(NULL);
            HBITMAP sbmp = CreateDIBSection(ssdc, &bmi, DIB_RGB_COLORS, &sbits, NULL, 0);
            HDC smdc = CreateCompatibleDC(ssdc);
            if (sbmp && sbits && smdc) {
                SelectObject(smdc, sbmp);
                pdf_engine_paint_single_page(e2, smdc, 0, 260, 260, &svp, 0, 0, 0, 1.0, THEME_DARK, NULL, 0, -1, NULL);
                const uint8_t *px = (const uint8_t *)sbits;
                const uint8_t *p_photo = px + ((py0 + 100) * 260 + (px0 + 100)) * 4;
                const uint8_t *p_bg    = px + ((py0 + 5)   * 260 + (px0 + 5))   * 4;
                dk_ok = (p_photo[2] > 230 && p_photo[0] < 30 && p_photo[3] == 255 && p_bg[2] < 80);
            }
            if (smdc) DeleteDC(smdc); if (sbmp) DeleteObject(sbmp);
            ReleaseDC(NULL, ssdc); viewport_free(&svp);
            pdf_engine_close(e2);
        }
        ST_CHECK(dk_ok, "Smart Dark Mode preserves 64x64 color photos while darkening page");

        /* 16. /PageLabels number tree formatting (roman, prefix+decimal, alpha) */
        bool pl_ok = false;
        wchar_t p_pl[MAX_PATH * 2];
        swprintf(p_pl, MAX_PATH * 2, L"%s\\pagelabels.pdf", test_dir);
        if (create_page_labels_pdf(p_pl) && pdf_engine_open_ex(e2, p_pl, NULL, &pc, &pw, &ph, &npw, err, 256)) {
            wchar_t l0[32] = {0}, l1[32] = {0}, l2[32] = {0}, l3[32] = {0}, l4[32] = {0};
            bool ok0 = pdf_engine_format_page_label(e2, 0, l0, 32);
            bool ok1 = pdf_engine_format_page_label(e2, 1, l1, 32);
            bool ok2 = pdf_engine_format_page_label(e2, 2, l2, 32);
            bool ok3 = pdf_engine_format_page_label(e2, 3, l3, 32);
            bool ok4 = pdf_engine_format_page_label(e2, 4, l4, 32);
            pl_ok = ok0 && ok1 && ok2 && ok3 && ok4 &&
                    wcscmp(l0, L"i") == 0 && wcscmp(l1, L"ii") == 0 &&
                    wcscmp(l2, L"A-3") == 0 && wcscmp(l3, L"A-4") == 0 &&
                    wcscmp(l4, L"A") == 0 &&
                    pdf_engine_find_page_by_label(e2, L"ii") == 1 &&
                    pdf_engine_find_page_by_label(e2, L"A-4") == 3 &&
                    pdf_engine_find_page_by_label(e2, L"nonexistent") == -1;
            pdf_engine_close(e2);
        }
        ST_CHECK(pl_ok, "/PageLabels formats and reverse-looks up roman, prefixed decimal, and alpha");

        /* 17. Whole-word search rejects partial prefix 'jes' inside 'jesus' */
        bool ww_ok = false;
        if (pdf_engine_open_ex(e2, p_valid, NULL, &pc, &pw, &ph, &npw, err, 256)) {
            SearchClient *scw = search_client_create(NULL);
            search_client_start_ex(scw, e2, L"jes", 0, false, true);
            search_client_wait(scw);
            int32_t m_part = search_client_match_count(scw);
            search_client_start_ex(scw, e2, L"jesus", 0, false, true);
            search_client_wait(scw);
            int32_t m_full = search_client_match_count(scw);
            search_client_destroy(scw);
            pdf_engine_close(e2);
            ww_ok = (m_part == 0 && m_full == 2);
        }
        ST_CHECK(ww_ok, "whole-word search rejects partial 'jes' and matches 'jesus'");

        /* 18. Hito 2: /ImageMask true (1-bit stencil), /ImageMask false, 4-bit Flate, Form /BBox clip, Square cap J=2, SC */
        {
            /* 18a. /ImageMask true 2x1 stencil: bit 0=0 (paint green), bit 1=1 (leave white) */
            wchar_t p_sm[MAX_PATH * 2]; swprintf(p_sm, MAX_PATH * 2, L"%s\\stencil.pdf", test_dir);
            char buf[4096]; size_t pos = 0, offs[5];
            pos += (size_t)snprintf(buf + pos, sizeof(buf) - pos, "%%PDF-1.4\n");
            offs[0] = pos; pos += (size_t)snprintf(buf + pos, sizeof(buf) - pos, "1 0 obj\n<< /Type /Catalog /Pages 2 0 R >>\nendobj\n");
            offs[1] = pos; pos += (size_t)snprintf(buf + pos, sizeof(buf) - pos, "2 0 obj\n<< /Type /Pages /Count 1 /Kids [ 3 0 R ] >>\nendobj\n");
            offs[2] = pos; pos += (size_t)snprintf(buf + pos, sizeof(buf) - pos, "3 0 obj\n<< /Type /Page /Parent 2 0 R /MediaBox [0 0 200 200] /Resources << /XObject << /Im1 5 0 R >> >> /Contents 4 0 R >>\nendobj\n");
            const char *scs = "q 0 1 0 rg 200 0 0 200 0 0 cm /Im1 Do Q";
            offs[3] = pos; pos += (size_t)snprintf(buf + pos, sizeof(buf) - pos, "4 0 obj\n<< /Length %zu >>\nstream\n%s\nendstream\nendobj\n", strlen(scs), scs);
            offs[4] = pos; pos += (size_t)snprintf(buf + pos, sizeof(buf) - pos, "5 0 obj\n<< /Type /XObject /Subtype /Image /Width 2 /Height 1 /ImageMask true /BitsPerComponent 1 /Length 1 >>\nstream\n");
            buf[pos++] = 0x40; /* 01000000b => px0=0 (paint green), px1=1 (skip -> white) */
            pos += (size_t)snprintf(buf + pos, sizeof(buf) - pos, "\nendstream\nendobj\n");
            size_t xp = pos;
            pos += (size_t)snprintf(buf + pos, sizeof(buf) - pos, "xref\n0 6\n0000000000 65535 f \n");
            for (int i = 0; i < 5; i++) pos += (size_t)snprintf(buf + pos, sizeof(buf) - pos, "%010zu 00000 n \n", offs[i]);
            pos += (size_t)snprintf(buf + pos, sizeof(buf) - pos, "trailer\n<< /Size 6 /Root 1 0 R >>\nstartxref\n%zu\n%%%%EOF\n", xp);
            bool im_ok = false;
            if (write_bytes_file(p_sm, buf, pos) && pdf_engine_open_ex(e2, p_sm, NULL, &pc, &pw, &ph, &npw, err, 256)) {
                ViewportLayout svp; viewport_init(&svp, pc, pw, ph);
                int px0 = 0, py0 = 0, ppw = 0, pph = 0;
                pdf_engine_single_page_layout(&svp, 0, 260, 260, 1.0, 24.0, 0, 0, &px0, &py0, &ppw, &pph, NULL, NULL);
                BITMAPINFO bmi; memset(&bmi, 0, sizeof(bmi));
                bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER); bmi.bmiHeader.biWidth = 260; bmi.bmiHeader.biHeight = -260;
                bmi.bmiHeader.biPlanes = 1; bmi.bmiHeader.biBitCount = 32; bmi.bmiHeader.biCompression = BI_RGB;
                void *sbits = NULL; HDC ssdc = GetDC(NULL);
                HBITMAP sbmp = CreateDIBSection(ssdc, &bmi, DIB_RGB_COLORS, &sbits, NULL, 0);
                HDC smdc = CreateCompatibleDC(ssdc);
                if (sbmp && sbits && smdc) {
                    SelectObject(smdc, sbmp);
                    pdf_engine_paint_single_page(e2, smdc, 0, 260, 260, &svp, 0, 0, 0, 1.0, THEME_LIGHT, NULL, 0, -1, NULL);
                    const uint8_t *px = (const uint8_t *)sbits;
                    const uint8_t *pl = px + ((py0 + 100) * 260 + (px0 + 50)) * 4;
                    const uint8_t *pr = px + ((py0 + 100) * 260 + (px0 + 150)) * 4;
                    PdfEngineStats st_im = {0}; pdf_engine_get_stats(e2, &st_im);
                    im_ok = (st_im.fallback_pages_rendered == 0 && pl[1] > 235 && pl[2] < 20 && pr[2] > 240 && pr[1] > 240);
                }
                if (smdc) DeleteDC(smdc); if (sbmp) DeleteObject(sbmp);
                ReleaseDC(NULL, ssdc); viewport_free(&svp); pdf_engine_close(e2);
            }
            ST_CHECK(im_ok, "native 1-bit /ImageMask true stencil renders without fallback");

            /* 18b. 4-bit grayscale image + /ImageMask false */
            wchar_t p_4b[MAX_PATH * 2]; swprintf(p_4b, MAX_PATH * 2, L"%s\\gray4.pdf", test_dir);
            pos = 0;
            pos += (size_t)snprintf(buf + pos, sizeof(buf) - pos, "%%PDF-1.4\n");
            offs[0] = pos; pos += (size_t)snprintf(buf + pos, sizeof(buf) - pos, "1 0 obj\n<< /Type /Catalog /Pages 2 0 R >>\nendobj\n");
            offs[1] = pos; pos += (size_t)snprintf(buf + pos, sizeof(buf) - pos, "2 0 obj\n<< /Type /Pages /Count 1 /Kids [ 3 0 R ] >>\nendobj\n");
            offs[2] = pos; pos += (size_t)snprintf(buf + pos, sizeof(buf) - pos, "3 0 obj\n<< /Type /Page /Parent 2 0 R /MediaBox [0 0 200 200] /Resources << /XObject << /Im1 5 0 R >> >> /Contents 4 0 R >>\nendobj\n");
            const char *g4cs = "q 200 0 0 200 0 0 cm /Im1 Do Q";
            offs[3] = pos; pos += (size_t)snprintf(buf + pos, sizeof(buf) - pos, "4 0 obj\n<< /Length %zu >>\nstream\n%s\nendstream\nendobj\n", strlen(g4cs), g4cs);
            offs[4] = pos; pos += (size_t)snprintf(buf + pos, sizeof(buf) - pos, "5 0 obj\n<< /Type /XObject /Subtype /Image /Width 2 /Height 1 /ImageMask false /ColorSpace /DeviceGray /BitsPerComponent 4 /Length 1 >>\nstream\n");
            buf[pos++] = 0x0F; /* px0=0 (black), px1=15 (white) */
            pos += (size_t)snprintf(buf + pos, sizeof(buf) - pos, "\nendstream\nendobj\n");
            xp = pos;
            pos += (size_t)snprintf(buf + pos, sizeof(buf) - pos, "xref\n0 6\n0000000000 65535 f \n");
            for (int i = 0; i < 5; i++) pos += (size_t)snprintf(buf + pos, sizeof(buf) - pos, "%010zu 00000 n \n", offs[i]);
            pos += (size_t)snprintf(buf + pos, sizeof(buf) - pos, "trailer\n<< /Size 6 /Root 1 0 R >>\nstartxref\n%zu\n%%%%EOF\n", xp);
            bool g4_ok = false;
            if (write_bytes_file(p_4b, buf, pos) && pdf_engine_open_ex(e2, p_4b, NULL, &pc, &pw, &ph, &npw, err, 256)) {
                ViewportLayout svp; viewport_init(&svp, pc, pw, ph);
                int px0 = 0, py0 = 0, ppw = 0, pph = 0;
                pdf_engine_single_page_layout(&svp, 0, 260, 260, 1.0, 24.0, 0, 0, &px0, &py0, &ppw, &pph, NULL, NULL);
                BITMAPINFO bmi; memset(&bmi, 0, sizeof(bmi));
                bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER); bmi.bmiHeader.biWidth = 260; bmi.bmiHeader.biHeight = -260;
                bmi.bmiHeader.biPlanes = 1; bmi.bmiHeader.biBitCount = 32; bmi.bmiHeader.biCompression = BI_RGB;
                void *sbits = NULL; HDC ssdc = GetDC(NULL);
                HBITMAP sbmp = CreateDIBSection(ssdc, &bmi, DIB_RGB_COLORS, &sbits, NULL, 0);
                HDC smdc = CreateCompatibleDC(ssdc);
                if (sbmp && sbits && smdc) {
                    SelectObject(smdc, sbmp);
                    pdf_engine_paint_single_page(e2, smdc, 0, 260, 260, &svp, 0, 0, 0, 1.0, THEME_LIGHT, NULL, 0, -1, NULL);
                    const uint8_t *px = (const uint8_t *)sbits;
                    const uint8_t *pl = px + ((py0 + 100) * 260 + (px0 + 50)) * 4;
                    const uint8_t *pr = px + ((py0 + 100) * 260 + (px0 + 150)) * 4;
                    PdfEngineStats st_g4 = {0}; pdf_engine_get_stats(e2, &st_g4);
                    g4_ok = (st_g4.fallback_pages_rendered == 0 && pl[0] < 15 && pr[0] > 240);
                }
                if (smdc) DeleteDC(smdc); if (sbmp) DeleteObject(sbmp);
                ReleaseDC(NULL, ssdc); viewport_free(&svp); pdf_engine_close(e2);
            }
            ST_CHECK(g4_ok, "4-bit DeviceGray image + /ImageMask false render without fallback");

            /* 18c. Form /BBox clip + square cap (J=2) + miter join (j=0) */
            wchar_t p_fb[MAX_PATH * 2]; swprintf(p_fb, MAX_PATH * 2, L"%s\\formbbox.pdf", test_dir);
            const char *fcs = "1 0 0 rg 0 0 200 200 re f";
            char fobj[256];
            snprintf(fobj, sizeof(fobj), "<< /Type /XObject /Subtype /Form /BBox [0 0 100 100] /Length %zu >>\nstream\n%s\nendstream", strlen(fcs), fcs);
            const char *pcs = "/Fm1 Do q 12 w 2 J 0 j 0 0 1 RG 130 100 m 170 100 l 170 140 l S Q";
            char cobj[160]; snprintf(cobj, sizeof(cobj), "<< /Length %zu >>\nstream\n%s\nendstream", strlen(pcs), pcs);
            const char *fobjs[5] = {
                "<< /Type /Catalog /Pages 2 0 R >>",
                "<< /Type /Pages /Count 1 /Kids [ 3 0 R ] >>",
                "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 200 200] /Resources << /XObject << /Fm1 5 0 R >> >> /Contents 4 0 R >>",
                cobj, fobj
            };
            bool fb_ok = false;
            if (write_objs_pdf(p_fb, fobjs, 5) && pdf_engine_open_ex(e2, p_fb, NULL, &pc, &pw, &ph, &npw, err, 256)) {
                ViewportLayout svp; viewport_init(&svp, pc, pw, ph);
                int px0 = 0, py0 = 0, ppw = 0, pph = 0;
                pdf_engine_single_page_layout(&svp, 0, 260, 260, 1.0, 24.0, 0, 0, &px0, &py0, &ppw, &pph, NULL, NULL);
                BITMAPINFO bmi; memset(&bmi, 0, sizeof(bmi));
                bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER); bmi.bmiHeader.biWidth = 260; bmi.bmiHeader.biHeight = -260;
                bmi.bmiHeader.biPlanes = 1; bmi.bmiHeader.biBitCount = 32; bmi.bmiHeader.biCompression = BI_RGB;
                void *sbits = NULL; HDC ssdc = GetDC(NULL);
                HBITMAP sbmp = CreateDIBSection(ssdc, &bmi, DIB_RGB_COLORS, &sbits, NULL, 0);
                HDC smdc = CreateCompatibleDC(ssdc);
                if (sbmp && sbits && smdc) {
                    SelectObject(smdc, sbmp);
                    pdf_engine_paint_single_page(e2, smdc, 0, 260, 260, &svp, 0, 0, 0, 1.0, THEME_LIGHT, NULL, 0, -1, NULL);
                    const uint8_t *px = (const uint8_t *)sbits;
                    const uint8_t *p_in  = px + ((py0 + 150) * 260 + (px0 + 50)) * 4;
                    const uint8_t *p_out = px + ((py0 + 50)  * 260 + (px0 + 50)) * 4;
                    const uint8_t *p_cap = px + ((py0 + 100) * 260 + (px0 + 126)) * 4;
                    PdfEngineStats st_fb = {0}; pdf_engine_get_stats(e2, &st_fb);
                    fb_ok = (st_fb.fallback_pages_rendered == 0 && p_in[2] > 235 && p_out[2] > 240 && p_out[1] > 240 && p_cap[0] > 200);
                }
                if (smdc) DeleteDC(smdc); if (sbmp) DeleteObject(sbmp);
                ReleaseDC(NULL, ssdc); viewport_free(&svp); pdf_engine_close(e2);
            }
            ST_CHECK(fb_ok, "Form XObject clips to /BBox & stroke square cap (J=2) / miter join (j=0)");

            /* 18d. LZWDecode stream: clear(256)=100000000, 'A'(65)=001000001, 'B'(66)=001000010, EOD(257)=100000001 */
            /* Packed 9-bit MSB-first: 10000000 0_0010000 01_001000 010_10000 0001_0000 = 80 10 48 50 10 */
            wchar_t p_lzw[MAX_PATH * 2]; swprintf(p_lzw, MAX_PATH * 2, L"%s\\lzw.pdf", test_dir);
            const unsigned char lzw_bytes[5] = { 0x80, 0x10, 0x48, 0x50, 0x10 };
            pos = 0;
            pos += (size_t)snprintf(buf + pos, sizeof(buf) - pos, "%%PDF-1.4\n");
            offs[0] = pos; pos += (size_t)snprintf(buf + pos, sizeof(buf) - pos, "1 0 obj\n<< /Type /Catalog /Pages 2 0 R >>\nendobj\n");
            offs[1] = pos; pos += (size_t)snprintf(buf + pos, sizeof(buf) - pos, "2 0 obj\n<< /Type /Pages /Count 1 /Kids [ 3 0 R ] >>\nendobj\n");
            offs[2] = pos; pos += (size_t)snprintf(buf + pos, sizeof(buf) - pos, "3 0 obj\n<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] /Contents 4 0 R >>\nendobj\n");
            offs[3] = pos; pos += (size_t)snprintf(buf + pos, sizeof(buf) - pos, "4 0 obj\n<< /Filter /LZWDecode /Length 5 >>\nstream\n");
            memcpy(buf + pos, lzw_bytes, 5); pos += 5;
            pos += (size_t)snprintf(buf + pos, sizeof(buf) - pos, "\nendstream\nendobj\n");
            xp = pos;
            pos += (size_t)snprintf(buf + pos, sizeof(buf) - pos, "xref\n0 5\n0000000000 65535 f \n");
            for (int i = 0; i < 4; i++) pos += (size_t)snprintf(buf + pos, sizeof(buf) - pos, "%010zu 00000 n \n", offs[i]);
            pos += (size_t)snprintf(buf + pos, sizeof(buf) - pos, "trailer\n<< /Size 5 /Root 1 0 R >>\nstartxref\n%zu\n%%%%EOF\n", xp);
            bool lzw_ok = false;
            if (write_bytes_file(p_lzw, buf, pos)) {
                bool enc = false;
                NiroCoreDoc *ld = niro_core_open(p_lzw, &enc);
                if (ld) {
                    NiroBuf lb = {0}, lt = {0}; bool unsup = false;
                    lzw_ok = niro_core_get_page_contents(ld, 0, &lb, &lt, &unsup) && !unsup &&
                             lb.len >= 2 && lb.data[0] == 'A' && lb.data[1] == 'B';
                    niro_buf_free(&lb); niro_buf_free(&lt); niro_core_close(ld);
                }
            }
            ST_CHECK(lzw_ok, "native LZWDecode stream decompresses cleanly");

            /* 18e. CCITTFaxDecode Group 4 (K=-1): 8x1 row black (H 001 + white0 00110101 + black8 000101 -> 0x26A8?) */
            /* 001 (H) + 00110101 (white run 0) + 000101 (black run 8) = 00100110 10100010 10000000 = 26 A2 80 */
            wchar_t p_cc[MAX_PATH * 2]; swprintf(p_cc, MAX_PATH * 2, L"%s\\ccitt.pdf", test_dir);
            const unsigned char cc_bytes[3] = { 0x26, 0xA2, 0x80 };
            pos = 0;
            pos += (size_t)snprintf(buf + pos, sizeof(buf) - pos, "%%PDF-1.4\n");
            offs[0] = pos; pos += (size_t)snprintf(buf + pos, sizeof(buf) - pos, "1 0 obj\n<< /Type /Catalog /Pages 2 0 R >>\nendobj\n");
            offs[1] = pos; pos += (size_t)snprintf(buf + pos, sizeof(buf) - pos, "2 0 obj\n<< /Type /Pages /Count 1 /Kids [ 3 0 R ] >>\nendobj\n");
            offs[2] = pos; pos += (size_t)snprintf(buf + pos, sizeof(buf) - pos, "3 0 obj\n<< /Type /Page /Parent 2 0 R /MediaBox [0 0 200 200] /Resources << /XObject << /Im1 5 0 R >> >> /Contents 4 0 R >>\nendobj\n");
            const char *cccs = "q 200 0 0 200 0 0 cm /Im1 Do Q";
            offs[3] = pos; pos += (size_t)snprintf(buf + pos, sizeof(buf) - pos, "4 0 obj\n<< /Length %zu >>\nstream\n%s\nendstream\nendobj\n", strlen(cccs), cccs);
            offs[4] = pos; pos += (size_t)snprintf(buf + pos, sizeof(buf) - pos, "5 0 obj\n<< /Type /XObject /Subtype /Image /Width 8 /Height 1 /ColorSpace /DeviceGray /BitsPerComponent 1 /Filter /CCITTFaxDecode /DecodeParms << /K -1 /Columns 8 /Rows 1 >> /Length 3 >>\nstream\n");
            memcpy(buf + pos, cc_bytes, 3); pos += 3;
            pos += (size_t)snprintf(buf + pos, sizeof(buf) - pos, "\nendstream\nendobj\n");
            xp = pos;
            pos += (size_t)snprintf(buf + pos, sizeof(buf) - pos, "xref\n0 6\n0000000000 65535 f \n");
            for (int i = 0; i < 5; i++) pos += (size_t)snprintf(buf + pos, sizeof(buf) - pos, "%010zu 00000 n \n", offs[i]);
            pos += (size_t)snprintf(buf + pos, sizeof(buf) - pos, "trailer\n<< /Size 6 /Root 1 0 R >>\nstartxref\n%zu\n%%%%EOF\n", xp);
            bool cc_ok = false;
            if (write_bytes_file(p_cc, buf, pos) && pdf_engine_open_ex(e2, p_cc, NULL, &pc, &pw, &ph, &npw, err, 256)) {
                ViewportLayout svp; viewport_init(&svp, pc, pw, ph);
                int px0 = 0, py0 = 0, ppw = 0, pph = 0;
                pdf_engine_single_page_layout(&svp, 0, 260, 260, 1.0, 24.0, 0, 0, &px0, &py0, &ppw, &pph, NULL, NULL);
                BITMAPINFO bmi; memset(&bmi, 0, sizeof(bmi));
                bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER); bmi.bmiHeader.biWidth = 260; bmi.bmiHeader.biHeight = -260;
                bmi.bmiHeader.biPlanes = 1; bmi.bmiHeader.biBitCount = 32; bmi.bmiHeader.biCompression = BI_RGB;
                void *sbits = NULL; HDC ssdc = GetDC(NULL);
                HBITMAP sbmp = CreateDIBSection(ssdc, &bmi, DIB_RGB_COLORS, &sbits, NULL, 0);
                HDC smdc = CreateCompatibleDC(ssdc);
                if (sbmp && sbits && smdc) {
                    SelectObject(smdc, sbmp);
                    pdf_engine_paint_single_page(e2, smdc, 0, 260, 260, &svp, 0, 0, 0, 1.0, THEME_LIGHT, NULL, 0, -1, NULL);
                    const uint8_t *px = (const uint8_t *)sbits;
                    const uint8_t *pcen = px + ((py0 + 100) * 260 + (px0 + 100)) * 4;
                    PdfEngineStats st_cc = {0}; pdf_engine_get_stats(e2, &st_cc);
                    cc_ok = (st_cc.fallback_pages_rendered == 0 && pcen[0] < 15 && pcen[2] < 15);
                }
                if (smdc) DeleteDC(smdc); if (sbmp) DeleteObject(sbmp);
                ReleaseDC(NULL, ssdc); viewport_free(&svp); pdf_engine_close(e2);
            }
            ST_CHECK(cc_ok, "native CCITTFaxDecode Group 4 (K=-1) image renders without fallback");
        }

        pdf_engine_destroy(e2);
    }

    /* External URI allowlist & release URL safety checks */
    ST_CHECK(niro_is_safe_external_uri(L"https://example.com/doc") &&
             niro_is_safe_external_uri(L"HTTP://example.com") &&
             niro_is_safe_external_uri(L"mailto:user@example.com") &&
             !niro_is_safe_external_uri(L"file:///C:/Windows/System32/calc.exe") &&
             !niro_is_safe_external_uri(L"\\\\attacker\\share\\payload.exe") &&
             !niro_is_safe_external_uri(L"ms-msdt:/id") &&
             !niro_is_safe_external_uri(L"javascript:alert(1)") &&
             !niro_is_safe_external_uri(L"https://example.com/\r\nbad"),
             "external URI allowlist blocks unsafe schemes & control chars");

    ST_CHECK(niro_is_safe_release_url(L"https://github.com/Elnigro1553/niropdf/releases") &&
             niro_is_safe_release_url(L"https://github.com/Elnigro1553/niropdf/releases/tag/v2.1.0") &&
             !niro_is_safe_release_url(L"https://github.com/Elnigro1553/niropdf/releases.evil.com/x") &&
             !niro_is_safe_release_url(L"https://github.com/Elnigro1553/niropdf/releases_fake") &&
             !niro_is_safe_release_url(L"https://evil.example.com/releases") &&
             !niro_is_safe_release_url(L"file:///C:/evil.exe"),
             "release URL validation restricts to repo releases with separator boundary");

    /* Auto-updater host allowlist, assets[] JSON parser & native BCrypt SHA-256 verification */
    {
        char sha_hex[65] = {0};
        const char *sample = "abc";
        bool sha_ok = updater_compute_sha256_hex((const uint8_t *)sample, 3, sha_hex) &&
                      strcmp(sha_hex, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad") == 0;
        const char *sums = "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad  NiroPdf-Native-win-x64.zip\r\n";
        bool ver_ok = sha_ok &&
                      updater_verify_sha256_in_sums(sums, "NiroPdf-Native-win-x64.zip", sha_hex) &&
                      !updater_verify_sha256_in_sums(sums, "NiroPdf-Native-win-x64.zip",
                          "0000000000000000000000000000000000000000000000000000000000000000");
        bool host_ok = updater_is_allowed_download_host(L"github.com") &&
                       updater_is_allowed_download_host(L"objects.githubusercontent.com") &&
                       updater_is_allowed_download_host(L"release-assets.githubusercontent.com") &&
                       !updater_is_allowed_download_host(L"evil.example.com") &&
                       !updater_is_allowed_download_host(L"github.com.evil.com");
        const char *rj = "{\"tag_name\":\"v4.0.1\",\"assets\":["
            "{\"name\":\"NiroPdf-Native-win-x64.zip\",\"browser_download_url\":\"https://github.com/a/p.zip\"},"
            "{\"name\":\"NiroPdf-Native-Setup-4.0.1.zip\",\"browser_download_url\":\"https://github.com/a/s.zip\"},"
            "{\"name\":\"SHA256SUMS.txt\",\"browser_download_url\":\"https://github.com/a/SHA256SUMS.txt\"}]}";
        char an[128], au[512], su[512];
        bool parse_ok = updater_parse_release_assets_json(rj, true, an, sizeof(an), au, sizeof(au), su, sizeof(su)) &&
                        strcmp(an, "NiroPdf-Native-Setup-4.0.1.zip") == 0 &&
                        strcmp(su, "https://github.com/a/SHA256SUMS.txt") == 0 &&
                        updater_parse_release_assets_json(rj, false, an, sizeof(an), au, sizeof(au), su, sizeof(su)) &&
                        strcmp(an, "NiroPdf-Native-win-x64.zip") == 0;
        ST_CHECK(ver_ok && host_ok && parse_ok, "auto-updater BCrypt SHA-256, host allowlist & assets[] JSON parsing");
    }

    /* SmartDarkMode & AutoCheckUpdates settings.json round-trip */
    {
        AppSettings sd_in = { THEME_DARK, VIEW_SINGLE_PAGE, LANG_ES, false, false, false };
        storage_save_settings(&sd_in);
        AppSettings sd_out; storage_load_settings(&sd_out);
        ST_CHECK(!sd_out.smart_dark_mode && !sd_out.auto_check_updates, "storage settings.json round-trip (SmartDarkMode=false, AutoCheckUpdates=false)");
        sd_in.smart_dark_mode = true;
        sd_in.auto_check_updates = true;
        storage_save_settings(&sd_in);
    }

    /* Quote/brace-aware JSON storage round-trip with {} and [] inside paths & names */
    HistoryEntry h_br; memset(&h_br, 0, sizeof(h_br));
    wcscpy_s(h_br.file_path, MAX_PATH * 2, L"C:\\Libros\\Tesis{2026}[Final]\\\"Zoom\":99.pdf");
    h_br.last_page_index = 7; h_br.page_count = 50; h_br.zoom_mode = ZOOM_MANUAL; h_br.zoom = 1.75;
    storage_upsert_history(&h_br);
    HistoryEntry h_br_out;
    bool h_br_ok = storage_get_history_entry(h_br.file_path, &h_br_out);
    ST_CHECK(h_br_ok && h_br_out.last_page_index == 7 && h_br_out.page_count == 50 &&
             h_br_out.zoom_mode == ZOOM_MANUAL && h_br_out.zoom > 1.70 && h_br_out.zoom < 1.80,
             "JSON parser handles braces {}, brackets [] and key names inside strings");

    /* Stray '{' inside a string outside objects must not desynchronize outer scanner */
    const char *stray_brace = "[\"not-an-obj {\\\"FilePath\\\":\\\"fake\\\"}\",{\"FilePath\":\"C:\\\\ok.pdf\",\"LastPageIndex\":3,\"PageCount\":10}]";
    write_bytes_file(bad_hist, stray_brace, strlen(stray_brace));
    hn = storage_load_history(list, NIRO_MAX_HISTORY);
    ST_CHECK(hn == 1 && wcscmp(list[0].file_path, L"C:\\ok.pdf") == 0 && list[0].last_page_index == 3,
             "JSON outer scanner skips stray braces inside strings");

    /* Restore LOCALAPPDATA and remove temp dir */
    fails += bt_run_fuzz_corpus(h_out, test_dir);

    SetEnvironmentVariableW(L"LOCALAPPDATA", old_local[0] ? old_local : NULL);
    delete_dir_contents(test_dir);
    RemoveDirectoryW(test_dir);

    bt_log(h_out, fails == 0 ? "=== SELFTEST PASSED (0 failures) ===\n" : "=== SELFTEST FAILED (%d failures) ===\n", fails);
#undef ST_CHECK
    return fails == 0 ? 0 : 1;
}

