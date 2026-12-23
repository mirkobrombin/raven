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
