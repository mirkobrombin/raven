/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven shell component: shlwapi's settings that a user has of their own and the machine has for all, and small calls on the registry. */
#include "items.h"

/* ---- keys of the user and the machine ---- */

/* One key in both places. Each side is open or NULL; the relative keys are what a subkey is found under. */
typedef struct {
	HKEY user, machine;
	WCHAR path[MAX_PATH]; /* from the root, for what is made later */
} SettingsKey;

static LONG open_side(HKEY root, const WCHAR *path, REGSAM access, BOOL make, HKEY *out)
{
	*out = NULL;
	return make ? RegCreateKeyExW(root, path, 0, NULL, 0, access, NULL, out, NULL) : RegOpenKeyExW(root, path, 0, access, out);
}

static SettingsKey *new_key(const WCHAR *path, const SettingsKey *parent)
{
	SettingsKey *const key = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof *key);
	if (!key)
		return NULL;
	if (parent)
		lstrcpynW(key->path, parent->path, MAX_PATH);
	if (parent && path && *path)
		PathAppendW(key->path, path);
	else if (path)
		lstrcpynW(key->path, path, MAX_PATH);
	return key;
}

LONG WINAPI SHRegOpenUSKeyW(LPCWSTR path, REGSAM access, HUSKEY parent, PHUSKEY out, BOOL no_user)
{
	SettingsKey *key;
	LONG machine, user = ERROR_FILE_NOT_FOUND;
	if (!out)
		return ERROR_INVALID_PARAMETER;
	*out = NULL;
	if (!(key = new_key(path, parent)))
		return ERROR_NOT_ENOUGH_MEMORY;
	machine = open_side(HKEY_LOCAL_MACHINE, key->path, access, FALSE, &key->machine);
	if (machine == ERROR_ACCESS_DENIED)
		machine = open_side(HKEY_LOCAL_MACHINE, key->path, KEY_READ, FALSE, &key->machine);
	if (!no_user)
		user = open_side(HKEY_CURRENT_USER, key->path, access, FALSE, &key->user);
	if (machine && user) {
		HeapFree(GetProcessHeap(), 0, key);
		return no_user ? machine : user;
	}
	*out = key;
	return ERROR_SUCCESS;
}

LONG WINAPI SHRegCreateUSKeyW(LPCWSTR path, REGSAM access, HUSKEY parent, PHUSKEY out, DWORD flags)
{
	SettingsKey *key;
	LONG status = ERROR_SUCCESS;
	if (!out)
		return ERROR_INVALID_PARAMETER;
	*out = NULL;
	if (!(flags & (SHREGSET_FORCE_HKCU | SHREGSET_FORCE_HKLM)))
		return flags & (SHREGSET_HKCU | SHREGSET_HKLM) ? SHRegOpenUSKeyW(path, access, parent, out, FALSE) : ERROR_SUCCESS;
	if (!(key = new_key(path, parent)))
		return ERROR_NOT_ENOUGH_MEMORY;
	if (flags & SHREGSET_FORCE_HKCU)
		status = open_side(HKEY_CURRENT_USER, key->path, access, TRUE, &key->user);
	else
		open_side(HKEY_CURRENT_USER, key->path, access, FALSE, &key->user);
	if (!status && flags & SHREGSET_FORCE_HKLM)
		status = open_side(HKEY_LOCAL_MACHINE, key->path, access, TRUE, &key->machine);
	else if (!status)
		open_side(HKEY_LOCAL_MACHINE, key->path, KEY_READ, FALSE, &key->machine);
	if (status)
		SHRegCloseUSKey(key);
	else
		*out = key;
	return status;
}

LONG WINAPI SHRegCloseUSKey(HUSKEY handle)
{
	SettingsKey *const key = handle;
	if (!key)
		return ERROR_INVALID_PARAMETER;
	if (key->user)
		RegCloseKey(key->user);
	if (key->machine)
		RegCloseKey(key->machine);
	HeapFree(GetProcessHeap(), 0, key);
	return ERROR_SUCCESS;
}
