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

static int signature(PCCERT_CONTEXT certificate)
{
	static const BYTE message[] = "signed with the key of a certificate";
	static BYTE signed_bytes[512];
	HCRYPTPROV provider = 0, named = 0;
	HCRYPTHASH hash;
	HCRYPTKEY key;
	DWORD use = 0, size = sizeof signed_bytes;
	BOOL release = FALSE;
	if (!CryptAcquireCertificatePrivateKey(certificate, CRYPT_ACQUIRE_SILENT_FLAG, NULL, &provider, &use, &release) || use != AT_KEYEXCHANGE || !release)
		return 50;
	if (!CryptCreateHash(provider, CALG_SHA1, 0, 0, &hash) || !CryptHashData(hash, message, sizeof message, 0) || !CryptSignHashW(hash, use, NULL, 0, signed_bytes, &size) || size != 256)
		return 51;
	if (!CryptImportPublicKeyInfo(provider, ENCODING, &certificate->pCertInfo->SubjectPublicKeyInfo, &key) || !CryptVerifySignatureW(hash, signed_bytes, size, key, NULL, 0))
		return 52;
	/* The certificate names the container of its key, which opens on its own as well. */
	size = sizeof buffer;
	if (!CertGetCertificateContextProperty(certificate, CERT_KEY_PROV_INFO_PROP_ID, &buffer, &size) || buffer.info.dwKeySpec != AT_KEYEXCHANGE)
		return 53;
	if (!CryptAcquireContextW(&named, buffer.info.pwszContainerName, buffer.info.pwszProvName, buffer.info.dwProvType, 0) || !CryptGetUserKey(named, AT_KEYEXCHANGE, &key))
		return 54;
	return CryptReleaseContext(named, 0) && CryptReleaseContext(provider, 0) ? 0 : 55;
}

static int containers(void)
{
	HCRYPTPROV provider = 0;
	HCRYPTKEY key = 0;
	if (CryptAcquireContextW(&provider, L"Raven test", NULL, PROV_RSA_FULL, 0) || GetLastError() != (DWORD)NTE_BAD_KEYSET)
		return 60;
	if (!CryptAcquireContextW(&provider, L"Raven test", NULL, PROV_RSA_FULL, CRYPT_NEWKEYSET) || !CryptGenKey(provider, AT_SIGNATURE, 1024 << 16, &key) || !CryptReleaseContext(provider, 0))
		return 61;
	if (CryptAcquireContextW(&provider, L"Raven test", NULL, PROV_RSA_FULL, CRYPT_NEWKEYSET) || GetLastError() != (DWORD)NTE_EXISTS)
		return 62;
	if (!CryptAcquireContextW(&provider, L"Raven test", NULL, PROV_RSA_FULL, 0) || !CryptGetUserKey(provider, AT_SIGNATURE, &key) || CryptGetUserKey(provider, AT_KEYEXCHANGE, &key))
		return 63;
	return CryptReleaseContext(provider, 0) && CryptAcquireContextW(&provider, L"Raven test", NULL, PROV_RSA_FULL, CRYPT_DELETEKEYSET) ? 0 : 64;
}

int raven_entry(void)
{
	CRYPT_DATA_BLOB file;
	int failed;
	if (!read_file(&file) || !PFXIsPFXBlob(&file))
		return 1;
	if (PFXVerifyPassword(&file, L"wrong", 0) || !PFXVerifyPassword(&file, L"secret", 0))
		return 2;
	if (PFXImportCertStore(&file, L"wrong", 0) || GetLastError() != ERROR_INVALID_PASSWORD)
		return 3;
	const HCERTSTORE store = PFXImportCertStore(&file, L"secret", CRYPT_EXPORTABLE);
	const PCCERT_CONTEXT certificate = store ? CertEnumCertificatesInStore(store, NULL) : NULL;
	if (!certificate)
		return 4;
	if ((failed = comparisons(certificate)) || (failed = properties(certificate)) || (failed = signature(certificate)) || (failed = containers()) || (failed = stores(store, certificate)))
		return failed;
	return CertFreeCertificateContext(certificate) && CertCloseStore(store, 0) ? 0 : 5;
}
