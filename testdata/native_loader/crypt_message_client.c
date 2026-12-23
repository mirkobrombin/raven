#include <windows.h>
#include <wincrypt.h>
#include <ncrypt.h>

/* Self-signed certificates and the messages signed and encrypted with them: with keys of a provider and of the key storage, whole and
 * detached, in one call and piece by piece. The exit code is the line of the first check that failed. */
#define CHECK(condition) do { if (!(condition)) ExitProcess(__LINE__); } while (0)

static const BYTE text[] = "A message that is signed, sealed and delivered.";
static BYTE signed_message[8192], opened[8192];

static BOOL same(const void *one, const void *other, DWORD size)
{
	while (size--)
		if (((const BYTE *)one)[size] != ((const BYTE *)other)[size])
			return FALSE;
	return TRUE;
}

static const CERT_CONTEXT *issue(ULONG_PTR key, CRYPT_KEY_PROV_INFO *info, LPCSTR algorithm)
{
	static const WCHAR subject[] = L"CN=Raven Signer, O=Raven";
	CRYPT_ALGORITHM_IDENTIFIER signature = {(LPSTR)algorithm};
	BYTE name[256];
	CERT_NAME_BLOB blob = {sizeof name, name};

	if (!CertStrToNameW(X509_ASN_ENCODING, subject, CERT_X500_NAME_STR, NULL, name, &blob.cbData, NULL))
		return NULL;
	return CertCreateSelfSignCertificate(key, &blob, 0, info, &signature, NULL, NULL, NULL);
}

static DWORD sign(const CERT_CONTEXT *certificate, BOOL detached, BOOL attribute)
{
	static const BYTE value[] = {0x04, 0x03, 'a', 'b', 'c'};
	CRYPT_ATTR_BLOB values = {sizeof value, (BYTE *)value};
	CRYPT_ATTRIBUTE added = {"1.3.6.1.4.1.99999.1", 1, &values};
	CRYPT_SIGN_MESSAGE_PARA how = {sizeof how, PKCS_7_ASN_ENCODING | X509_ASN_ENCODING, certificate, {szOID_NIST_sha256}};
	const BYTE *parts[] = {text};
	DWORD sizes[] = {sizeof text}, size = sizeof signed_message;

	how.cMsgCert = 1;
	how.rgpMsgCert = &certificate;
	how.cAuthAttr = attribute;
	how.rgAuthAttr = &added;
	return CryptSignMessage(&how, detached, 1, parts, sizes, signed_message, &size) ? size : 0;
}

static void check_signature(const CERT_CONTEXT *certificate)
{
	CRYPT_VERIFY_MESSAGE_PARA how = {sizeof how, PKCS_7_ASN_ENCODING | X509_ASN_ENCODING};
	const CERT_CONTEXT *signer = NULL;
	const BYTE *parts[] = {text};
	DWORD sizes[] = {sizeof text}, size, opened_size;
	int attribute;

	for (attribute = 0; attribute < 2; ++attribute) {
		size = sign(certificate, FALSE, attribute);
		CHECK(size);
		opened_size = sizeof opened;
		CHECK(CryptVerifyMessageSignature(&how, 0, signed_message, size, opened, &opened_size, &signer));
		CHECK(opened_size == sizeof text && same(opened, text, sizeof text));
		CHECK(signer && signer->cbCertEncoded == certificate->cbCertEncoded &&
			same(signer->pbCertEncoded, certificate->pbCertEncoded, signer->cbCertEncoded));
		CertFreeCertificateContext(signer);
		CHECK(CryptGetMessageSignerCount(PKCS_7_ASN_ENCODING, signed_message, size) == 1);
		CHECK(!CryptVerifyMessageSignature(&how, 1, signed_message, size, NULL, NULL, NULL) && GetLastError() == (DWORD)CRYPT_E_NO_SIGNER);
		size = sign(certificate, TRUE, attribute);
		CHECK(size && CryptVerifyDetachedMessageSignature(&how, 0, signed_message, size, 1, parts, sizes, NULL));
		--sizes[0];
		CHECK(!CryptVerifyDetachedMessageSignature(&how, 0, signed_message, size, 1, parts, sizes, NULL));
		++sizes[0];
	}
}

/* The same message read through a handle, with its attributes, its content changed and an attribute added after the fact. */
static void check_handle(const CERT_CONTEXT *certificate)
{
	static BYTE info_bytes[4096];
	static const BYTE added[] = {0x30, 0x0d, 0x06, 0x06, 0x2b, 0x06, 0x01, 0x04, 0x01, 0x01, 0x31, 0x03, 0x02, 0x01, 0x07};
	CMSG_CTRL_ADD_SIGNER_UNAUTH_ATTR_PARA adding = {sizeof adding, 0, {sizeof added, (BYTE *)added}};
	const CMSG_SIGNER_INFO *info = (const CMSG_SIGNER_INFO *)info_bytes;
	DWORD size = sign(certificate, FALSE, TRUE), number = 0, count = sizeof number;
	HCRYPTMSG message = CryptMsgOpenToDecode(PKCS_7_ASN_ENCODING, 0, 0, 0, NULL, NULL);

	CHECK(message && !CryptMsgUpdate(message, signed_message, 8, FALSE) && GetLastError() == (DWORD)CRYPT_E_MSG_ERROR);
	CHECK(CryptMsgUpdate(message, signed_message, size, TRUE));
	CHECK(CryptMsgGetParam(message, CMSG_TYPE_PARAM, 0, &number, &count) && number == CMSG_SIGNED);
	count = 1;
	CHECK(!CryptMsgGetParam(message, CMSG_CERT_COUNT_PARAM, 0, &number, &count) && GetLastError() == ERROR_MORE_DATA && count == 4);
	CHECK(CryptMsgGetParam(message, CMSG_CERT_COUNT_PARAM, 0, &number, &count) && number == 1);
	count = sizeof info_bytes;
	CHECK(CryptMsgGetParam(message, CMSG_SIGNER_INFO_PARAM, 0, info_bytes, &count));
	CHECK(info->dwVersion == 1 && info->AuthAttrs.cAttr == 3 && !info->UnauthAttrs.cAttr);
	CHECK(!lstrcmpA(info->HashAlgorithm.pszObjId, szOID_NIST_sha256));
	CHECK(info->SerialNumber.cbData == certificate->pCertInfo->SerialNumber.cbData &&
		same(info->SerialNumber.pbData, certificate->pCertInfo->SerialNumber.pbData, info->SerialNumber.cbData));
	CHECK(CryptMsgControl(message, 0, CMSG_CTRL_VERIFY_SIGNATURE, certificate->pCertInfo));
	CHECK(CryptMsgControl(message, 0, CMSG_CTRL_ADD_SIGNER_UNAUTH_ATTR, &adding));
	count = sizeof info_bytes;
	CHECK(CryptMsgGetParam(message, CMSG_SIGNER_INFO_PARAM, 0, info_bytes, &count));
	CHECK(info->UnauthAttrs.cAttr == 1 && !lstrcmpA(info->UnauthAttrs.rgAttr[0].pszObjId, "1.3.6.1.4.1.1"));
	size = sizeof signed_message;
	CHECK(CryptMsgGetParam(message, CMSG_ENCODED_MESSAGE, 0, signed_message, &size));
	CHECK(CryptMsgDuplicate(message) == message && CryptMsgClose(message) && CryptMsgClose(message));
	message = CryptMsgOpenToDecode(PKCS_7_ASN_ENCODING, 0, 0, 0, NULL, NULL);
	CHECK(CryptMsgUpdate(message, signed_message, size, TRUE));
	CHECK(CryptMsgControl(message, 0, CMSG_CTRL_VERIFY_SIGNATURE, certificate->pCertInfo));
	CryptMsgClose(message);
}

static BYTE streamed[8192];
static DWORD streamed_size;

static BOOL WINAPI take(const void *argument, BYTE *data, DWORD size, BOOL final)
{
	while (size--)
		streamed[streamed_size++] = *data++;
	return TRUE;
}

/* A digested message written and read as a stream. */
static void check_digest(void)
{
	CMSG_HASHED_ENCODE_INFO info = {sizeof info, 0, {szOID_NIST_sha256}};
	CMSG_STREAM_INFO stream = {CMSG_INDEFINITE_LENGTH, take, NULL};
	HCRYPTMSG message = CryptMsgOpenToEncode(PKCS_7_ASN_ENCODING, 0, CMSG_HASHED, &info, NULL, &stream);
	BYTE digest[32], again[32];
	DWORD size = sizeof digest, count = sizeof again;

	CHECK(message && CryptMsgUpdate(message, text, 10, FALSE) && CryptMsgUpdate(message, text + 10, sizeof text - 10, TRUE) && streamed_size);
	CHECK(CryptMsgGetParam(message, CMSG_COMPUTED_HASH_PARAM, 0, digest, &size) && size == 32);
	CryptMsgClose(message);
	message = CryptMsgOpenToDecode(PKCS_7_ASN_ENCODING, 0, 0, 0, NULL, NULL);
	CHECK(CryptMsgUpdate(message, streamed, streamed_size, TRUE) && CryptMsgControl(message, 0, CMSG_CTRL_VERIFY_HASH, NULL));
	CHECK(CryptMsgGetParam(message, CMSG_HASH_DATA_PARAM, 0, again, &count) && count == 32 && same(digest, again, 32));
	CryptMsgClose(message);
}

static void check_envelope(const CERT_CONTEXT *certificate)
{
	static LPCSTR const ciphers[] = {szOID_NIST_AES256_CBC, szOID_NIST_AES128_CBC, szOID_RSA_DES_EDE3_CBC};
	CRYPT_ENCRYPT_MESSAGE_PARA how = {sizeof how, PKCS_7_ASN_ENCODING | X509_ASN_ENCODING};
	HCERTSTORE store = CertOpenStore(CERT_STORE_PROV_MEMORY, 0, 0, CERT_STORE_CREATE_NEW_FLAG, NULL);
	CRYPT_DECRYPT_MESSAGE_PARA opening = {sizeof opening, PKCS_7_ASN_ENCODING | X509_ASN_ENCODING, 1, &store};
	const CERT_CONTEXT *used = NULL;
	DWORD size, opened_size, at;

	CHECK(CertAddCertificateContextToStore(store, certificate, CERT_STORE_ADD_ALWAYS, NULL));
	for (at = 0; at < ARRAYSIZE(ciphers); ++at) {
		how.ContentEncryptionAlgorithm.pszObjId = (LPSTR)ciphers[at];
		size = sizeof signed_message;
		CHECK(CryptEncryptMessage(&how, 1, &certificate, text, sizeof text, signed_message, &size));
		opened_size = sizeof opened;
		CHECK(CryptDecryptMessage(&opening, signed_message, size, opened, &opened_size, &used));
		CHECK(opened_size == sizeof text && same(opened, text, sizeof text) && used);
		CertFreeCertificateContext(used);
	}
	CertCloseStore(store, 0);
}

static const CERT_CONTEXT *stored_key(LPCWSTR algorithm, LPCWSTR name, LPCSTR signature)
{
	CRYPT_KEY_PROV_INFO info = {(LPWSTR)name, (LPWSTR)MS_KEY_STORAGE_PROVIDER};
	const CERT_CONTEXT *certificate;
	NCRYPT_PROV_HANDLE provider;
	NCRYPT_KEY_HANDLE key;

	CHECK(!NCryptOpenStorageProvider(&provider, MS_KEY_STORAGE_PROVIDER, 0));
	CHECK(!NCryptCreatePersistedKey(provider, &key, algorithm, name, 0, NCRYPT_OVERWRITE_KEY_FLAG) && !NCryptFinalizeKey(key, 0));
	certificate = issue(key, &info, signature);
	NCryptFreeObject(key);
	NCryptFreeObject(provider);
	return certificate;
}

/* A program without a signature is looked into and is none of the objects asked for. */
static void check_unsigned(void)
{
	static BYTE program[1024] = "MZ";
	CERT_BLOB blob = {sizeof program, program};

	CHECK(!CryptQueryObject(CERT_QUERY_OBJECT_BLOB, &blob, CERT_QUERY_CONTENT_FLAG_PKCS7_SIGNED_EMBED, CERT_QUERY_FORMAT_FLAG_ALL, 0, NULL, NULL, NULL, NULL, NULL, NULL));
	CHECK(GetLastError() == (DWORD)CRYPT_E_NO_MATCH);
}

int raven_entry(void)
{
	CRYPT_KEY_PROV_INFO info = {L"RavenMessageKey", NULL, PROV_RSA_AES, 0, 0, NULL, AT_KEYEXCHANGE};
	const CERT_CONTEXT *certificate = issue(0, &info, szOID_RSA_SHA256RSA);
	BCRYPT_KEY_HANDLE key;

	CHECK(certificate);
	CHECK(CertCompareCertificateName(X509_ASN_ENCODING, &certificate->pCertInfo->Issuer, &certificate->pCertInfo->Subject));
	CHECK(CryptVerifyCertificateSignature(0, X509_ASN_ENCODING, certificate->pbCertEncoded, certificate->cbCertEncoded,
		&certificate->pCertInfo->SubjectPublicKeyInfo));
	CHECK(CertVerifyTimeValidity(NULL, certificate->pCertInfo) == 0);
	CHECK(CryptImportPublicKeyInfoEx2(X509_ASN_ENCODING, &certificate->pCertInfo->SubjectPublicKeyInfo, 0, NULL, &key) && !BCryptDestroyKey(key));
	check_signature(certificate);
	check_handle(certificate);
	check_digest();
	check_unsigned();
	check_envelope(certificate);
	CertFreeCertificateContext(certificate);
	certificate = stored_key(BCRYPT_RSA_ALGORITHM, L"RavenStoredRsa", szOID_RSA_SHA256RSA);
	CHECK(certificate);
	check_signature(certificate);
	CertFreeCertificateContext(certificate);
	certificate = stored_key(BCRYPT_ECDSA_P256_ALGORITHM, L"RavenStoredCurve", szOID_ECDSA_SHA256);
	CHECK(certificate);
	check_signature(certificate);
	CertFreeCertificateContext(certificate);
	return 0;
}
