#include <windows.h>
#include <wincrypt.h>

/* Certificate stores with revocation lists: how elements are added and found, stores written to memory and to files and read back, the
 * checks of a certificate against lists and issuers, and the uses given to it. The exit code is the line of the first check that failed. */
#define CHECK(condition) do { if (!(condition)) ExitProcess(__LINE__); } while (0)

static const WCHAR container[] = L"RavenStoreKey";

static BOOL same(const void *one, const void *other, DWORD size)
{
	while (size--)
		if (((const BYTE *)one)[size] != ((const BYTE *)other)[size])
			return FALSE;
	return TRUE;
}

static void append(BYTE *out, DWORD *size, const void *bytes, DWORD count)
{
	DWORD at;

	for (at = 0; at < count; ++at)
		out[(*size)++] = ((const BYTE *)bytes)[at];
}

/* One DER value, its length always in two bytes. */
static void put(BYTE *out, DWORD *size, BYTE tag, const void *content, DWORD count)
{
	const BYTE head[] = {tag, 0x82, (BYTE)(count >> 8), (BYTE)count};

	append(out, size, head, sizeof head);
	append(out, size, content, count);
}

/* A list of the certificate's issuer, signed with its key, that names one serial number as compromised. */
static DWORD make_list(const CERT_CONTEXT *issuer, const CRYPT_INTEGER_BLOB *serial, const char *issued, BYTE *out)
{
	static const BYTE algorithm[] = {0x30, 0x0d, 0x06, 0x09, 0x2a, 0x86, 0x48, 0x86, 0xf7, 0x0d, 0x01, 0x01, 0x0b, 0x05, 0x00};
	static const BYTE reason[] = {0x30, 0x0c, 0x30, 0x0a, 0x06, 0x03, 0x55, 0x1d, 0x15, 0x04, 0x03, 0x0a, 0x01, 0x01}, version = 1;
	CRYPT_ALGORITHM_IDENTIFIER with = {szOID_RSA_SHA256RSA};
	/* The first byte of the number and of the bits stays zero. */
	static BYTE number[64], bits[300];
	BYTE entry[256], entries[300], body[1200], whole[2000];
	DWORD at, entry_size = 0, entries_size = 0, body_size = 0, whole_size = 0, size = 0, bits_size = sizeof bits - 1;
	HCRYPTPROV provider;

	for (at = 0; at < serial->cbData; ++at)
		number[serial->cbData - at] = serial->pbData[at];
	at = number[1] < 0x80;
	put(entry, &entry_size, 0x02, number + at, serial->cbData + 1 - at);
	put(entry, &entry_size, 0x17, "240101000000Z", 13);
	append(entry, &entry_size, reason, sizeof reason);
	put(entries, &entries_size, 0x30, entry, entry_size);
	put(body, &body_size, 0x02, &version, 1);
	append(body, &body_size, algorithm, sizeof algorithm);
	append(body, &body_size, issuer->pCertInfo->Subject.pbData, issuer->pCertInfo->Subject.cbData);
	put(body, &body_size, 0x17, issued, 13);
	put(body, &body_size, 0x17, "490101000000Z", 13);
	put(body, &body_size, 0x30, entries, entries_size);
	put(whole, &whole_size, 0x30, body, body_size);
	CHECK(CryptAcquireContextW(&provider, container, NULL, PROV_RSA_AES, 0));
	CHECK(CryptSignCertificate(provider, AT_KEYEXCHANGE, X509_ASN_ENCODING, whole, whole_size, &with, NULL, bits + 1, &bits_size));
	CryptReleaseContext(provider, 0);
	append(whole, &whole_size, algorithm, sizeof algorithm);
	put(whole, &whole_size, 0x03, bits, bits_size + 1);
	put(out, &size, 0x30, whole, whole_size);
	return size;
}

static int count(HCERTSTORE store)
{
	const CERT_CONTEXT *certificate = NULL;
	const CRL_CONTEXT *list = NULL;
	int found = 0;

	while ((certificate = CertEnumCertificatesInStore(store, certificate)))
		found += 10;
	while ((list = CertEnumCRLsInStore(store, list)))
		++found;
	return found;
}

/* The list as its context shows it, and the certificate against it. */
static void check_list(const CERT_CONTEXT *certificate, const CRL_CONTEXT *list, const CRL_CONTEXT *other)
{
	CRL_INFO *lists[] = {other->pCrlInfo, list->pCrlInfo};
	CRL_ENTRY *entry = NULL;
	BYTE hash[20];
	DWORD size = sizeof hash;

	CHECK(list->pCrlInfo->dwVersion == CRL_V2 && !lstrcmpA(list->pCrlInfo->SignatureAlgorithm.pszObjId, szOID_RSA_SHA256RSA));
	CHECK(CertCompareCertificateName(X509_ASN_ENCODING, &list->pCrlInfo->Issuer, &certificate->pCertInfo->Subject));
	CHECK(list->pCrlInfo->cCRLEntry == 1 && list->pCrlInfo->rgCRLEntry->cExtension == 1);
	CHECK(!lstrcmpA(list->pCrlInfo->rgCRLEntry->rgExtension->pszObjId, szOID_CRL_REASON_CODE));
	CHECK(CertFindCertificateInCRL(certificate, list, 0, NULL, &entry) && entry == list->pCrlInfo->rgCRLEntry);
	CHECK(CertFindCertificateInCRL(certificate, other, 0, NULL, &entry) && !entry);
	CHECK(CertVerifyCRLRevocation(X509_ASN_ENCODING, certificate->pCertInfo, 1, lists));
	CHECK(!CertVerifyCRLRevocation(X509_ASN_ENCODING, certificate->pCertInfo, 2, lists) && GetLastError() == (DWORD)CRYPT_E_REVOKED);
	CHECK(CertVerifyCRLTimeValidity(NULL, list->pCrlInfo) == 0);
	CHECK(CertVerifyCRLTimeValidity(&list->pCrlInfo->NextUpdate, other->pCrlInfo) == 0);
	CHECK(CertVerifyCRLTimeValidity(&list->pCrlInfo->ThisUpdate, other->pCrlInfo) == -1);
	CHECK(CertIsValidCRLForCertificate(certificate, list, 0, NULL));
	CHECK(CertGetCRLContextProperty(list, CERT_SHA1_HASH_PROP_ID, hash, &size) && size == 20);
}

static void check_adding(const CERT_CONTEXT *certificate, const CRL_CONTEXT *older, const CRL_CONTEXT *newer)
{
	const HCERTSTORE store = CertOpenStore(CERT_STORE_PROV_MEMORY, 0, 0, CERT_STORE_CREATE_NEW_FLAG, NULL);
	const CRL_CONTEXT *held;
	DWORD flags = CERT_STORE_SIGNATURE_FLAG | CERT_STORE_TIME_VALIDITY_FLAG;

	CHECK(CertAddCertificateContextToStore(store, certificate, CERT_STORE_ADD_NEW, NULL));
	CHECK(!CertAddCertificateContextToStore(store, certificate, CERT_STORE_ADD_NEW, NULL) && GetLastError() == (DWORD)CRYPT_E_EXISTS);
	CHECK(CertAddCertificateContextToStore(store, certificate, CERT_STORE_ADD_REPLACE_EXISTING, NULL));
	CHECK(count(store) == 10);
	CHECK(CertAddEncodedCRLToStore(store, X509_ASN_ENCODING, older->pbCrlEncoded, older->cbCrlEncoded, CERT_STORE_ADD_NEW, NULL));
	CHECK(CertAddCRLContextToStore(store, newer, CERT_STORE_ADD_NEWER, &held) && held->cbCrlEncoded == newer->cbCrlEncoded);
	CHECK(same(held->pbCrlEncoded, newer->pbCrlEncoded, newer->cbCrlEncoded) && count(store) == 11);
	CertFreeCRLContext(held);
	CHECK(!CertAddCRLContextToStore(store, older, CERT_STORE_ADD_NEWER, NULL) && GetLastError() == (DWORD)CRYPT_E_EXISTS);
	CHECK(CertAddCRLContextToStore(store, older, CERT_STORE_ADD_ALWAYS, NULL) && count(store) == 12);
	held = CertGetCRLFromStore(store, certificate, NULL, &flags);
	CHECK(held && !flags && held->hCertStore == store);
	CHECK((held = CertFindCRLInStore(store, X509_ASN_ENCODING, 0, CRL_FIND_ISSUED_BY, certificate, held)));
	CHECK(!CertFindCRLInStore(store, X509_ASN_ENCODING, 0, CRL_FIND_ISSUED_BY, certificate, held) && GetLastError() == (DWORD)CRYPT_E_NOT_FOUND);
	held = CertFindCRLInStore(store, X509_ASN_ENCODING, CRL_FIND_ISSUED_BY_SIGNATURE_FLAG, CRL_FIND_ISSUED_BY, certificate, NULL);
	CHECK(held && CertDeleteCRLFromStore(CertDuplicateCRLContext(held)) && count(store) == 11);
	CertFreeCRLContext(held);
	CHECK(CertCloseStore(store, 0));
}

static void check_issuer(const CERT_CONTEXT *certificate, const CRL_CONTEXT *list)
{
	const HCERTSTORE store = CertOpenStore(CERT_STORE_PROV_MEMORY, 0, 0, 0, NULL);
	const CERT_CONTEXT *held;
	CERT_REVOCATION_STATUS status = {sizeof status};
	CERT_REVOCATION_PARA how = {sizeof how};
	void *chain[] = {(void *)certificate};
	DWORD flags = CERT_STORE_SIGNATURE_FLAG | CERT_STORE_TIME_VALIDITY_FLAG | CERT_STORE_REVOCATION_FLAG;

	CHECK(CertAddCertificateContextToStore(store, certificate, CERT_STORE_ADD_ALWAYS, &held));
	CHECK(CertVerifySubjectCertificateContext(held, held, &flags) && flags == CERT_STORE_NO_CRL_FLAG);
	CHECK(!CertVerifyRevocation(X509_ASN_ENCODING, CERT_CONTEXT_REVOCATION_TYPE, 1, chain, 0, NULL, &status));
	CHECK(status.dwError == (DWORD)CRYPT_E_NO_REVOCATION_CHECK && GetLastError() == status.dwError);
	CHECK(CertAddCRLContextToStore(store, list, CERT_STORE_ADD_ALWAYS, NULL));
	flags = CERT_STORE_SIGNATURE_FLAG | CERT_STORE_REVOCATION_FLAG;
	CHECK(CertVerifySubjectCertificateContext(held, NULL, &flags) && flags == CERT_STORE_REVOCATION_FLAG);
	flags = 0;
	CHECK(!CertGetIssuerCertificateFromStore(store, held, NULL, &flags) && GetLastError() == (DWORD)CRYPT_E_SELF_SIGNED);
	how.hCrlStore = store;
	CHECK(!CertVerifyRevocation(X509_ASN_ENCODING, CERT_CONTEXT_REVOCATION_TYPE, 1, chain, 0, &how, &status));
	CHECK(status.dwError == (DWORD)CRYPT_E_REVOKED && status.dwReason == CRL_REASON_KEY_COMPROMISE && !status.dwIndex);
	CertFreeCertificateContext(held);
	CertCloseStore(store, 0);
}

/* The friendly name goes along in a serialized store. */
static void check_name(HCERTSTORE store)
{
	const CERT_CONTEXT *certificate = CertEnumCertificatesInStore(store, NULL);
	WCHAR name[32];
	DWORD size = sizeof name;

	CHECK(certificate && CertGetCertificateContextProperty(certificate, CERT_FRIENDLY_NAME_PROP_ID, name, &size) && !lstrcmpW(name, L"A friend"));
	CertFreeCertificateContext(certificate);
}

static void check_saving(const CERT_CONTEXT *certificate, const CRL_CONTEXT *list)
{
	static BYTE bytes[16384], element[8192];
	const LPCSTR providers[] = {CERT_STORE_PROV_SERIALIZED, CERT_STORE_PROV_PKCS7};
	CRYPT_DATA_BLOB name = {sizeof L"A friend", (BYTE *)L"A friend"}, blob = {0, bytes};
	HCERTSTORE store = CertOpenStore(CERT_STORE_PROV_MEMORY, 0, 0, 0, NULL), read;
	const CERT_CONTEXT *made = NULL;
	WCHAR path[MAX_PATH];
	DWORD form, size = sizeof element, kind = 0;
	HCRYPTMSG message;

	CHECK(CertSetCertificateContextProperty(certificate, CERT_FRIENDLY_NAME_PROP_ID, 0, &name));
	CHECK(CertAddCertificateContextToStore(store, certificate, CERT_STORE_ADD_ALWAYS, NULL) && CertAddCRLContextToStore(store, list, CERT_STORE_ADD_ALWAYS, NULL));
	for (form = CERT_STORE_SAVE_AS_STORE; form <= CERT_STORE_SAVE_AS_PKCS7; ++form) {
		CRYPT_DATA_BLOB wanted = {0};
		CHECK(CertSaveStore(store, PKCS_7_ASN_ENCODING, form, CERT_STORE_SAVE_TO_MEMORY, &wanted, 0) && wanted.cbData > certificate->cbCertEncoded + list->cbCrlEncoded);
		blob.cbData = wanted.cbData - 1;
		CHECK(!CertSaveStore(store, PKCS_7_ASN_ENCODING, form, CERT_STORE_SAVE_TO_MEMORY, &blob, 0) && GetLastError() == ERROR_MORE_DATA);
		blob.cbData = sizeof bytes;
		CHECK(CertSaveStore(store, PKCS_7_ASN_ENCODING, form, CERT_STORE_SAVE_TO_MEMORY, &blob, 0) && blob.cbData == wanted.cbData);
		read = CertOpenStore(providers[form - 1], PKCS_7_ASN_ENCODING, 0, 0, &blob);
		CHECK(read && count(read) == 11);
		check_name(read);
		CertCloseStore(read, 0);
	}
	/* What is in the buffer now is a message. */
	message = CryptMsgOpenToDecode(PKCS_7_ASN_ENCODING, 0, 0, 0, NULL, NULL);
	CHECK(message && CryptMsgUpdate(message, bytes, blob.cbData, TRUE));
	read = CertOpenStore(CERT_STORE_PROV_MSG, PKCS_7_ASN_ENCODING, 0, 0, message);
	CHECK(read && count(read) == 11);
	CertCloseStore(read, 0);
	CryptMsgClose(message);
	CHECK(GetTempPathW(MAX_PATH - 32, path) && lstrcatW(path, L"raven-store.sst"));
	CHECK(CertSaveStore(store, 0, CERT_STORE_SAVE_AS_STORE, CERT_STORE_SAVE_TO_FILENAME_W, path, 0));
	CertCloseStore(store, 0);
	store = CertOpenStore(CERT_STORE_PROV_FILENAME_W, 0, 0, CERT_FILE_STORE_COMMIT_ENABLE_FLAG, path);
	CHECK(store && count(store) == 11);
	check_name(store);
	CHECK(CertDeleteCRLFromStore(CertEnumCRLsInStore(store, NULL)) && CertCloseStore(store, 0));
	store = CertOpenStore(CERT_STORE_PROV_FILENAME_W, 0, 0, CERT_STORE_READONLY_FLAG, path);
	CHECK(store && count(store) == 10 && CertCloseStore(store, 0));
	CHECK(DeleteFileW(path));
	CHECK(!CertOpenStore(CERT_STORE_PROV_FILENAME_W, 0, 0, CERT_STORE_OPEN_EXISTING_FLAG, path) && GetLastError() == ERROR_FILE_NOT_FOUND);
	CHECK(CertSerializeCertificateStoreElement(certificate, 0, element, &size));
	CHECK(CertAddSerializedElementToStore(NULL, element, size, CERT_STORE_ADD_ALWAYS, 0, CERT_STORE_ALL_CONTEXT_FLAG, &kind, (const void **)&made));
	CHECK(kind == CERT_STORE_CERTIFICATE_CONTEXT && made->cbCertEncoded == certificate->cbCertEncoded);
	CertFreeCertificateContext(made);
}

struct listing {
	BOOL personal, own;
};

static BOOL WINAPI list_store(const void *name, DWORD flags, PCERT_SYSTEM_STORE_INFO information, void *reserved, void *argument)
{
	struct listing *found = argument;

	found->personal |= !lstrcmpiW(name, L"My") && flags == CERT_SYSTEM_STORE_CURRENT_USER;
	found->own |= !lstrcmpW(name, L"RavenStore");
	return TRUE;
}

static BOOL trusted(const CERT_CONTEXT *certificate)
{
	CERT_CHAIN_PARA how = {sizeof how};
	const CERT_CHAIN_CONTEXT *chain;
	BOOL good;

	CHECK(CertGetCertificateChain(NULL, certificate, NULL, NULL, &how, 0, NULL, &chain));
	good = !(chain->TrustStatus.dwErrorStatus & CERT_TRUST_IS_UNTRUSTED_ROOT);
	CertFreeCertificateChain(chain);
	return good;
}
