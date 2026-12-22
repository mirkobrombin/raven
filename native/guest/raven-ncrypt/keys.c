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

SECURITY_STATUS WINAPI NCryptOpenKey(NCRYPT_PROV_HANDLE provider, NCRYPT_KEY_HANDLE *out, LPCWSTR name, DWORD spec, DWORD flags)
{
	WCHAR path[MAX_PATH];
	struct key *key;
	SECURITY_STATUS status;
	if (!is_provider(provider))
		return NTE_INVALID_HANDLE;
	if (!out || !name || !*name)
		return NTE_INVALID_PARAMETER;
	if (!key_file(name, flags & NCRYPT_MACHINE_KEY_FLAG, path, NULL) || GetFileAttributesW(path) == INVALID_FILE_ATTRIBUTES)
		return NTE_BAD_KEYSET;
	status = open_saved_key(provider, path, &key);
	if (status == ERROR_SUCCESS)
		*out = (NCRYPT_KEY_HANDLE)key;
	return status;
}

/* The handle goes with the key. */
SECURITY_STATUS WINAPI NCryptDeleteKey(NCRYPT_KEY_HANDLE handle, DWORD flags)
{
	struct key *key = key_of(handle);
	WCHAR path[MAX_PATH];
	if (!key)
		return NTE_INVALID_HANDLE;
	if (key->saved && key_file(key->name, key->machine, path, NULL) && !DeleteFileW(path) && GetLastError() != ERROR_FILE_NOT_FOUND)
		return NTE_PERM;
	free_key(key);
	return ERROR_SUCCESS;
}

BOOL WINAPI NCryptIsKeyHandle(NCRYPT_KEY_HANDLE handle)
{
	return key_of(handle) != NULL;
}

/* Finds the names again on every call, so a key that comes or goes in between does no harm; the state is how many there were. */
SECURITY_STATUS WINAPI NCryptEnumKeys(NCRYPT_PROV_HANDLE provider, LPCWSTR scope, NCryptKeyName **out, PVOID *state, DWORD flags)
{
	WCHAR folder[MAX_PATH], path[MAX_PATH];
	WIN32_FIND_DATAW found;
	HANDLE search;
	DWORD *seen, index = 0;
	SECURITY_STATUS status = NTE_NO_MORE_ITEMS;
	if (!is_provider(provider))
		return NTE_INVALID_HANDLE;
	if (!out || !state)
		return NTE_INVALID_PARAMETER;
	if (!*state && !(*state = take(sizeof *seen)))
		return NTE_NO_MEMORY;
	seen = *state;
	if (!key_folder(flags & NCRYPT_MACHINE_KEY_FLAG, folder))
		return NTE_NO_MORE_ITEMS;
	lstrcpyW(path, folder);
	lstrcatW(path, L"\\*");
	search = FindFirstFileW(path, &found);
	if (search == INVALID_HANDLE_VALUE)
		return NTE_NO_MORE_ITEMS;
	do {
		struct key *key;
		NCryptKeyName *name;
		if (found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY || index++ < *seen || lstrlenW(found.cFileName) != 40)
			continue;
		*seen = index;
		lstrcpyW(path, folder);
		lstrcatW(path, L"\\");
		lstrcatW(path, found.cFileName);
		if (open_saved_key(provider, path, &key) != ERROR_SUCCESS)
			continue;
		name = take(sizeof *name + (lstrlenW(key->name) + 1) * sizeof(WCHAR));
		if (name) {
			name->pszName = (WCHAR *)(name + 1);
			lstrcpyW(name->pszName, key->name);
			name->pszAlgid = (WCHAR *)key->algorithm->name;
			name->dwLegacyKeySpec = key->spec;
			name->dwFlags = key->machine ? NCRYPT_MACHINE_KEY_FLAG : 0;
			*out = name;
		}
		free_key(key);
		status = name ? ERROR_SUCCESS : NTE_NO_MEMORY;
		break;
	} while (FindNextFileW(search, &found));
	FindClose(search);
	return status;
}

static const NCryptBuffer *parameter(const NCryptBufferDesc *list, DWORD type)
{
	for (DWORD index = 0; list && index < list->cBuffers; ++index)
		if (list->pBuffers[index].BufferType == type)
			return &list->pBuffers[index];
	return NULL;
}

/* The algorithm a blob is of, by its first letters: "RSA1", "ECS1" and "ECK1" with the curve's number, "ECDP" and "ECKP" for a named
 * curve, "DHPB"; whether it has the private half shows there too. */
static const struct algorithm *blob_algorithm(const BYTE *blob, DWORD size, BOOL *secret)
{
	const char last = size >= 8 ? (char)blob[3] : 0;
	if (size < 8)
		return NULL;
	if (blob[0] == 'R' && blob[1] == 'S' && blob[2] == 'A') {
		*secret = last != '1';
		return find_algorithm(L"RSA");
	}
	if (blob[0] == 'D' && blob[1] == 'H' && blob[2] == 'P') {
		*secret = last == 'V';
		return find_algorithm(L"DH");
	}
	if (blob[0] != 'E' || blob[1] != 'C')
		return NULL;
	*secret = last == 'V' || last == '2' || last == '4' || last == '6';
	if (last == 'P' || last == 'V')
		return find_algorithm(blob[2] == 'K' ? L"ECDH" : L"ECDSA");
	if (blob[2] == 'S')
		return find_algorithm(last <= '2' ? L"ECDSA_P256" : last <= '4' ? L"ECDSA_P384" : L"ECDSA_P521");
	return find_algorithm(last <= '2' ? L"ECDH_P256" : last <= '4' ? L"ECDH_P384" : L"ECDH_P521");
}

static SECURITY_STATUS import_file(NCRYPT_PROV_HANDLE provider, const NCryptBufferDesc *list, const WCHAR *name, BYTE *data, DWORD size, DWORD flags, struct key **out)
{
	const NCryptBuffer *password = parameter(list, NCRYPTBUFFER_PKCS_SECRET);
	BCRYPT_KEY_HANDLE handle;
	WCHAR text[ALGORITHM_LENGTH];
	DWORD got;
	NTSTATUS status = RavenReadKeyFile(data, size, password ? password->pvBuffer : NULL, password ? password->cbBuffer : 0, &handle);
	if (status)
		return security_status(status);
	status = BCryptGetProperty(handle, L"AlgorithmName", (BYTE *)text, sizeof text, &got, 0);
	*out = status ? NULL : new_key(provider, find_algorithm(text), name, flags);
	if (!*out) {
		BCryptDestroyKey(handle);
		return status ? security_status(status) : NTE_NO_MEMORY;
	}
	(*out)->handle = handle;
	(*out)->secret = TRUE;
	if (chooses_curve((*out)->algorithm))
		BCryptGetProperty(handle, L"ECCCurveName", (BYTE *)(*out)->curve, sizeof (*out)->curve, &got, 0);
	measure(*out);
	return ERROR_SUCCESS;
}

static SECURITY_STATUS import_blob(NCRYPT_PROV_HANDLE provider, const WCHAR *type, const NCryptBufferDesc *list, const WCHAR *name, BYTE *data, DWORD size, DWORD flags, struct key **out)
{
	const NCryptBuffer *curve = parameter(list, NCRYPTBUFFER_ECC_CURVE_NAME);
	const struct algorithm *algorithm;
	BOOL secret = FALSE;
	SECURITY_STATUS status;
	if (!lstrcmpW(type, NCRYPT_CIPHER_KEY_BLOB)) {
		/* The name of the algorithm and the secret follow the header. */
		const NCRYPT_KEY_BLOB_HEADER *header = (const NCRYPT_KEY_BLOB_HEADER *)data;
		BCRYPT_KEY_DATA_BLOB_HEADER *plain;
		if (size < sizeof *header || header->dwMagic != NCRYPT_CIPHER_KEY_BLOB_MAGIC || header->cbSize < sizeof *header || header->cbAlgName > size || header->cbKeyData > 64 ||
			header->cbSize > size || header->cbSize + header->cbAlgName + header->cbKeyData > size)
			return NTE_BAD_DATA;
		algorithm = find_algorithm((const WCHAR *)(data + header->cbSize));
		if (!algorithm || algorithm->operations != NCRYPT_CIPHER_OPERATION)
			return NTE_NOT_SUPPORTED;
		*out = new_key(provider, algorithm, name, flags);
		plain = *out ? take(sizeof *plain + header->cbKeyData) : NULL;
		if (!plain) {
			if (*out)
				free_key(*out);
			return NTE_NO_MEMORY;
		}
		plain->dwMagic = BCRYPT_KEY_DATA_BLOB_MAGIC;
		plain->dwVersion = BCRYPT_KEY_DATA_BLOB_VERSION1;
		plain->cbKeyData = header->cbKeyData;
		memcpy(plain + 1, data + header->cbSize + header->cbAlgName, header->cbKeyData);
		status = load_blob(*out, BCRYPT_KEY_DATA_BLOB, (BYTE *)plain, sizeof *plain + header->cbKeyData);
		SecureZeroMemory(plain, sizeof *plain + header->cbKeyData);
		give_back(plain);
		secret = TRUE;
	} else {
		if (!lstrcmpW(type, LEGACY_RSAPUBLIC_BLOB) || !lstrcmpW(type, LEGACY_RSAPRIVATE_BLOB)) {
			algorithm = find_algorithm(L"RSA");
			secret = !lstrcmpW(type, LEGACY_RSAPRIVATE_BLOB);
		} else {
			algorithm = blob_algorithm(data, size, &secret);
		}
		if (!algorithm)
			return NTE_NOT_SUPPORTED;
		*out = new_key(provider, algorithm, name, flags);
		if (!*out)
			return NTE_NO_MEMORY;
		if (curve && curve->pvBuffer)
			lstrcpynW((*out)->curve, curve->pvBuffer, min(ALGORITHM_LENGTH, curve->cbBuffer / sizeof(WCHAR) + 1));
		status = load_blob(*out, type, data, size);
	}
	(*out)->secret = secret;
	if (status != ERROR_SUCCESS)
		free_key(*out);
	return status;
}

SECURITY_STATUS WINAPI NCryptImportKey(NCRYPT_PROV_HANDLE provider, NCRYPT_KEY_HANDLE wrapping, LPCWSTR type, NCryptBufferDesc *list, NCRYPT_KEY_HANDLE *out, PBYTE data, DWORD size, DWORD flags)
{
	const NCryptBuffer *named = parameter(list, NCRYPTBUFFER_PKCS_KEY_NAME);
	const WCHAR *name = named ? named->pvBuffer : NULL;
	struct key *key;
	SECURITY_STATUS status;
	if (!is_provider(provider))
		return NTE_INVALID_HANDLE;
	if (!type || !out || !data)
		return NTE_INVALID_PARAMETER;
	if (wrapping)
		return NTE_NOT_SUPPORTED;
	if (name && !(flags & NCRYPT_OVERWRITE_KEY_FLAG) && key_exists(name, flags & NCRYPT_MACHINE_KEY_FLAG))
		return NTE_EXISTS;
	if (!lstrcmpW(type, NCRYPT_PKCS8_PRIVATE_KEY_BLOB))
		status = import_file(provider, list, name, data, size, flags, &key);
	else
		status = import_blob(provider, type, list, name, data, size, flags, &key);
	if (status != ERROR_SUCCESS)
		return status;
	if (!(flags & NCRYPT_DO_NOT_FINALIZE_FLAG)) {
		/* Only a key with its private half is worth keeping. */
		if (key->name[0] && key->secret)
			status = save_key(key);
		key->ready = status == ERROR_SUCCESS;
	}
	if (status == ERROR_SUCCESS)
		*out = (NCRYPT_KEY_HANDLE)key;
	else
		free_key(key);
	return status;
}

static BOOL ends_with_private(const WCHAR *type)
{
	return !lstrcmpW(type, BCRYPT_PRIVATE_KEY_BLOB) || !lstrcmpW(type, L"RSAPRIVATEBLOB") || !lstrcmpW(type, L"RSAFULLPRIVATEBLOB") || !lstrcmpW(type, L"ECCPRIVATEBLOB") ||
		!lstrcmpW(type, L"DHPRIVATEBLOB") || !lstrcmpW(type, LEGACY_RSAPRIVATE_BLOB);
}

static SECURITY_STATUS export_cipher(const struct key *key, BYTE *out, DWORD room, DWORD *needed)
{
	BYTE *plain, *blob;
	DWORD size;
	const DWORD name = (lstrlenW(key->algorithm->name) + 1) * sizeof(WCHAR), start = sizeof(BCRYPT_KEY_DATA_BLOB_HEADER);
	NCRYPT_KEY_BLOB_HEADER header = {sizeof header, NCRYPT_CIPHER_KEY_BLOB_MAGIC, name, key->bits / 8};
	SECURITY_STATUS status = copy_blob(key, BCRYPT_KEY_DATA_BLOB, &plain, &size);
	if (status != ERROR_SUCCESS)
		return status;
	header.cbKeyData = size - start;
	blob = take(sizeof header + name + header.cbKeyData);
	if (blob) {
		memcpy(blob, &header, sizeof header);
		memcpy(blob + sizeof header, key->algorithm->name, name);
		memcpy(blob + sizeof header + name, plain + start, header.cbKeyData);
		status = give(blob, sizeof header + name + header.cbKeyData, out, room, needed);
		SecureZeroMemory(blob, sizeof header + name + header.cbKeyData);
	}
	SecureZeroMemory(plain, size);
	give_back(plain);
	give_back(blob);
	return blob ? status : NTE_NO_MEMORY;
}

SECURITY_STATUS WINAPI NCryptExportKey(NCRYPT_KEY_HANDLE handle, NCRYPT_KEY_HANDLE wrapping, LPCWSTR type, NCryptBufferDesc *list, PBYTE out, DWORD room, DWORD *needed, DWORD flags)
{
	const struct key *key = key_of(handle);
	const NCryptBuffer *password = parameter(list, NCRYPTBUFFER_PKCS_SECRET), *sealing = parameter(list, NCRYPTBUFFER_PKCS_ALG_PARAM);
	DWORD size = 0;
	NTSTATUS status;
	if (!key)
		return NTE_INVALID_HANDLE;
	if (!type || !needed)
		return NTE_INVALID_PARAMETER;
	if (!key->ready)
		return NTE_BAD_KEY_STATE;
	if (wrapping)
		return NTE_NOT_SUPPORTED;
	if (!lstrcmpW(type, NCRYPT_PKCS8_PRIVATE_KEY_BLOB)) {
		/* A sealed file may leave where the bare key may not. */
		const DWORD allowed = NCRYPT_ALLOW_PLAINTEXT_EXPORT_FLAG | (password ? NCRYPT_ALLOW_EXPORT_FLAG : 0);
		const CRYPT_PKCS12_PBE_PARAMS *pbe = sealing && sealing->cbBuffer >= sizeof *pbe ? sealing->pvBuffer : NULL;
		if (!key->secret || !(key->policy & allowed))
			return NTE_NOT_SUPPORTED;
		if (pbe && pbe->cbSalt > sealing->cbBuffer - sizeof *pbe)
			return NTE_INVALID_PARAMETER;
		status = RavenWriteKeyFile(key->handle, password ? password->pvBuffer : NULL, password ? password->cbBuffer : 0, pbe ? pbe->iIterations : 2048, pbe && pbe->cbSalt ? (const BYTE *)(pbe + 1) : NULL,
			pbe ? pbe->cbSalt : 0, out, room, &size);
		*needed = size;
		return security_status(status);
	}
	if (is_cipher(key))
		return lstrcmpW(type, NCRYPT_CIPHER_KEY_BLOB) || !(key->policy & NCRYPT_ALLOW_PLAINTEXT_EXPORT_FLAG) ? NTE_NOT_SUPPORTED : export_cipher(key, out, room, needed);
	if (ends_with_private(type) && (!key->secret || !(key->policy & NCRYPT_ALLOW_PLAINTEXT_EXPORT_FLAG)))
		return NTE_NOT_SUPPORTED;
	status = BCryptExportKey(key->handle, NULL, type, out, room, &size, 0);
	*needed = size;
	return security_status(status);
}

/* A key of CryptoAPI becomes one of these when its provider lets it out. */
SECURITY_STATUS WINAPI NCryptTranslateHandle(NCRYPT_PROV_HANDLE *provider_out, NCRYPT_KEY_HANDLE *out, HCRYPTPROV legacy, HCRYPTKEY legacy_key, DWORD spec, DWORD flags)
{
	HCRYPTKEY pair = legacy_key;
	NCRYPT_PROV_HANDLE provider;
	BYTE *blob = NULL;
	DWORD size = 0;
	SECURITY_STATUS status;
	if (!out || (!legacy && !legacy_key))
		return NTE_INVALID_PARAMETER;
	if (!legacy_key && !CryptGetUserKey(legacy, spec ? spec : AT_KEYEXCHANGE, &pair))
		return GetLastError();
	if (CryptExportKey(pair, 0, PRIVATEKEYBLOB, 0, NULL, &size) && (blob = take(size)) && CryptExportKey(pair, 0, PRIVATEKEYBLOB, 0, blob, &size))
		status = NCryptOpenStorageProvider(&provider, NULL, 0);
	else
		status = blob || !size ? (SECURITY_STATUS)GetLastError() : NTE_NO_MEMORY;
	if (status == ERROR_SUCCESS) {
		status = NCryptImportKey(provider, 0, LEGACY_RSAPRIVATE_BLOB, NULL, out, blob, size, 0);
		if (status == ERROR_SUCCESS && provider_out)
			*provider_out = provider;
		else if (status != ERROR_SUCCESS)
			NCryptFreeObject(provider);
	}
	if (blob)
		SecureZeroMemory(blob, size);
	give_back(blob);
	if (!legacy_key)
		CryptDestroyKey(pair);
	return status;
}

/* The key when it is finished and has what the work takes. */
static SECURITY_STATUS usable(NCRYPT_KEY_HANDLE handle, BOOL secret, struct key **key)
{
	*key = key_of(handle);
	return !*key ? NTE_INVALID_HANDLE : !(*key)->ready ? NTE_BAD_KEY_STATE : secret && !(*key)->secret ? NTE_NO_KEY : ERROR_SUCCESS;
}

static SECURITY_STATUS transform(NCRYPT_KEY_HANDLE handle, BYTE *in, DWORD in_size, void *padding, BYTE *out, DWORD room, DWORD *needed, DWORD flags, BOOL encrypt)
{
	struct key *key;
	const NCRYPT_CIPHER_PADDING_INFO *cipher = flags & NCRYPT_PAD_CIPHER_FLAG ? padding : NULL;
	SECURITY_STATUS status = usable(handle, !encrypt, &key);
	BYTE *iv = NULL;
	DWORD iv_size = 0, size = 0;
	NTSTATUS done;
	if (status != ERROR_SUCCESS)
		return status;
	if (is_cipher(key)) {
		padding = NULL;
		flags = 0;
		if (cipher) {
			iv = cipher->pbIV;
			iv_size = cipher->cbIV;
			flags = cipher->dwFlags & NCRYPT_CIPHER_BLOCK_PADDING_FLAG ? BCRYPT_BLOCK_PADDING : 0;
			if (cipher->dwFlags & NCRYPT_CIPHER_OTHER_PADDING_FLAG)
				padding = cipher->pbOtherInfo;
		}
	} else {
		flags &= PADDINGS;
	}
	done = encrypt ? BCryptEncrypt(key->handle, in, in_size, padding, iv, iv_size, out, room, &size, flags) : BCryptDecrypt(key->handle, in, in_size, padding, iv, iv_size, out, room, &size, flags);
	if (needed)
		*needed = size;
	return security_status(done);
}

SECURITY_STATUS WINAPI NCryptEncrypt(NCRYPT_KEY_HANDLE key, PBYTE in, DWORD in_size, VOID *padding, PBYTE out, DWORD room, DWORD *needed, DWORD flags)
{
	return transform(key, in, in_size, padding, out, room, needed, flags, TRUE);
}

SECURITY_STATUS WINAPI NCryptDecrypt(NCRYPT_KEY_HANDLE key, PBYTE in, DWORD in_size, VOID *padding, PBYTE out, DWORD room, DWORD *needed, DWORD flags)
{
	return transform(key, in, in_size, padding, out, room, needed, flags, FALSE);
}

SECURITY_STATUS WINAPI NCryptSignHash(NCRYPT_KEY_HANDLE handle, VOID *padding, PBYTE hash, DWORD hash_size, PBYTE out, DWORD room, DWORD *needed, DWORD flags)
{
	struct key *key;
	DWORD size = 0;
	NTSTATUS signed_status;
	SECURITY_STATUS status = usable(handle, TRUE, &key);
	if (status != ERROR_SUCCESS)
		return status;
	if (!(key->algorithm->operations & NCRYPT_SIGNATURE_OPERATION))
		return NTE_NOT_SUPPORTED;
	signed_status = BCryptSignHash(key->handle, padding, hash, hash_size, out, room, &size, flags & PADDINGS);
	if (needed)
		*needed = size;
	return security_status(signed_status);
}

SECURITY_STATUS WINAPI NCryptVerifySignature(NCRYPT_KEY_HANDLE handle, VOID *padding, PBYTE hash, DWORD hash_size, PBYTE signature, DWORD size, DWORD flags)
{
	struct key *key;
	SECURITY_STATUS status = usable(handle, FALSE, &key);
	if (status != ERROR_SUCCESS)
		return status;
	if (!(key->algorithm->operations & NCRYPT_SIGNATURE_OPERATION))
		return NTE_NOT_SUPPORTED;
	return security_status(BCryptVerifySignature(key->handle, padding, hash, hash_size, signature, size, flags & PADDINGS));
}

SECURITY_STATUS WINAPI NCryptSecretAgreement(NCRYPT_KEY_HANDLE own, NCRYPT_KEY_HANDLE other, NCRYPT_SECRET_HANDLE *out, DWORD flags)
{
	struct key *ours, *theirs;
	struct secret *secret;
	SECURITY_STATUS status = usable(own, TRUE, &ours);
	if (status == ERROR_SUCCESS)
		status = usable(other, FALSE, &theirs);
	if (status != ERROR_SUCCESS)
		return status;
	if (!out)
		return NTE_INVALID_PARAMETER;
	if (!(ours->algorithm->operations & theirs->algorithm->operations & NCRYPT_SECRET_AGREEMENT_OPERATION))
		return NTE_NOT_SUPPORTED;
	secret = take(sizeof *secret);
	if (!secret)
		return NTE_NO_MEMORY;
	secret->magic = SECRET_MAGIC;
	status = security_status(BCryptSecretAgreement(ours->handle, theirs->handle, &secret->handle, 0));
	if (status == ERROR_SUCCESS)
		*out = (NCRYPT_SECRET_HANDLE)secret;
	else
		give_back(secret);
	return status;
}

SECURITY_STATUS WINAPI NCryptDeriveKey(NCRYPT_SECRET_HANDLE handle, LPCWSTR derivation, NCryptBufferDesc *list, PBYTE out, DWORD room, DWORD *needed, ULONG flags)
{
	const struct secret *secret = (const struct secret *)handle;
	DWORD size = 0;
	NTSTATUS status;
	if (!secret || secret->magic != SECRET_MAGIC)
		return NTE_INVALID_HANDLE;
	status = BCryptDeriveKey(secret->handle, derivation, list, out, room, &size, flags & KDF_USE_SECRET_AS_HMAC_KEY_FLAG);
	if (needed)
		*needed = size;
	return security_status(status);
}
