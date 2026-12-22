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
