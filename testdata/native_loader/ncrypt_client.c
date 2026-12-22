/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Keys of the key storage: named ones that stay, ones that live as long as their handle, their files, and secrets sealed for the user. */
#define _WIN32_WINNT 0x0A00
#include <windows.h>
#include <bcrypt.h>
#include <ncrypt.h>

SECURITY_STATUS WINAPI NCryptCreateProtectionDescriptor(LPCWSTR rule, DWORD flags, void **out);
SECURITY_STATUS WINAPI NCryptCloseProtectionDescriptor(void *descriptor);
SECURITY_STATUS WINAPI NCryptProtectSecret(void *descriptor, DWORD flags, const BYTE *data, ULONG size, const void *memory, HWND window, BYTE **out, ULONG *out_size);
SECURITY_STATUS WINAPI NCryptUnprotectSecret(void **descriptor, DWORD flags, const BYTE *data, ULONG size, const void *memory, HWND window, BYTE **out, ULONG *out_size);

static BYTE blob[4096], again[4096];

static int same(const BYTE *left, const BYTE *right, DWORD size)
{
	while (size--)
		if (*left++ != *right++)
			return 0;
	return 1;
}

static int try_named(NCRYPT_PROV_HANDLE provider)
{
	static const WCHAR name[] = L"Raven test/key";
	BCRYPT_PKCS1_PADDING_INFO padding = {BCRYPT_SHA256_ALGORITHM};
	NCRYPT_KEY_HANDLE key, opened;
	NCryptKeyName *listed;
	BYTE hash[32] = {1, 2, 3}, signature[256];
	WCHAR text[64];
	DWORD bits = 1024, size, found = 0;
	void *state = NULL;
	if (NCryptOpenKey(provider, &key, name, 0, 0) != NTE_BAD_KEYSET)
		return 10;
	if (NCryptCreatePersistedKey(provider, &key, NCRYPT_RSA_ALGORITHM, name, AT_SIGNATURE, 0) || NCryptSetProperty(key, NCRYPT_LENGTH_PROPERTY, (BYTE *)&bits, 4, 0))
		return 11;
	if (NCryptSignHash(key, &padding, hash, 32, signature, 256, &size, BCRYPT_PAD_PKCS1) != NTE_BAD_KEY_STATE)
		return 12;
	if (NCryptSetProperty(key, L"Raven note", (BYTE *)L"kept", 10, NCRYPT_PERSIST_FLAG) || NCryptFinalizeKey(key, NCRYPT_SILENT_FLAG))
		return 13;
	if (NCryptSignHash(key, &padding, hash, 32, signature, 256, &size, BCRYPT_PAD_PKCS1 | NCRYPT_SILENT_FLAG) || size != 128)
		return 14;
	NCryptFreeObject(key);
	if (NCryptCreatePersistedKey(provider, &key, NCRYPT_RSA_ALGORITHM, L"raven TEST/key", 0, 0) != NTE_EXISTS)
		return 15;
	if (NCryptOpenKey(provider, &opened, name, 0, 0) || NCryptVerifySignature(opened, &padding, hash, 32, signature, 128, BCRYPT_PAD_PKCS1))
		return 16;
	hash[0] = 9;
	if (NCryptVerifySignature(opened, &padding, hash, 32, signature, 128, BCRYPT_PAD_PKCS1) != NTE_BAD_SIGNATURE)
		return 17;
	if (NCryptGetProperty(opened, L"Raven note", (BYTE *)text, sizeof text, &size, 0) || size != 10 || lstrcmpW(text, L"kept"))
		return 18;
	if (NCryptGetProperty(opened, NCRYPT_NAME_PROPERTY, (BYTE *)text, sizeof text, &size, 0) || lstrcmpW(text, name))
		return 19;
	if (NCryptExportKey(opened, 0, BCRYPT_RSAPRIVATE_BLOB, NULL, blob, sizeof blob, &size, 0) != NTE_NOT_SUPPORTED)
		return 20;
	while (!NCryptEnumKeys(provider, NULL, &listed, &state, 0)) {
		found += !lstrcmpW(listed->pszName, name) && listed->dwLegacyKeySpec == AT_SIGNATURE;
		NCryptFreeBuffer(listed);
	}
	NCryptFreeBuffer(state);
	if (found != 1)
		return 21;
	if (NCryptDeleteKey(opened, 0) || NCryptOpenKey(provider, &key, name, 0, 0) != NTE_BAD_KEYSET)
		return 22;
	return 0;
}
