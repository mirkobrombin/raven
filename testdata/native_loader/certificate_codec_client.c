/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* The structures of certificates turned into their encodings and back, the names in them written as text, and what a window shows of an extension. */
#include <windows.h>
#include <wincrypt.h>

#define ENCODING (X509_ASN_ENCODING | PKCS_7_ASN_ENCODING)

static BYTE encoded[4096], again[4096];
static union {
	BYTE bytes[8192];
	ULONGLONG aligned;
	CERT_INFO info;
	CERT_NAME_INFO name;
	CERT_ALT_NAME_INFO names;
	CERT_BASIC_CONSTRAINTS2_INFO basic;
	CRYPT_BIT_BLOB bits;
	CTL_USAGE usage;
	CRL_INFO list;
	CRYPT_ATTRIBUTES attributes;
} held;
static DWORD size, held_size, allocations;

static int same(const void *left, const void *right, DWORD count)
{
	const BYTE *a = left, *b = right;
	while (count--)
		if (*a++ != *b++)
			return 0;
	return 1;
}

static int encode(LPCSTR type, const void *structure)
{
	size = sizeof encoded;
	return CryptEncodeObject(ENCODING, type, structure, encoded, &size);
}

static int decode(LPCSTR type)
{
	held_size = sizeof held;
	return CryptDecodeObject(ENCODING, type, encoded, size, 0, held.bytes, &held_size);
}

static LPVOID WINAPI give(size_t count)
{
	++allocations;
	return LocalAlloc(LPTR, count);
}

static int try_small(void)
{
	static const BYTE number[] = {2, 2, 0, 0x80}, flags[] = {3, 2, 5, 0xa0}, basic[] = {0x30, 6, 1, 1, 0xff, 2, 1, 2}, time[] = "\x17\x0d" "261222101112Z", late[] = "\x18\x0f" "20510102030405Z";
	SYSTEMTIME when = {2026, 12, 2, 22, 10, 11, 12, 0}, later = {2051, 1, 1, 2, 3, 4, 5, 0}, back;
	CERT_BASIC_CONSTRAINTS2_INFO constraints = {TRUE, TRUE, 2};
	CRYPT_ENCODE_PARA parameters = {sizeof parameters, give, NULL};
	BYTE use = 0xa7, *made = NULL;
	CRYPT_BIT_BLOB bits = {1, &use, 5};
	int value = 0x80;
	FILETIME moment;
	if (!encode(X509_INTEGER, &value) || size != 4 || !same(encoded, number, 4) || !decode(X509_INTEGER) || *(int *)held.bytes != 0x80)
		return 10;
	if (!encode(X509_KEY_USAGE, &bits) || size != 4 || !same(encoded, flags, 4) || !decode(szOID_KEY_USAGE) || held.bits.cbData != 1 || held.bits.pbData[0] != 0xa0 || held.bits.cUnusedBits != 5)
		return 11;
	if (!encode(szOID_BASIC_CONSTRAINTS2, &constraints) || size != 8 || !same(encoded, basic, 8) || !decode(X509_BASIC_CONSTRAINTS2) || !held.basic.fCA || held.basic.dwPathLenConstraint != 2)
		return 12;
	if (!SystemTimeToFileTime(&when, &moment) || !encode(PKCS_UTC_TIME, &moment) || size != 15 || !same(encoded, time, 15) || !decode(X509_CHOICE_OF_TIME) || !same(held.bytes, &moment, 8))
		return 13;
	if (!SystemTimeToFileTime(&later, &moment) || !encode(X509_CHOICE_OF_TIME, &moment) || size != 17 || !same(encoded, late, 17) || !decode(X509_CHOICE_OF_TIME) ||
		!FileTimeToSystemTime((FILETIME *)held.bytes, &back) || back.wYear != 2051 || back.wSecond != 5)
		return 14;
	size = 0;
	if (!CryptEncodeObjectEx(ENCODING, X509_INTEGER, &value, CRYPT_ENCODE_ALLOC_FLAG, &parameters, &made, &size) || allocations != 1 || size != 4 || !same(made, number, 4) || LocalFree(made))
		return 15;
	size = 3;
	if (CryptEncodeObject(ENCODING, X509_INTEGER, &value, encoded, &size) || GetLastError() != ERROR_MORE_DATA || size != 4)
		return 16;
	if (CryptEncodeObject(ENCODING, "1.2.3", &value, encoded, &size) || GetLastError() != ERROR_FILE_NOT_FOUND)
		return 17;
	encoded[0] = 4;
	return decode(X509_INTEGER) || GetLastError() != CRYPT_E_ASN1_BADTAG ? 18 : 0;
}

static int try_names(void)
{
	static const BYTE plain[] = {0x30, 13, 0x31, 11, 0x30, 9, 6, 3, 0x55, 4, 3, 0x13, 2, 'M', 'e'};
	CERT_NAME_BLOB blob = {0, encoded};
	CERT_RDN_ATTR *attribute;
	WCHAR text[128];
	const WCHAR *wrong;
	size = sizeof encoded;
	if (!CertStrToNameW(ENCODING, L"CN=Me", CERT_X500_NAME_STR, NULL, encoded, &size, NULL) || size != sizeof plain || !same(encoded, plain, size))
		return 20;
	size = sizeof encoded;
	if (!CertStrToNameA(ENCODING, "CN=\"Some, \"\"Inc\"\"\"; OU = Unit + 2.5.4.7=Here , C=IT", CERT_X500_NAME_STR, NULL, encoded, &size, NULL) || !decode(X509_NAME) || held.name.cRDN != 3 ||
		held.name.rgRDN[1].cRDNAttr != 2 || held.name.rgRDN[0].rgRDNAttr[0].Value.cbData != 22 || lstrcmpW((WCHAR *)held.name.rgRDN[0].rgRDNAttr[0].Value.pbData, L"Some, \"Inc\""))
		return 21;
	attribute = CertFindRDNAttr(szOID_LOCALITY_NAME, &held.name);
	if (!attribute || attribute->dwValueType != CERT_RDN_PRINTABLE_STRING || CertRDNValueToStrW(attribute->dwValueType, &attribute->Value, text, 128) != 5 || lstrcmpW(text, L"Here"))
		return 22;
	if (!CryptEncodeObject(ENCODING, X509_NAME, &held.name, again, &held_size) || held_size != size || !same(again, encoded, size))
		return 23;
	size = sizeof encoded;
	if (!CertStrToNameW(ENCODING, L"C=IT, CN=Citt\x00e0", CERT_X500_NAME_STR | CERT_NAME_STR_REVERSE_FLAG, NULL, encoded, &size, NULL) || !decode(X509_UNICODE_NAME) || held.name.cRDN != 2 ||
		held.name.rgRDN[0].rgRDNAttr[0].dwValueType != CERT_RDN_UTF8_STRING || lstrcmpW((WCHAR *)held.name.rgRDN[0].rgRDNAttr[0].Value.pbData, L"Citt\x00e0"))
		return 24;
	blob.cbData = size;
	if (CertNameToStrW(ENCODING, &blob, CERT_X500_NAME_STR, text, 128) != 15 || lstrcmpW(text, L"CN=Citt\x00e0, C=IT"))
		return 25;
	size = sizeof encoded;
	if (CertStrToNameW(ENCODING, L"CN=a, WHAT=b", CERT_X500_NAME_STR, NULL, encoded, &size, &wrong) || GetLastError() != (DWORD)CRYPT_E_INVALID_X500_STRING || *wrong != 'W')
		return 26;
	return 0;
}

static int try_extensions(void)
{
	static const BYTE usage[] = {0x30, 10, 6, 8, 0x2b, 6, 1, 5, 5, 7, 3, 1};
	BYTE address[4] = {10, 0, 0, 1};
	static CERT_ALT_NAME_ENTRY entries[3] = {{CERT_ALT_NAME_DNS_NAME}, {CERT_ALT_NAME_IP_ADDRESS}, {CERT_ALT_NAME_REGISTERED_ID}};
	CERT_ALT_NAME_INFO names = {3, entries};
	WCHAR text[256];
	entries[0].pwszDNSName = (LPWSTR)L"a.example";
	entries[1].IPAddress.cbData = 4;
	entries[1].IPAddress.pbData = address;
	entries[2].pszRegisteredID = (LPSTR)"1.2.840.113549";
	if (!encode(szOID_SUBJECT_ALT_NAME2, &names) || encoded[2] != 0x82 || encoded[13] != 0x87 || encoded[19] != 0x88 || !decode(X509_ALTERNATE_NAME) || held.names.cAltEntry != 3 ||
		lstrcmpW(held.names.rgAltEntry[0].pwszDNSName, L"a.example") || !same(held.names.rgAltEntry[1].IPAddress.pbData, address, 4) || lstrcmpA(held.names.rgAltEntry[2].pszRegisteredID, "1.2.840.113549"))
		return 30;
	held_size = sizeof text;
	if (!CryptFormatObject(ENCODING, 0, 0, NULL, szOID_SUBJECT_ALT_NAME2, encoded, size, text, &held_size) || lstrcmpW(text, L"DNS Name=a.example, IP Address=10.0.0.1, Registered ID=1.2.840.113549"))
		return 31;
	held_size = sizeof text;
	if (!CryptFormatObject(ENCODING, 0, CRYPT_FORMAT_STR_MULTI_LINE, NULL, szOID_ENHANCED_KEY_USAGE, usage, sizeof usage, text, &held_size) || lstrcmpW(text, L"Server Authentication (1.3.6.1.5.5.7.3.1)\r\n"))
		return 32;
	held_size = sizeof text;
	if (!CryptFormatObject(ENCODING, 0, 0, NULL, "1.2.3", usage, 3, text, &held_size) || lstrcmpW(text, L"30 0a 06") || held_size != 18)
		return 33;
	return 0;
}

static int try_whole(void)
{
	static const BYTE null[] = {5, 0};
	BYTE serial[2] = {0x34, 0x12}, name[64], key[4] = {1, 2, 3, 4}, value[2] = {5, 0}, sign[3] = {1, 2, 3}, *inside;
	CERT_EXTENSION extension = {(LPSTR)"1.2.3", TRUE, {2, value}};
	static CERT_INFO info = {CERT_V3};
	static CRL_ENTRY entry;
	static CRL_INFO list = {CRL_V2};
	static CERT_SIGNED_CONTENT_INFO whole;
	DWORD name_size = sizeof name, hash_size = 32, inside_size;
	BYTE hash[32], other[32];
	if (!CertStrToNameA(ENCODING, "CN=Whole", CERT_X500_NAME_STR, NULL, name, &name_size, NULL))
		return 40;
	info.SerialNumber.cbData = 2;
	info.SerialNumber.pbData = serial;
	info.SignatureAlgorithm.pszObjId = info.SubjectPublicKeyInfo.Algorithm.pszObjId = (LPSTR)szOID_RSA_RSA;
	info.Issuer.cbData = info.Subject.cbData = name_size;
	info.Issuer.pbData = info.Subject.pbData = name;
	info.NotBefore.dwHighDateTime = info.NotAfter.dwHighDateTime = 0x01d00000;
	info.SubjectPublicKeyInfo.PublicKey.cbData = 4;
	info.SubjectPublicKeyInfo.PublicKey.pbData = key;
	info.cExtension = 1;
	info.rgExtension = &extension;
	if (!encode(X509_CERT_TO_BE_SIGNED, &info))
		return 41;
	/* The certificate around it, whose parts are found inside of the whole. */
	inside = LocalAlloc(LPTR, size);
	inside_size = size;
	for (hash_size = 0; hash_size < size; ++hash_size)
		inside[hash_size] = encoded[hash_size];
	hash_size = 32;
	whole.ToBeSigned.cbData = size;
	whole.ToBeSigned.pbData = inside;
	whole.SignatureAlgorithm.pszObjId = (LPSTR)szOID_ECDSA_SHA256;
	whole.Signature.cbData = 3;
	whole.Signature.pbData = sign;
	if (!encode(X509_CERT, &whole) || encoded[size - 3] != 3 || encoded[size - 1] != 1)
		return 42;
	if (!decode(X509_CERT_TO_BE_SIGNED) || held.info.dwVersion != CERT_V3 || held.info.SerialNumber.cbData != 2 || !same(held.info.SerialNumber.pbData, serial, 2) || held.info.Subject.cbData != name_size ||
		held.info.SignatureAlgorithm.Parameters.cbData != 2 || !same(held.info.SignatureAlgorithm.Parameters.pbData, null, 2) || held.info.SubjectPublicKeyInfo.PublicKey.cbData != 4)
		return 43;
	if (held.info.cExtension != 1 || lstrcmpA(held.info.rgExtension->pszObjId, "1.2.3") || !held.info.rgExtension->fCritical || held.info.rgExtension->Value.cbData != 2 || held.info.IssuerUniqueId.cbData)
		return 44;
	if (!CryptEncodeObject(ENCODING, X509_CERT_TO_BE_SIGNED, &held.info, again, &held_size) || held_size != inside_size || !same(again, inside, inside_size))
		return 45;
	LocalFree(inside);
	entry.SerialNumber = info.SerialNumber;
	list.SignatureAlgorithm = info.SignatureAlgorithm;
	list.Issuer = info.Issuer;
	list.ThisUpdate = entry.RevocationDate = info.NotBefore;
	list.cCRLEntry = 1;
	list.rgCRLEntry = &entry;
	if (!encode(X509_CERT_CRL_TO_BE_SIGNED, &list) || !decode(X509_CERT_CRL_TO_BE_SIGNED) || held.list.dwVersion != CRL_V2 || held.list.NextUpdate.dwHighDateTime || held.list.cCRLEntry != 1 ||
		held.list.rgCRLEntry->SerialNumber.cbData != 2 || held.list.cExtension)
		return 46;
	if (!CryptHashCertificate(0, 0, 0, sign, 3, hash, &hash_size) || hash_size != 20)
		return 47;
	hash_size = 32;
	if (!CryptHashCertificate(0, CALG_SHA_256, 0, sign, 3, hash, &hash_size) || hash_size != 32 || !CryptHashCertificate2(L"SHA256", 0, NULL, sign, 3, other, &hash_size) || !same(hash, other, 32) || hash[0] != 3)
		return 48;
	if (CertOIDToAlgId(szOID_RSA_RSA) != CALG_RSA_KEYX || lstrcmpA(CertAlgIdToOID(CALG_SHA1), szOID_OIWSEC_sha1) || CertAlgIdToOID(1))
		return 49;
	return 0;
}

static int try_keys(void)
{
	struct {
		BLOBHEADER header;
		RSAPUBKEY key;
		BYTE modulus[4];
	} blob = {{PUBLICKEYBLOB, CUR_BLOB_VERSION, 0, CALG_RSA_KEYX}, {0x31415352, 32, 65537}, {1, 2, 3, 0x84}};
	static const BYTE wanted[] = {0x30, 12, 2, 5, 0, 0x84, 3, 2, 1, 2, 3, 1, 0, 1};
	if (!encode(RSA_CSP_PUBLICKEYBLOB, &blob) || size != sizeof wanted || !same(encoded, wanted, size))
		return 50;
	return !decode(szOID_RSA_RSA) || held_size != sizeof blob || !same(held.bytes, &blob, sizeof blob) ? 51 : 0;
}

int raven_entry(void)
{
	int failed;
	(void)((failed = try_small()) || (failed = try_names()) || (failed = try_extensions()) || (failed = try_whole()) || (failed = try_keys()));
	return failed;
}
