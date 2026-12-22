/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven key storage component: the files that keep named keys, in the folder where Windows has them. The private half is sealed for the
 * user, or for the machine when the key is the machine's. */
#include "storage.h"

#define FILE_MAGIC 0x314b4e52

struct header {
	DWORD magic, bits, policy, usage, spec, machine, sealed_size, properties;
	WCHAR algorithm[ALGORITHM_LENGTH], curve[ALGORITHM_LENGTH], mode[ALGORITHM_LENGTH], name[NAME_LENGTH];
};

struct saved_property {
	DWORD flags, size;
	WCHAR name[PROPERTY_LENGTH];
};

BOOL key_folder(BOOL machine, WCHAR path[MAX_PATH])
{
	static const WCHAR *const parts[] = {L"\\Microsoft", L"\\Crypto", L"\\Keys"};
	const DWORD length = GetEnvironmentVariableW(machine ? L"ALLUSERSPROFILE" : L"APPDATA", path, MAX_PATH);
	if (!length || length > MAX_PATH - 80)
		return FALSE;
	for (DWORD index = 0; index < ARRAYSIZE(parts); ++index) {
		lstrcatW(path, parts[index]);
		if (!CreateDirectoryW(path, NULL) && GetLastError() != ERROR_ALREADY_EXISTS)
			return FALSE;
	}
	return TRUE;
}

/* The file is called after a digest of the name, which itself may hold any character and is the same in capitals. */
BOOL key_file(const WCHAR *name, BOOL machine, WCHAR path[MAX_PATH], const WCHAR **leaf)
{
	WCHAR lower[NAME_LENGTH];
	BYTE digest[20];
	BCRYPT_ALG_HANDLE sha;
	NTSTATUS status;
	const int length = LCMapStringW(LOCALE_INVARIANT, LCMAP_LOWERCASE, name, -1, lower, NAME_LENGTH);
	WCHAR *end;
	if (!length || !key_folder(machine, path) || BCryptOpenAlgorithmProvider(&sha, BCRYPT_SHA1_ALGORITHM, NULL, 0))
		return FALSE;
	status = BCryptHash(sha, NULL, 0, (BYTE *)lower, length * sizeof(WCHAR), digest, sizeof digest);
	BCryptCloseAlgorithmProvider(sha, 0);
	if (status)
		return FALSE;
	end = path + lstrlenW(path);
	*end++ = '\\';
	if (leaf)
		*leaf = end;
	for (DWORD index = 0; index < sizeof digest; ++index) {
		*end++ = L"0123456789abcdef"[digest[index] >> 4];
		*end++ = L"0123456789abcdef"[digest[index] & 15];
	}
	*end = 0;
	return TRUE;
}

BOOL key_exists(const WCHAR *name, BOOL machine)
{
	WCHAR path[MAX_PATH];
	return key_file(name, machine, path, NULL) && GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES;
}

static BOOL put(HANDLE file, const void *data, DWORD size)
{
	DWORD written;
	return WriteFile(file, data, size, &written, NULL) && written == size;
}

static BOOL is_kept(const struct property *property)
{
	return (property->flags & (NCRYPT_PERSIST_FLAG | NCRYPT_PERSIST_ONLY_FLAG)) != 0;
}

SECURITY_STATUS save_key(struct key *key)
{
	WCHAR path[MAX_PATH], fresh[MAX_PATH];
	struct header *header;
	DATA_BLOB plain, sealed = {0};
	HANDLE file;
	BOOL good;
	SECURITY_STATUS status = copy_blob(key, key->algorithm->private_blob, &plain.pbData, &plain.cbData);
	if (status != ERROR_SUCCESS)
		return status;
	good = CryptProtectData(&plain, NULL, NULL, NULL, NULL, CRYPTPROTECT_UI_FORBIDDEN | (key->machine ? CRYPTPROTECT_LOCAL_MACHINE : 0), &sealed);
	SecureZeroMemory(plain.pbData, plain.cbData);
	give_back(plain.pbData);
	header = good && key_file(key->name, key->machine, path, NULL) ? take(sizeof *header) : NULL;
	if (!header) {
		LocalFree(sealed.pbData);
		return NTE_INTERNAL_ERROR;
	}
	header->magic = FILE_MAGIC;
	header->bits = key->bits;
	header->policy = key->policy;
	header->usage = key->usage;
	header->spec = key->spec;
	header->machine = key->machine;
	header->sealed_size = sealed.cbData;
	lstrcpyW(header->algorithm, key->algorithm->name);
	lstrcpyW(header->curve, key->curve);
	lstrcpyW(header->mode, key->mode);
	lstrcpyW(header->name, key->name);
	for (const struct property *property = key->properties; property; property = property->next)
		header->properties += is_kept(property);
	/* A key that is written again stays whole until the new file is there. */
	lstrcpyW(fresh, path);
	lstrcatW(fresh, L".new");
	file = CreateFileW(fresh, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
	good = file != INVALID_HANDLE_VALUE && put(file, header, sizeof *header) && put(file, sealed.pbData, sealed.cbData);
	for (const struct property *property = key->properties; good && property; property = property->next) {
		struct saved_property saved = {property->flags, property->size};
		if (!is_kept(property))
			continue;
		lstrcpyW(saved.name, property->name);
		good = put(file, &saved, sizeof saved) && put(file, property->data, property->size);
	}
	if (file != INVALID_HANDLE_VALUE)
		CloseHandle(file);
	good = good && MoveFileExW(fresh, path, MOVEFILE_REPLACE_EXISTING);
	if (!good)
		DeleteFileW(fresh);
	LocalFree(sealed.pbData);
	give_back(header);
	key->saved = good;
	return good ? ERROR_SUCCESS : NTE_PERM;
}

static BYTE *whole_file(const WCHAR *path, DWORD *size)
{
	const HANDLE file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL);
	BYTE *data = NULL;
	DWORD got;
	if (file == INVALID_HANDLE_VALUE)
		return NULL;
	*size = GetFileSize(file, NULL);
	if (*size >= sizeof(struct header) && *size < 0x1000000 && (data = take(*size)) && (!ReadFile(file, data, *size, &got, NULL) || got != *size)) {
		give_back(data);
		data = NULL;
	}
	CloseHandle(file);
	return data;
}

static SECURITY_STATUS restore(struct key *key, const struct header *header, const BYTE *at, const BYTE *end)
{
	DATA_BLOB sealed = {header->sealed_size, (BYTE *)at}, plain;
	SECURITY_STATUS status;
	if (header->sealed_size > (DWORD)(end - at))
		return NTE_BAD_KEYSET;
	if (!CryptUnprotectData(&sealed, NULL, NULL, NULL, NULL, CRYPTPROTECT_UI_FORBIDDEN, &plain))
		return NTE_BAD_KEYSET;
	key->bits = header->bits;
	key->policy = header->policy;
	key->usage = header->usage;
	key->spec = header->spec;
	memcpy(key->curve, header->curve, sizeof key->curve);
	memcpy(key->mode, header->mode, sizeof key->mode);
	status = load_blob(key, key->algorithm->private_blob, plain.pbData, plain.cbData);
	SecureZeroMemory(plain.pbData, plain.cbData);
	LocalFree(plain.pbData);
	at += header->sealed_size;
	for (DWORD index = 0; status == ERROR_SUCCESS && index < header->properties; ++index) {
		struct saved_property saved;
		if ((SIZE_T)(end - at) < sizeof saved)
			return NTE_BAD_KEYSET;
		memcpy(&saved, at, sizeof saved);
		at += sizeof saved;
		saved.name[PROPERTY_LENGTH - 1] = 0;
		if (saved.size > (DWORD)(end - at))
			return NTE_BAD_KEYSET;
		status = set_custom_property(key, saved.name, at, saved.size, saved.flags);
		at += saved.size;
	}
	key->secret = key->ready = key->saved = status == ERROR_SUCCESS;
	return status;
}

SECURITY_STATUS open_saved_key(NCRYPT_PROV_HANDLE provider, const WCHAR *path, struct key **out)
{
	DWORD size;
	BYTE *file = whole_file(path, &size);
	struct header *header = (struct header *)file;
	const struct algorithm *algorithm;
	SECURITY_STATUS status = NTE_BAD_KEYSET;
	if (!file)
		return NTE_BAD_KEYSET;
	/* Whatever the file holds, its names end. */
	header->algorithm[ALGORITHM_LENGTH - 1] = header->curve[ALGORITHM_LENGTH - 1] = header->mode[ALGORITHM_LENGTH - 1] = header->name[NAME_LENGTH - 1] = 0;
	algorithm = header->magic == FILE_MAGIC ? find_algorithm(header->algorithm) : NULL;
	if (algorithm) {
		*out = new_key(provider, algorithm, header->name, header->machine ? NCRYPT_MACHINE_KEY_FLAG : 0);
		status = *out ? restore(*out, header, file + sizeof *header, file + size) : NTE_NO_MEMORY;
		if (*out && status != ERROR_SUCCESS)
			free_key(*out);
	}
	give_back(file);
	return status;
}
