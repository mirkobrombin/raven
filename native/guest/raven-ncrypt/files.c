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
	return property->flags & (NCRYPT_PERSIST_FLAG | NCRYPT_PERSIST_ONLY_FLAG);
}
