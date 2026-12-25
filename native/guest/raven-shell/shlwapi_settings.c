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

/* The user's value, then the machine's, then what the caller holds for one. */
static LONG read_value(const SettingsKey *key, const void *name, BOOL wide, DWORD *type, void *data, DWORD *size, BOOL no_user, const void *fallback, DWORD fallback_size)
{
	const HKEY sides[] = {no_user ? NULL : key->user, key->machine};
	const DWORD room = size ? *size : 0;
	LONG status = ERROR_FILE_NOT_FOUND;
	for (int side = 0; side < 2 && status && status != ERROR_MORE_DATA; ++side)
		if (sides[side]) {
			if (size)
				*size = room;
			status = wide ? RegQueryValueExW(sides[side], name, NULL, type, data, size) : RegQueryValueExA(sides[side], name, NULL, type, data, size);
		}
	if (status && status != ERROR_MORE_DATA && fallback && fallback_size && data && size) {
		if (room < fallback_size) {
			*size = fallback_size;
			return ERROR_MORE_DATA;
		}
		memmove(data, fallback, fallback_size);
		*size = fallback_size;
		status = ERROR_SUCCESS;
	}
	return status;
}

LONG WINAPI SHRegQueryUSValueW(HUSKEY key, LPCWSTR name, LPDWORD type, void *data, LPDWORD size, BOOL no_user, void *fallback, DWORD fallback_size)
{
	return key ? read_value(key, name, TRUE, type, data, size, no_user, fallback, fallback_size) : ERROR_INVALID_PARAMETER;
}

LONG WINAPI SHRegQueryUSValueA(HUSKEY key, LPCSTR name, LPDWORD type, void *data, LPDWORD size, BOOL no_user, void *fallback, DWORD fallback_size)
{
	return key ? read_value(key, name, FALSE, type, data, size, no_user, fallback, fallback_size) : ERROR_INVALID_PARAMETER;
}

/* A side is written when it is forced, or when it is wanted and has no such value yet. */
static LONG write_value(SettingsKey *key, const void *name, BOOL wide, DWORD type, const void *data, DWORD size, DWORD flags)
{
	const struct { HKEY root, *side; DWORD wanted, forced; } sides[] = {{HKEY_CURRENT_USER, &key->user, SHREGSET_HKCU, SHREGSET_FORCE_HKCU},
		{HKEY_LOCAL_MACHINE, &key->machine, SHREGSET_HKLM, SHREGSET_FORCE_HKLM}};
	LONG status = ERROR_SUCCESS;
	for (int at = 0; at < 2 && !status; ++at) {
		if (!(flags & (sides[at].wanted | sides[at].forced)))
			continue;
		if (!(flags & sides[at].forced) && *sides[at].side &&
			!(wide ? RegQueryValueExW(*sides[at].side, name, NULL, NULL, NULL, NULL) : RegQueryValueExA(*sides[at].side, name, NULL, NULL, NULL, NULL)))
			continue;
		HKEY open;
		if ((status = open_side(sides[at].root, key->path, KEY_SET_VALUE, TRUE, &open)))
			break;
		status = wide ? RegSetValueExW(open, name, 0, type, data, size) : RegSetValueExA(open, name, 0, type, data, size);
		RegCloseKey(open);
		if (!*sides[at].side)
			open_side(sides[at].root, key->path, KEY_READ, FALSE, sides[at].side);
	}
	return status;
}

LONG WINAPI SHRegWriteUSValueW(HUSKEY key, LPCWSTR name, DWORD type, const void *data, DWORD size, DWORD flags)
{
	return key ? write_value(key, name, TRUE, type, data, size, flags) : ERROR_INVALID_PARAMETER;
}

LONG WINAPI SHRegWriteUSValueA(HUSKEY key, LPCSTR name, DWORD type, const void *data, DWORD size, DWORD flags)
{
	return key ? write_value(key, name, FALSE, type, data, size, flags) : ERROR_INVALID_PARAMETER;
}

/* By default what the user has goes, or what the machine has when the user has none. */
static LONG remove_from(SettingsKey *key, const WCHAR *name, SHREGDEL_FLAGS flags, LONG (*remove)(HKEY, const WCHAR *))
{
	LONG status = ERROR_FILE_NOT_FOUND;
	if ((flags == SHREGDEL_DEFAULT || flags & SHREGDEL_HKCU) && key->user && (status = remove(key->user, name)) != ERROR_FILE_NOT_FOUND &&
		(status || flags == SHREGDEL_DEFAULT))
		return status;
	if ((flags == SHREGDEL_DEFAULT || flags & SHREGDEL_HKLM) && key->machine) {
		const LONG other = remove(key->machine, name);
		status = status && other ? other : ERROR_SUCCESS;
	}
	return status;
}

static LONG remove_value(HKEY key, const WCHAR *name) { return RegDeleteValueW(key, name); }

static LONG remove_empty(HKEY parent, const WCHAR *name)
{
	HKEY key;
	DWORD keys = 0;
	LONG status = RegOpenKeyExW(parent, name, 0, KEY_READ, &key);
	if (status)
		return status;
	status = RegQueryInfoKeyW(key, NULL, NULL, NULL, &keys, NULL, NULL, NULL, NULL, NULL, NULL, NULL);
	RegCloseKey(key);
	return status ? status : keys ? ERROR_KEY_HAS_CHILDREN : RegDeleteKeyW(parent, name);
}

LONG WINAPI SHRegDeleteUSValueW(HUSKEY key, LPCWSTR name, SHREGDEL_FLAGS flags)
{
	return key ? remove_from(key, name, flags, remove_value) : ERROR_INVALID_PARAMETER;
}

LONG WINAPI SHRegDeleteEmptyUSKeyW(HUSKEY key, LPCWSTR name, SHREGDEL_FLAGS flags)
{
	return key && name ? remove_from(key, name, flags, remove_empty) : ERROR_INVALID_PARAMETER;
}

LONG WINAPI SHRegDeleteUSValueA(HUSKEY key, LPCSTR name, SHREGDEL_FLAGS flags)
{
	WCHAR text[MAX_PATH];
	SHAnsiToUnicode(name, text, MAX_PATH);
	return SHRegDeleteUSValueW(key, text, flags);
}

LONG WINAPI SHRegDeleteEmptyUSKeyA(HUSKEY key, LPCSTR name, SHREGDEL_FLAGS flags)
{
	WCHAR text[MAX_PATH];
	SHAnsiToUnicode(name, text, MAX_PATH);
	return SHRegDeleteEmptyUSKeyW(key, text, flags);
}

LONG WINAPI SHRegOpenUSKeyA(LPCSTR path, REGSAM access, HUSKEY parent, PHUSKEY out, BOOL no_user)
{
	WCHAR text[MAX_PATH] = L"";
	SHAnsiToUnicode(path, text, MAX_PATH);
	return SHRegOpenUSKeyW(text, access, parent, out, no_user);
}

LONG WINAPI SHRegCreateUSKeyA(LPCSTR path, REGSAM access, HUSKEY parent, PHUSKEY out, DWORD flags)
{
	WCHAR text[MAX_PATH] = L"";
	SHAnsiToUnicode(path, text, MAX_PATH);
	return SHRegCreateUSKeyW(text, access, parent, out, flags);
}

/* The side a listing goes over: by default the user's when there is one. */
static HKEY listed(const SettingsKey *key, SHREGENUM_FLAGS flags)
{
	if (!key)
		return NULL;
	if (flags == SHREGENUM_HKLM)
		return key->machine;
	return flags == SHREGENUM_HKCU || key->user ? key->user : key->machine;
}

LONG WINAPI SHRegEnumUSKeyW(HUSKEY key, DWORD index, LPWSTR name, LPDWORD room, SHREGENUM_FLAGS flags)
{
	const HKEY side = listed(key, flags);
	return side ? RegEnumKeyExW(side, index, name, room, NULL, NULL, NULL, NULL) : ERROR_INVALID_PARAMETER;
}

LONG WINAPI SHRegEnumUSKeyA(HUSKEY key, DWORD index, LPSTR name, LPDWORD room, SHREGENUM_FLAGS flags)
{
	const HKEY side = listed(key, flags);
	return side ? RegEnumKeyExA(side, index, name, room, NULL, NULL, NULL, NULL) : ERROR_INVALID_PARAMETER;
}

LONG WINAPI SHRegEnumUSValueW(HUSKEY key, DWORD index, LPWSTR name, LPDWORD room, LPDWORD type, void *data, LPDWORD size, SHREGENUM_FLAGS flags)
{
	const HKEY side = listed(key, flags);
	return side ? RegEnumValueW(side, index, name, room, NULL, type, data, size) : ERROR_INVALID_PARAMETER;
}

LONG WINAPI SHRegEnumUSValueA(HUSKEY key, DWORD index, LPSTR name, LPDWORD room, LPDWORD type, void *data, LPDWORD size, SHREGENUM_FLAGS flags)
{
	const HKEY side = listed(key, flags);
	return side ? RegEnumValueA(side, index, name, room, NULL, type, data, size) : ERROR_INVALID_PARAMETER;
}

LONG WINAPI SHRegQueryInfoUSKeyW(HUSKEY key, LPDWORD keys, LPDWORD longest_key, LPDWORD values, LPDWORD longest_value, SHREGENUM_FLAGS flags)
{
	const HKEY side = listed(key, flags);
	return side ? RegQueryInfoKeyW(side, NULL, NULL, NULL, keys, longest_key, NULL, values, longest_value, NULL, NULL, NULL) : ERROR_INVALID_PARAMETER;
}

LONG WINAPI SHRegQueryInfoUSKeyA(HUSKEY key, LPDWORD keys, LPDWORD longest_key, LPDWORD values, LPDWORD longest_value, SHREGENUM_FLAGS flags)
{
	const HKEY side = listed(key, flags);
	return side ? RegQueryInfoKeyA(side, NULL, NULL, NULL, keys, longest_key, NULL, values, longest_value, NULL, NULL, NULL) : ERROR_INVALID_PARAMETER;
}

/* ---- the registry ---- */

HKEY WINAPI SHRegDuplicateHKey(HKEY key)
{
	HKEY copy = NULL;
	RegOpenKeyExW(key, NULL, 0, MAXIMUM_ALLOWED, &copy);
	return copy;
}

int WINAPI SHRegGetIntW(HKEY key, LPCWSTR name, int fallback)
{
	WCHAR text[32];
	DWORD type, size = sizeof text - sizeof *text;
	if (RegQueryValueExW(key, name, NULL, &type, (BYTE *)text, &size))
		return fallback;
	if (type == REG_DWORD && size == sizeof(DWORD))
		return *(const int *)text;
	if (type != REG_SZ)
		return fallback;
	text[size / sizeof *text] = 0;
	return StrToIntW(text);
}

DWORD WINAPI SHDeleteOrphanKeyW(HKEY parent, LPCWSTR name)
{
	HKEY key;
	DWORD keys = 0, values = 0;
	LONG status = RegOpenKeyExW(parent, name, 0, KEY_READ, &key);
	if (status)
		return status;
	status = RegQueryInfoKeyW(key, NULL, NULL, NULL, &keys, NULL, NULL, &values, NULL, NULL, NULL, NULL);
	RegCloseKey(key);
	return status || keys || values ? status : RegDeleteKeyW(parent, name);
}

DWORD WINAPI SHDeleteOrphanKeyA(HKEY parent, LPCSTR name)
{
	WCHAR text[MAX_PATH] = L"";
	SHAnsiToUnicode(name, text, MAX_PATH);
	return SHDeleteOrphanKeyW(parent, text);
}

DWORD WINAPI SHRegGetPathA(HKEY key, LPCSTR subkey, LPCSTR name, LPSTR path, DWORD flags)
{
	DWORD size = MAX_PATH;
	return RegGetValueA(key, subkey, name, RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ, NULL, path, &size);
}

DWORD WINAPI SHRegSetPathA(HKEY key, LPCSTR subkey, LPCSTR name, LPCSTR path, DWORD flags)
{
	char shorter[MAX_PATH];
	if (!path)
		return ERROR_INVALID_PARAMETER;
	const BOOL changed = PathUnExpandEnvStringsA(path, shorter, MAX_PATH);
	return RegSetKeyValueA(key, subkey, name, changed ? REG_EXPAND_SZ : REG_SZ, changed ? shorter : path, lstrlenA(changed ? shorter : path) + 1);
}

HRESULT WINAPI SHRegGetValueFromHKCUHKLM(PCWSTR subkey, PCWSTR name, DWORD flags, DWORD *type, void *data, DWORD *size)
{
	const DWORD room = size ? *size : 0;
	LONG status = RegGetValueW(HKEY_CURRENT_USER, subkey, name, flags, type, data, size);
	if (status && status != ERROR_MORE_DATA) {
		if (size)
			*size = room;
		status = RegGetValueW(HKEY_LOCAL_MACHINE, subkey, name, flags, type, data, size);
	}
	return HRESULT_FROM_WIN32(status);
}

/* ---- the user's choices ---- */

HRESULT WINAPI GetAcceptLanguagesW(LPWSTR out, DWORD *room)
{
	WCHAR text[256];
	DWORD size = sizeof text;
	if (!out || !room || !*room)
		return E_FAIL;
	if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Internet Explorer\\International", L"AcceptLanguage", RRF_RT_REG_SZ, NULL, text, &size)) {
		if (!LCIDToLocaleName(GetUserDefaultLCID(), text, ARRAYSIZE(text), 0))
			return E_FAIL;
		CharLowerW(text);
	}
	if ((DWORD)lstrlenW(text) >= *room) {
		lstrcpynW(out, text, *room);
		return E_NOT_SUFFICIENT_BUFFER;
	}
	lstrcpyW(out, text);
	*room = lstrlenW(text);
	return S_OK;
}
