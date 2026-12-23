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
