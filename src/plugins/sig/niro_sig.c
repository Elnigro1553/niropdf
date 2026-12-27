#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <wincrypt.h>
#include <stdio.h>
#include <string.h>
#include "niro_sig.h"

/* Optional standalone PKCS#7/CMS PDF signature verifier using native Windows Crypt32.
 * Loaded dynamically via LoadLibraryW ONLY when a PDF contains /Sig + /ByteRange. */

__declspec(dllexport) int __cdecl niro_sig_verify_file(
    const wchar_t *pdf_path,
    int64_t br0, int64_t br1,
    int64_t br2, int64_t br3,
    const uint8_t *sig_der,
    size_t sig_der_len,
    NiroSigResult *out_res)
{
    if (!out_res) return NIRO_SIG_ERROR;
    memset(out_res, 0, sizeof(*out_res));
    out_res->status = NIRO_SIG_ERROR;

    if (!pdf_path || !*pdf_path || !sig_der || sig_der_len < 16 || sig_der_len > (16u * 1024u * 1024u)) {
        wcscpy_s(out_res->detail, 128, L"Datos de firma incompletos.");
        return NIRO_SIG_ERROR;
    }
    if (br0 < 0 || br1 <= 0 || br2 < 0 || br3 <= 0 || br2 < br0 + br1) {
        wcscpy_s(out_res->detail, 128, L"ByteRange invalido.");
        return NIRO_SIG_INVALID;
    }

    HANDLE hf = CreateFileW(pdf_path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                            NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (hf == INVALID_HANDLE_VALUE) {
        out_res->win_error = GetLastError();
        wcscpy_s(out_res->detail, 128, L"No se pudo abrir el PDF.");
        return NIRO_SIG_ERROR;
    }
    LARGE_INTEGER fsz = {0};
    if (!GetFileSizeEx(hf, &fsz) || fsz.QuadPart <= 0) {
        CloseHandle(hf);
        wcscpy_s(out_res->detail, 128, L"Tamano de PDF invalido.");
        return NIRO_SIG_ERROR;
    }
    uint64_t file_size = (uint64_t)fsz.QuadPart;
    if ((uint64_t)br0 + (uint64_t)br1 > file_size || (uint64_t)br2 + (uint64_t)br3 > file_size) {
        CloseHandle(hf);
        wcscpy_s(out_res->detail, 128, L"ByteRange fuera de limites.");
        return NIRO_SIG_INVALID;
    }
    out_res->full_coverage = (br0 == 0 && ((uint64_t)br2 + (uint64_t)br3 == file_size)) ? 1 : 0;

    HANDLE hm = CreateFileMappingW(hf, NULL, PAGE_READONLY, 0, 0, NULL);
    if (!hm) {
        out_res->win_error = GetLastError();
        CloseHandle(hf);
        return NIRO_SIG_ERROR;
    }
    const uint8_t *base = (const uint8_t *)MapViewOfFile(hm, FILE_MAP_READ, 0, 0, 0);
    if (!base) {
        out_res->win_error = GetLastError();
        CloseHandle(hm); CloseHandle(hf);
        return NIRO_SIG_ERROR;
    }

    CRYPT_VERIFY_MESSAGE_PARA vp;
    memset(&vp, 0, sizeof(vp));
    vp.cbSize = sizeof(vp);
    vp.dwMsgAndCertEncodingType = X509_ASN_ENCODING | PKCS_7_ASN_ENCODING;

    const BYTE *ptrs[2] = { base + (size_t)br0, base + (size_t)br2 };
    DWORD sizes[2] = { (DWORD)br1, (DWORD)br3 };
    PCCERT_CONTEXT pCert = NULL;

    BOOL ok = CryptVerifyDetachedMessageSignature(
        &vp, 0, sig_der, (DWORD)sig_der_len, 2, ptrs, sizes, &pCert);

    if (!ok) {
        out_res->win_error = GetLastError();
        out_res->status = NIRO_SIG_INVALID;
        wcscpy_s(out_res->detail, 128, L"Firma invalida o documento modificado.");
    } else {
        if (pCert) {
            CertGetNameStringW(pCert, CERT_NAME_SIMPLE_DISPLAY_TYPE, 0, NULL, out_res->signer_name, 128);
            CERT_CHAIN_PARA cp; memset(&cp, 0, sizeof(cp)); cp.cbSize = sizeof(cp);
            PCCERT_CHAIN_CONTEXT pChain = NULL;
            if (CertGetCertificateChain(NULL, pCert, NULL, pCert->hCertStore, &cp, 0, NULL, &pChain) && pChain) {
                CERT_CHAIN_POLICY_PARA pp; memset(&pp, 0, sizeof(pp)); pp.cbSize = sizeof(pp);
                CERT_CHAIN_POLICY_STATUS ps; memset(&ps, 0, sizeof(ps)); ps.cbSize = sizeof(ps);
                if (CertVerifyCertificateChainPolicy(CERT_CHAIN_POLICY_BASE, pChain, &pp, &ps) && ps.dwError == 0) {
                    out_res->chain_trusted = 1;
                }
                CertFreeCertificateChain(pChain);
            }
            CertFreeCertificateContext(pCert);
        }
        if (!out_res->full_coverage) {
            out_res->status = NIRO_SIG_PARTIAL;
            wcscpy_s(out_res->detail, 128, L"Firma valida pero con bytes anexados despues.");
        } else if (out_res->chain_trusted) {
            out_res->status = NIRO_SIG_VALID;
            wcscpy_s(out_res->detail, 128, L"Firma valida y certificado de confianza.");
        } else {
            out_res->status = NIRO_SIG_UNTRUSTED;
            wcscpy_s(out_res->detail, 128, L"Firma integra; emisor no confiable/autofirmado.");
        }
    }

    UnmapViewOfFile(base);
    CloseHandle(hm);
    CloseHandle(hf);
    return out_res->status;
}

BOOL WINAPI DllMain(HINSTANCE hinst, DWORD reason, LPVOID reserved) {
    (void)hinst; (void)reason; (void)reserved;
    return TRUE;
}
