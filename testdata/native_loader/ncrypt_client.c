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

static int try_files(NCRYPT_PROV_HANDLE provider)
{
	struct {
		int iterations;
		ULONG salt_size;
		BYTE salt[8];
	} pbe = {1000, 8, {1, 2, 3, 4, 5, 6, 7, 8}};
	NCryptBuffer parts[2] = {{10, NCRYPTBUFFER_PKCS_SECRET, L"open"}, {sizeof pbe, NCRYPTBUFFER_PKCS_ALG_PARAM, &pbe}};
	NCryptBufferDesc list = {NCRYPTBUFFER_VERSION, 2, parts};
	NCRYPT_KEY_HANDLE key, copy;
	BYTE plain[5] = {5, 4, 3, 2, 1}, sealed[128], back[128];
	DWORD bits = 1024, policy = NCRYPT_ALLOW_EXPORT_FLAG, size, other;
	if (NCryptCreatePersistedKey(provider, &key, NCRYPT_RSA_ALGORITHM, NULL, 0, 0) || NCryptSetProperty(key, NCRYPT_LENGTH_PROPERTY, (BYTE *)&bits, 4, 0) || NCryptFinalizeKey(key, 0))
		return 30;
	if (NCryptExportKey(key, 0, NCRYPT_PKCS8_PRIVATE_KEY_BLOB, &list, blob, sizeof blob, &size, 0) != NTE_NOT_SUPPORTED)
		return 31;
	if (NCryptSetProperty(key, NCRYPT_EXPORT_POLICY_PROPERTY, (BYTE *)&policy, 4, 0) || NCryptExportKey(key, 0, NCRYPT_PKCS8_PRIVATE_KEY_BLOB, &list, blob, sizeof blob, &size, 0))
		return 32;
	if (NCryptExportKey(key, 0, NCRYPT_PKCS8_PRIVATE_KEY_BLOB, NULL, again, sizeof again, &other, 0) != NTE_NOT_SUPPORTED)
		return 33;
	if (NCryptImportKey(provider, 0, NCRYPT_PKCS8_PRIVATE_KEY_BLOB, NULL, &copy, blob, size, 0) == ERROR_SUCCESS)
		return 34;
	if (NCryptImportKey(provider, 0, NCRYPT_PKCS8_PRIVATE_KEY_BLOB, &list, &copy, blob, size, 0))
		return 35;
	if (NCryptEncrypt(key, plain, 5, NULL, sealed, 128, &size, NCRYPT_PAD_PKCS1_FLAG) || size != 128 || NCryptDecrypt(copy, sealed, 128, NULL, back, 128, &size, NCRYPT_PAD_PKCS1_FLAG) || size != 5 || !same(plain, back, 5))
		return 36;
	/* The blobs of CryptoAPI and of any algorithm give the same key back. */
	policy = NCRYPT_ALLOW_PLAINTEXT_EXPORT_FLAG;
	if (NCryptSetProperty(copy, NCRYPT_EXPORT_POLICY_PROPERTY, (BYTE *)&policy, 4, 0) || NCryptExportKey(copy, 0, LEGACY_RSAPRIVATE_BLOB, NULL, blob, sizeof blob, &size, 0) || blob[0] != 7)
		return 37;
	NCryptFreeObject(copy);
	if (NCryptImportKey(provider, 0, LEGACY_RSAPRIVATE_BLOB, NULL, &copy, blob, size, 0) || NCryptExportKey(copy, 0, BCRYPT_PUBLIC_KEY_BLOB, NULL, blob, sizeof blob, &size, 0) ||
		NCryptExportKey(key, 0, BCRYPT_RSAPUBLIC_BLOB, NULL, again, sizeof again, &other, 0) || size != other || !same(blob, again, size))
		return 38;
	NCryptFreeObject(copy);
	return NCryptFreeObject(key) ? 39 : 0;
}

static int try_agreement(NCRYPT_PROV_HANDLE provider)
{
	NCRYPT_KEY_HANDLE own, other, theirs;
	NCRYPT_SECRET_HANDLE secret;
	BYTE first[32], second[32];
	WCHAR group[16];
	DWORD size;
	if (NCryptCreatePersistedKey(provider, &own, NCRYPT_ECDH_P256_ALGORITHM, NULL, 0, 0) || NCryptFinalizeKey(own, 0) || NCryptCreatePersistedKey(provider, &other, NCRYPT_ECDH_P256_ALGORITHM, NULL, 0, 0) ||
		NCryptFinalizeKey(other, 0))
		return 40;
	if (NCryptExportKey(other, 0, BCRYPT_ECCPUBLIC_BLOB, NULL, blob, sizeof blob, &size, 0) || size != 72 || NCryptImportKey(provider, 0, BCRYPT_ECCPUBLIC_BLOB, NULL, &theirs, blob, size, 0))
		return 41;
	if (NCryptGetProperty(theirs, NCRYPT_ALGORITHM_GROUP_PROPERTY, (BYTE *)group, sizeof group, &size, 0) || lstrcmpW(group, L"ECDH"))
		return 42;
	if (NCryptSecretAgreement(own, theirs, &secret, 0) || NCryptDeriveKey(secret, BCRYPT_KDF_HASH, NULL, first, 20, &size, 0) || size != 20)
		return 43;
	NCryptFreeObject(secret);
	if (NCryptSecretAgreement(theirs, own, &secret, 0) != NTE_NO_KEY)
		return 44;
	if (NCryptSecretAgreement(other, own, &secret, 0) || NCryptDeriveKey(secret, BCRYPT_KDF_HASH, NULL, second, 20, &size, 0) || !same(first, second, 20))
		return 45;
	NCryptFreeObject(secret);
	NCryptFreeObject(theirs);
	NCryptFreeObject(other);
	return NCryptFreeObject(own) ? 46 : 0;
}

static int try_secret(void)
{
	static const BYTE data[] = "a secret";
	void *descriptor, *found;
	BYTE *sealed, *plain;
	ULONG size, plain_size;
	if (NCryptCreateProtectionDescriptor(L"LOCAL=user", 0, &descriptor) || NCryptProtectSecret(descriptor, 0, data, sizeof data, NULL, NULL, &sealed, &size))
		return 50;
	NCryptCloseProtectionDescriptor(descriptor);
	if (NCryptUnprotectSecret(&found, 0, sealed, size, NULL, NULL, &plain, &plain_size) || plain_size != sizeof data || !same(plain, data, sizeof data))
		return 51;
	LocalFree(plain);
	sealed[0] ^= 1;
	if (NCryptUnprotectSecret(NULL, 0, sealed, size, NULL, NULL, &plain, &plain_size) != NTE_BAD_DATA)
		return 52;
	LocalFree(sealed);
	return NCryptCloseProtectionDescriptor(found) ? 53 : 0;
}

int raven_entry(void)
{
	NCRYPT_PROV_HANDLE provider;
	NCryptAlgorithmName *algorithms;
	DWORD count, kind;
	int failed;
	if (GetProcAddress(GetModuleHandleW(L"ncrypt.dll"), "BCryptGenRandom") != GetProcAddress(LoadLibraryW(L"bcrypt.dll"), "BCryptGenRandom"))
		return 6;
	if (NCryptOpenStorageProvider(&provider, MS_KEY_STORAGE_PROVIDER, 0) || NCryptIsKeyHandle(provider) || NCryptIsKeyHandle(0x1004) || NCryptFreeObject(0x1004) != NTE_INVALID_HANDLE)
		return 1;
	if (NCryptIsAlgSupported(provider, NCRYPT_RSA_ALGORITHM, 0) || NCryptIsAlgSupported(provider, L"none", 0) != NTE_NOT_SUPPORTED)
		return 2;
	if (NCryptEnumAlgorithms(provider, NCRYPT_SIGNATURE_OPERATION, &count, &algorithms, 0) || count < 4 || NCryptFreeBuffer(algorithms))
		return 3;
	if (NCryptGetProperty(provider, NCRYPT_IMPL_TYPE_PROPERTY, (BYTE *)&kind, 4, &count, 0) || kind != NCRYPT_IMPL_SOFTWARE_FLAG)
		return 4;
	if ((failed = try_named(provider)) || (failed = try_files(provider)) || (failed = try_agreement(provider)) || (failed = try_secret()))
		return failed;
	return NCryptFreeObject(provider) ? 5 : 0;
}
