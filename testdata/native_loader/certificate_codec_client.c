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
