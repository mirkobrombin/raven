/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 *
 * The certificate and the key of a PFX file beside the program: what the certificate says, the stores that hold it, its properties, and a
 * signature with its private key. The exit code names the first check that failed. */
#include <windows.h>
#include <wincrypt.h>

#define ENCODING (X509_ASN_ENCODING | PKCS_7_ASN_ENCODING)

static BYTE file_bytes[16384];
static union {
	CRYPT_KEY_PROV_INFO info;
	CERT_ENHKEY_USAGE uses;
	BYTE bytes[2048];
} buffer;

static BOOL read_file(CRYPT_DATA_BLOB *file)
{
	WCHAR path[MAX_PATH];
	DWORD length = GetModuleFileNameW(NULL, path, MAX_PATH);
	while (length && path[length - 1] != L'\\')
		--length;
	lstrcpyW(path + length, L"keys.pfx");
	const HANDLE handle = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
	file->pbData = file_bytes;
	const BOOL done = handle != INVALID_HANDLE_VALUE && ReadFile(handle, file_bytes, sizeof file_bytes, &file->cbData, NULL) && file->cbData;
	CloseHandle(handle);
	return done;
}

static int comparisons(PCCERT_CONTEXT certificate)
{
	FILETIME early = {0, 0x01000000}, late = {0, 0x02ff0000};
	BYTE use[2] = {0xff, 0xff};
	DWORD size = sizeof buffer;
	if (CertVerifyTimeValidity(NULL, certificate->pCertInfo) || CertVerifyTimeValidity(&early, certificate->pCertInfo) != -1 || CertVerifyTimeValidity(&late, certificate->pCertInfo) != 1)
		return 20;
	if (!CertGetIntendedKeyUsage(ENCODING, certificate->pCertInfo, use, 2) || use[0] != CERT_DIGITAL_SIGNATURE_KEY_USAGE || use[1])
		return 21;
	if (!CertGetEnhancedKeyUsage(certificate, 0, &buffer.uses, &size) || buffer.uses.cUsageIdentifier != 1 || lstrcmpA(buffer.uses.rgpszUsageIdentifier[0], szOID_PKIX_KP_CODE_SIGNING))
		return 22;
	if (!CertCompareCertificateName(ENCODING, &certificate->pCertInfo->Subject, &certificate->pCertInfo->Issuer) || !CertCompareCertificate(ENCODING, certificate->pCertInfo, certificate->pCertInfo))
		return 23;
	if (CertGetPublicKeyLength(ENCODING, &certificate->pCertInfo->SubjectPublicKeyInfo) != 2048 || CertFindExtension("1.2.3", certificate->pCertInfo->cExtension, certificate->pCertInfo->rgExtension))
		return 24;
	if (!CryptVerifyCertificateSignatureEx(0, ENCODING, CRYPT_VERIFY_CERT_SIGN_SUBJECT_CERT, (void *)certificate, CRYPT_VERIFY_CERT_SIGN_ISSUER_CERT, (void *)certificate, 0, NULL))
		return 25;
	if (!CryptVerifyCertificateSignature(0, ENCODING, certificate->pbCertEncoded, certificate->cbCertEncoded, &certificate->pCertInfo->SubjectPublicKeyInfo))
		return 26;
	return 0;
}

static int stores(HCERTSTORE store, PCCERT_CONTEXT certificate)
{
	const HCERTSTORE collection = CertOpenStore(CERT_STORE_PROV_COLLECTION, 0, 0, 0, NULL);
	if (!collection || !CertAddStoreToCollection(collection, store, 0, 0))
		return 30;
	PCCERT_CONTEXT found = CertFindCertificateInStore(collection, ENCODING, 0, CERT_FIND_EXISTING, certificate, NULL);
	if (!found || !CertCompareCertificate(ENCODING, found->pCertInfo, certificate->pCertInfo))
		return 31;
	CertFreeCertificateContext(found);
	const PCCERT_CHAIN_CONTEXT chain = CertFindChainInStore(collection, ENCODING, 0, CERT_CHAIN_FIND_BY_ISSUER, NULL, NULL);
	if (!chain || chain->rgpChain[0]->rgpElement[0]->pCertContext->cbCertEncoded != certificate->cbCertEncoded)
		return 32;
	if (CertFindChainInStore(collection, ENCODING, 0, CERT_CHAIN_FIND_BY_ISSUER, NULL, chain) || GetLastError() != (DWORD)CRYPT_E_NOT_FOUND)
		return 33;
	if (CertEnumCRLsInStore(store, NULL) || !CertControlStore(store, 0, CERT_STORE_CTRL_COMMIT, NULL))
		return 34;
	CertRemoveStoreFromCollection(collection, store);
	if (CertEnumCertificatesInStore(collection, NULL) || !CertCloseStore(collection, 0))
		return 35;
	found = CertEnumCertificatesInStore(store, NULL);
	if (!found || !CertDeleteCertificateFromStore(found) || CertEnumCertificatesInStore(store, NULL))
		return 36;
	return 0;
}

static int properties(PCCERT_CONTEXT certificate)
{
	static const WCHAR name[] = L"Another name";
	const CRYPT_DATA_BLOB given = {sizeof name, (BYTE *)name};
	DWORD size = sizeof buffer;
	if (!CertGetCertificateContextProperty(certificate, CERT_FRIENDLY_NAME_PROP_ID, buffer.bytes, &size) || lstrcmpW((const WCHAR *)buffer.bytes, L"Raven signer"))
		return 40;
	size = sizeof buffer;
	if (!CertSetCertificateContextProperty(certificate, CERT_FRIENDLY_NAME_PROP_ID, 0, &given) ||
		!CertGetCertificateContextProperty(certificate, CERT_FRIENDLY_NAME_PROP_ID, buffer.bytes, &size) || size != sizeof name || lstrcmpW((const WCHAR *)buffer.bytes, name))
		return 41;
	if (!CertSetCertificateContextProperty(certificate, CERT_FRIENDLY_NAME_PROP_ID, 0, NULL) || CertGetCertificateContextProperty(certificate, CERT_FRIENDLY_NAME_PROP_ID, NULL, &size))
		return 42;
	return 0;
}
