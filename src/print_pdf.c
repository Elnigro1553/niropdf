#include "print_pdf.h"
#include <commdlg.h>

bool print_pdf_document(
    HWND owner,
    PdfEngineState *eng,
    const wchar_t *doc_title,
    int32_t current_page,
    int32_t rotation_steps)
{
    if (!eng || !pdf_engine_is_open(eng)) return false;
    int32_t pc = pdf_engine_page_count(eng);
    if (pc <= 0) return false;

    int32_t cur = current_page + 1;
    if (cur < 1) cur = 1;
    if (cur > pc) cur = pc;

    PRINTDLGW pd;
    memset(&pd, 0, sizeof(pd));
    pd.lStructSize = sizeof(pd);
    pd.hwndOwner = owner;
    pd.Flags = PD_RETURNDC | PD_NOSELECTION | PD_USEDEVMODECOPIESANDCOLLATE;
    pd.nMinPage = 1;
    pd.nMaxPage = (WORD)(pc > 65535 ? 65535 : pc);
    pd.nFromPage = (WORD)(cur > 65535 ? 65535 : cur);
    pd.nToPage = pd.nFromPage;
    pd.nCopies = 1;

    if (!PrintDlgW(&pd) || !pd.hDC) {
        if (pd.hDevMode) GlobalFree(pd.hDevMode);
        if (pd.hDevNames) GlobalFree(pd.hDevNames);
        return false;
    }

    int32_t from_idx = 0;
    int32_t to_idx = pc - 1;
    if (pd.Flags & PD_PAGENUMS) {
        from_idx = (int32_t)pd.nFromPage - 1;
        to_idx = (int32_t)pd.nToPage - 1;
        if (from_idx < 0) from_idx = 0;
        if (to_idx >= pc) to_idx = pc - 1;
        if (to_idx < from_idx) to_idx = from_idx;
    }

    DOCINFOW di;
    memset(&di, 0, sizeof(di));
    di.cbSize = sizeof(di);
    di.lpszDocName = (doc_title && doc_title[0]) ? doc_title : L"NiroPDF Document";

    bool ok = false;
    if (StartDocW(pd.hDC, &di) > 0) {
        ok = true;
        for (int32_t p = from_idx; p <= to_idx; p++) {
            if (StartPage(pd.hDC) <= 0) { ok = false; break; }
            if (!pdf_engine_render_page_for_print(eng, pd.hDC, p, rotation_steps)) {
                ok = false;
            }
            if (EndPage(pd.hDC) <= 0) { ok = false; break; }
        }
        EndDoc(pd.hDC);
    }

    DeleteDC(pd.hDC);
    if (pd.hDevMode) GlobalFree(pd.hDevMode);
    if (pd.hDevNames) GlobalFree(pd.hDevNames);
    pdf_engine_trim_memory(eng);
    return ok;
}
