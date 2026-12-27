#ifndef NIRO_PRINT_PDF_H
#define NIRO_PRINT_PDF_H

#include "common.h"
#include "pdf_engine.h"

bool print_pdf_document(
    HWND owner,
    PdfEngineState *eng,
    const wchar_t *doc_title,
    int32_t current_page,
    int32_t rotation_steps);

#endif /* NIRO_PRINT_PDF_H */
