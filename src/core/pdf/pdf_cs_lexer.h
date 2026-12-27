#ifndef NIRO_PDF_CS_LEXER_H
#define NIRO_PDF_CS_LEXER_H

#include "niro_core.h"
#include <ctype.h>

/* Shared zero-copy PDF content-stream operand/operator token types & reader
 * used by both NiroSearch (text extraction) and NiroRender (painting). */
typedef struct PdfCsArg {
    uint8_t kind; /* 0=num, 1=name, 2=str, 3=hex, 4=array */
    double num;
    NiroSpan span;
} PdfCsArg;

/* Reads the next operand (pushing onto args[argc]) or returns an operator token.
 * Returns true if an operator token was produced in (*out_op, *out_op_len),
 * or false if end-of-stream was reached. */
static inline bool pdf_cs_next_op(
    NiroSpan *io_s,
    PdfCsArg *args,
    int max_args,
    int *io_argc,
    const uint8_t **out_op,
    size_t *out_op_len)
{
    NiroSpan s = *io_s;
    int argc = *io_argc;

    while (s.len > 0) {
        s = niro_pdf_skip_ws(s);
        if (s.len == 0) break;
        uint8_t c = s.ptr[0];

        if (c == '(') {
            NiroSpan r = s;
            niro_pdf_parse_string(s, NULL, &r);
            if (argc < max_args) {
                args[argc].kind = 2;
                args[argc].num = 0.0;
                args[argc].span = (NiroSpan){ s.ptr, (size_t)(r.ptr - s.ptr) };
                argc++;
            }
            s = r;
            continue;
        }
        if (c == '<') {
            if (s.len >= 2 && s.ptr[1] == '<') {
                s = niro_pdf_skip_value(s);
                continue;
            }
            NiroSpan r = s;
            niro_pdf_parse_hex_string(s, NULL, &r);
            if (argc < max_args) {
                args[argc].kind = 3;
                args[argc].num = 0.0;
                args[argc].span = (NiroSpan){ s.ptr, (size_t)(r.ptr - s.ptr) };
                argc++;
            }
            s = r;
            continue;
        }
        if (c == '[') {
            NiroSpan r = niro_pdf_skip_value(s);
            if (argc < max_args) {
                args[argc].kind = 4;
                args[argc].num = 0.0;
                args[argc].span = (NiroSpan){ s.ptr, (size_t)(r.ptr - s.ptr) };
                argc++;
            }
            s = r;
            continue;
        }
        if (c == '/') {
            NiroSpan r = s;
            niro_pdf_parse_name(s, NULL, 0, &r);
            if (argc < max_args) {
                args[argc].kind = 1;
                args[argc].num = 0.0;
                args[argc].span = (NiroSpan){ s.ptr, (size_t)(r.ptr - s.ptr) };
                argc++;
            }
            s = r;
            continue;
        }
        if ((c >= '0' && c <= '9') || c == '-' || c == '+' || c == '.') {
            double num = 0.0;
            NiroSpan r = s;
            if (niro_pdf_parse_number(s, &num, &r)) {
                if (argc < max_args) {
                    args[argc].kind = 0;
                    args[argc].num = num;
                    args[argc].span = (NiroSpan){0};
                    argc++;
                }
                s = r;
                continue;
            }
        }

        const uint8_t *os = s.ptr;
        while (s.len > 0 && !isspace((unsigned char)s.ptr[0]) &&
               s.ptr[0] != '/' && s.ptr[0] != '(' && s.ptr[0] != ')' &&
               s.ptr[0] != '<' && s.ptr[0] != '>' && s.ptr[0] != '[' &&
               s.ptr[0] != ']' && s.ptr[0] != '%') {
            s.ptr++;
            s.len--;
        }
        size_t olen = (size_t)(s.ptr - os);
        if (olen == 0) {
            s.ptr++;
            s.len--;
            continue;
        }
        *io_s = s;
        *io_argc = argc;
        *out_op = os;
        *out_op_len = olen;
        return true;
    }

    *io_s = s;
    *io_argc = argc;
    return false;
}

#endif /* NIRO_PDF_CS_LEXER_H */
