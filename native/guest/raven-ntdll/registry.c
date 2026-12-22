/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven ntdll component: the registry by the paths drivers and services use, relative to the places those keep their settings. */
#include "ntdll_private.h"

#define RELATIVE_HANDLE 0x40000000

/* The places a path may be relative to, in the order of RTL_REGISTRY_ABSOLUTE and the ones after it. */
static const WCHAR *const places[] = {L"", L"SYSTEM\\CurrentControlSet\\Services\\", L"SYSTEM\\CurrentControlSet\\Control\\",
	L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\", L"HARDWARE\\DeviceMap\\", NULL};

static NTSTATUS key_status(LONG error)
{
	return error ? status_of((DWORD)error) : STATUS_SUCCESS;
}

/* An absolute native path as a root and the rest under it. */
static HKEY root_of(const WCHAR **path)
{
	static const WCHAR machine[] = L"\\Registry\\Machine", users[] = L"\\Registry\\User";
	const BOOL local = CompareStringOrdinal(*path, ARRAYSIZE(machine) - 1, machine, -1, TRUE) == CSTR_EQUAL;
	if (!local && CompareStringOrdinal(*path, ARRAYSIZE(users) - 1, users, -1, TRUE) != CSTR_EQUAL)
		return NULL;
	*path += (local ? ARRAYSIZE(machine) : ARRAYSIZE(users)) - 1;
	while (**path == '\\')
		++*path;
	return local ? HKEY_LOCAL_MACHINE : HKEY_USERS;
}

static NTSTATUS open_place(ULONG relative, const WCHAR *path, REGSAM access, BOOL create, HKEY *key)
{
	WCHAR *whole = NULL;
	HKEY root = HKEY_LOCAL_MACHINE;
	*key = NULL;
	if (relative & RELATIVE_HANDLE) {
		*key = (HKEY)path;
		return STATUS_SUCCESS;
	}
	relative &= 0xff;
	if (relative >= ARRAYSIZE(places) || !path)
		return STATUS_INVALID_PARAMETER;
	if (!places[relative]) {
		root = HKEY_CURRENT_USER;
	} else if (!relative) {
		if (!(root = root_of(&path)))
			return STATUS_OBJECT_PATH_SYNTAX_BAD;
	} else {
		if (!(whole = allocate((lstrlenW(places[relative]) + lstrlenW(path) + 1) * sizeof(WCHAR))))
			return STATUS_NO_MEMORY;
		lstrcpyW(whole, places[relative]);
		lstrcatW(whole, path);
		path = whole;
	}
	const LONG error = create ? RegCreateKeyExW(root, path, 0, NULL, 0, access, NULL, key, NULL) : RegOpenKeyExW(root, path, 0, access, key);
	release(whole);
	return key_status(error);
}

static void close_place(ULONG relative, HKEY key)
{
	if (!(relative & RELATIVE_HANDLE) && key)
		RegCloseKey(key);
}

NATIVE(NTSTATUS) RtlCheckRegistryKey(ULONG relative, const WCHAR *path)
{
	HKEY key;
	const NTSTATUS status = open_place(relative, path, KEY_READ, FALSE, &key);
	if (NT_SUCCESS(status))
		close_place(relative, key);
	return status;
}

NATIVE(NTSTATUS) RtlCreateRegistryKey(ULONG relative, const WCHAR *path)
{
	HKEY key;
	const NTSTATUS status = open_place(relative, path, KEY_WRITE, TRUE, &key);
	if (NT_SUCCESS(status))
		close_place(relative, key);
	return status;
}

NATIVE(NTSTATUS) RtlWriteRegistryValue(ULONG relative, const WCHAR *path, const WCHAR *name, ULONG type, const void *data, ULONG size)
{
	HKEY key;
	NTSTATUS status = open_place(relative, path, KEY_SET_VALUE, TRUE, &key);
	if (NT_SUCCESS(status)) {
		status = key_status(RegSetValueExW(key, name, 0, type, data, size));
		close_place(relative, key);
	}
	return status;
}
