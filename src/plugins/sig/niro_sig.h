#ifndef NIRO_SIG_H
#define NIRO_SIG_H

#include <stdint.h>
#include <stddef.h>
#include <wchar.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum NiroSigStatus {
    NIRO_SIG_ERROR     = -1,
    NIRO_SIG_VALID     = 0,  /* Math valid, full coverage, trusted Windows CA chain */
    NIRO_SIG_UNTRUSTED = 1,  /* Math valid, full coverage, untrusted/self-signed chain */
    NIRO_SIG_PARTIAL   = 2,  /* Math valid, but bytes exist after /ByteRange (incremental update) */
    NIRO_SIG_INVALID   = 3   /* Signature mismatch or corrupt PKCS#7/CMS */
} NiroSigStatus;

typedef struct NiroSigResult {
    int32_t status;
    uint32_t win_error;
    uint8_t full_coverage;
    uint8_t chain_trusted;
    uint8_t pad[2];
    wchar_t signer_name[128];
    wchar_t detail[128];
} NiroSigResult;

typedef int (__cdecl *NiroSigVerifyFn)(
    const wchar_t *pdf_path,
    int64_t br0, int64_t br1,
    int64_t br2, int64_t br3,
    const uint8_t *sig_der,
    size_t sig_der_len,
    NiroSigResult *out_res);

#ifdef __cplusplus
}
#endif

#endif /* NIRO_SIG_H */
