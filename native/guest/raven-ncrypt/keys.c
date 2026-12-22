/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven key storage component: keys from their making or import to their deletion, and what they do. */
#include "storage.h"

/* The paddings the primitives know; the other flags are for the storage alone. */
#define PADDINGS 0xf

struct key *key_of(NCRYPT_HANDLE handle)
{
	return handle && ((struct key *)handle)->magic == KEY_MAGIC ? (struct key *)handle : NULL;
}

struct key *new_key(NCRYPT_PROV_HANDLE provider, const struct algorithm *algorithm, const WCHAR *name, DWORD flags)
{
	struct key *key = take(sizeof *key);
	if (!key)
		return NULL;
	key->magic = KEY_MAGIC;
	key->provider = provider;
	key->algorithm = algorithm;
	key->bits = algorithm->usual;
	key->usage = algorithm->operations & NCRYPT_SECRET_AGREEMENT_OPERATION ? NCRYPT_ALLOW_KEY_AGREEMENT_FLAG : algorithm->operations == NCRYPT_SIGNATURE_OPERATION ? NCRYPT_ALLOW_SIGNING_FLAG :
		algorithm->operations == NCRYPT_CIPHER_OPERATION ? NCRYPT_ALLOW_DECRYPT_FLAG : NCRYPT_ALLOW_DECRYPT_FLAG | NCRYPT_ALLOW_SIGNING_FLAG;
	key->machine = !!(flags & NCRYPT_MACHINE_KEY_FLAG);
	if (name)
		lstrcpynW(key->name, name, NAME_LENGTH);
	lstrcpyW(key->mode, BCRYPT_CHAIN_MODE_CBC);
	return key;
}

void free_key(struct key *key)
{
	if (key->handle)
		BCryptDestroyKey(key->handle);
	while (key->properties) {
		struct property *next = key->properties->next;
		give_back(key->properties);
		key->properties = next;
	}
	key->magic = 0;
	give_back(key);
}

static BOOL is_cipher(const struct key *key)
{
	return key->algorithm->operations == NCRYPT_CIPHER_OPERATION;
}

static BOOL chooses_curve(const struct algorithm *algorithm)
{
	return !lstrcmpW(algorithm->name, L"ECDH") || !lstrcmpW(algorithm->name, L"ECDSA");
}

SECURITY_STATUS open_algorithm(const struct key *key, BCRYPT_ALG_HANDLE *handle)
{
	NTSTATUS status = BCryptOpenAlgorithmProvider(handle, key->algorithm->name, NULL, 0);
	if (!status && key->curve[0] && chooses_curve(key->algorithm)) {
		status = BCryptSetProperty(*handle, L"ECCCurveName", (BYTE *)key->curve, (lstrlenW(key->curve) + 1) * sizeof(WCHAR), 0);
		if (status)
			BCryptCloseAlgorithmProvider(*handle, 0);
	}
	return security_status(status);
}

static void measure(struct key *key)
{
	DWORD bits, size;
	if (!BCryptGetProperty(key->handle, L"KeyLength", (BYTE *)&bits, sizeof bits, &size, 0))
		key->bits = bits;
}

SECURITY_STATUS load_blob(struct key *key, const WCHAR *type, BYTE *blob, DWORD size)
{
	BCRYPT_ALG_HANDLE algorithm;
	NTSTATUS status;
	SECURITY_STATUS opened = open_algorithm(key, &algorithm);
	if (opened != ERROR_SUCCESS)
		return opened;
	if (is_cipher(key))
		status = BCryptImportKey(algorithm, NULL, type, &key->handle, NULL, 0, blob, size, 0);
	else
		status = BCryptImportKeyPair(algorithm, NULL, type, &key->handle, blob, size, 0);
	BCryptCloseAlgorithmProvider(algorithm, 0);
	if (!status && is_cipher(key))
		status = BCryptSetProperty(key->handle, BCRYPT_CHAINING_MODE, (BYTE *)key->mode, (lstrlenW(key->mode) + 1) * sizeof(WCHAR), 0);
	if (!status)
		measure(key);
	return security_status(status);
}

SECURITY_STATUS copy_blob(const struct key *key, const WCHAR *type, BYTE **blob, DWORD *size)
{
	NTSTATUS status = BCryptExportKey(key->handle, NULL, type, NULL, 0, size, 0);
	if (status)
		return security_status(status);
	*blob = take(*size);
	if (!*blob)
		return NTE_NO_MEMORY;
	status = BCryptExportKey(key->handle, NULL, type, *blob, *size, size, 0);
	if (status)
		give_back(*blob);
	return security_status(status);
}

SECURITY_STATUS WINAPI NCryptCreatePersistedKey(NCRYPT_PROV_HANDLE provider, NCRYPT_KEY_HANDLE *out, LPCWSTR algorithm_name, LPCWSTR name, DWORD spec, DWORD flags)
{
	const struct algorithm *algorithm = find_algorithm(algorithm_name);
	struct key *key;
	if (!is_provider(provider))
		return NTE_INVALID_HANDLE;
	if (!out || !algorithm_name || (name && lstrlenW(name) >= NAME_LENGTH))
		return NTE_INVALID_PARAMETER;
	if (!algorithm)
		return NTE_NOT_SUPPORTED;
	if (name && !(flags & NCRYPT_OVERWRITE_KEY_FLAG) && key_exists(name, flags & NCRYPT_MACHINE_KEY_FLAG))
		return NTE_EXISTS;
	key = new_key(provider, algorithm, name, flags);
	if (!key)
		return NTE_NO_MEMORY;
	key->spec = spec;
	*out = (NCRYPT_KEY_HANDLE)key;
	return ERROR_SUCCESS;
}

static SECURITY_STATUS make(struct key *key)
{
	BCRYPT_ALG_HANDLE algorithm;
	SECURITY_STATUS status;
	NTSTATUS made;
	if (chooses_curve(key->algorithm) && !key->curve[0])
		return NTE_INVALID_PARAMETER;
	status = open_algorithm(key, &algorithm);
	if (status != ERROR_SUCCESS)
		return status;
	if (is_cipher(key)) {
		BYTE secret[32];
		made = BCryptGenRandom(NULL, secret, key->bits / 8, BCRYPT_USE_SYSTEM_PREFERRED_RNG);
		if (!made)
			made = BCryptGenerateSymmetricKey(algorithm, &key->handle, NULL, 0, secret, key->bits / 8, 0);
		SecureZeroMemory(secret, sizeof secret);
		if (!made)
			made = BCryptSetProperty(key->handle, BCRYPT_CHAINING_MODE, (BYTE *)key->mode, (lstrlenW(key->mode) + 1) * sizeof(WCHAR), 0);
	} else {
		made = BCryptGenerateKeyPair(algorithm, &key->handle, key->bits, 0);
		if (!made)
			made = BCryptFinalizeKeyPair(key->handle, 0);
	}
	BCryptCloseAlgorithmProvider(algorithm, 0);
	if (!made) {
		key->secret = TRUE;
		measure(key);
	} else if (key->handle) {
		BCryptDestroyKey(key->handle);
		key->handle = NULL;
	}
	return security_status(made);
}

SECURITY_STATUS WINAPI NCryptFinalizeKey(NCRYPT_KEY_HANDLE handle, DWORD flags)
{
	struct key *key = key_of(handle);
	SECURITY_STATUS status = ERROR_SUCCESS;
	if (!key)
		return NTE_INVALID_HANDLE;
	if (key->ready)
		return NTE_BAD_KEY_STATE;
	/* An import that was left open has its key already. */
	if (!key->handle)
		status = make(key);
	if (status == ERROR_SUCCESS && key->name[0])
		status = save_key(key);
	key->ready = status == ERROR_SUCCESS;
	return status;
}
