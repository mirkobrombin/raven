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

NATIVE(NTSTATUS) RtlDeleteRegistryValue(ULONG relative, const WCHAR *path, const WCHAR *name)
{
	HKEY key;
	NTSTATUS status = open_place(relative, path, KEY_SET_VALUE, FALSE, &key);
	if (NT_SUCCESS(status)) {
		status = key_status(RegDeleteValueW(key, name));
		close_place(relative, key);
	}
	return status;
}

NATIVE(NTSTATUS) RtlOpenCurrentUser(ACCESS_MASK access, HANDLE *key)
{
	return key_status(RegOpenKeyExW(HKEY_CURRENT_USER, NULL, 0, access, (HKEY *)key));
}

typedef NTSTATUS (NTAPI *query_routine)(const WCHAR *name, ULONG type, void *data, ULONG size, void *context, void *entry_context);

typedef struct {
	query_routine QueryRoutine;
	ULONG Flags;
	const WCHAR *Name;
	void *EntryContext;
	ULONG DefaultType;
	void *DefaultData;
	ULONG DefaultLength;
} RTL_QUERY_REGISTRY_TABLE;

#define QUERY_SUBKEY 0x01
#define QUERY_TOPKEY 0x02
#define QUERY_REQUIRED 0x04
#define QUERY_NOVALUE 0x08
#define QUERY_NOEXPAND 0x10
#define QUERY_DIRECT 0x20
#define QUERY_DELETE 0x40

/* A value straight into the caller's memory: strings into a counted string, small numbers as they are, others behind their size and type. */
static NTSTATUS store_direct(const RTL_QUERY_REGISTRY_TABLE *entry, ULONG type, const void *data, ULONG size)
{
	if (type == REG_SZ || type == REG_EXPAND_SZ || type == REG_MULTI_SZ) {
		UNICODE_STRING *text = entry->EntryContext;
		if (!text->Buffer) {
			if (!(text->Buffer = allocate(size + sizeof(WCHAR))))
				return STATUS_NO_MEMORY;
			text->MaximumLength = (USHORT)size;
		} else if (size > text->MaximumLength) {
			return STATUS_BUFFER_TOO_SMALL;
		}
		CopyMemory(text->Buffer, data, size);
		text->Length = (USHORT)(size >= sizeof(WCHAR) ? size - sizeof(WCHAR) : 0);
		return STATUS_SUCCESS;
	}
	if (size <= sizeof(ULONG)) {
		CopyMemory(entry->EntryContext, data, size);
		return STATUS_SUCCESS;
	}
	LONG *words = entry->EntryContext;
	if (*words < 0) {
		if ((ULONG)-*words < size)
			return STATUS_BUFFER_TOO_SMALL;
		CopyMemory(words, data, size);
		return STATUS_SUCCESS;
	}
	if ((ULONG)*words < size + 2 * sizeof(ULONG))
		return STATUS_BUFFER_TOO_SMALL;
	words[0] = (LONG)size;
	words[1] = (LONG)type;
	CopyMemory(words + 2, data, size);
	return STATUS_SUCCESS;
}

/* Hands one value on: a list of strings goes one string at a time and an expandable one expanded, unless the entry says otherwise. */
static NTSTATUS hand_on(const RTL_QUERY_REGISTRY_TABLE *entry, const WCHAR *name, ULONG type, BYTE *data, ULONG size, void *context, WCHAR *environment)
{
	WCHAR *expanded = NULL;
	NTSTATUS status = STATUS_SUCCESS;
	if (type == REG_EXPAND_SZ && !(entry->Flags & QUERY_NOEXPAND)) {
		SIZE_T needed = 0;
		const SIZE_T length = lstrlenW((WCHAR *)data);
		RtlExpandEnvironmentStrings(environment, (WCHAR *)data, length, NULL, 0, &needed);
		if (!(expanded = allocate(needed * sizeof(WCHAR))))
			return STATUS_NO_MEMORY;
		RtlExpandEnvironmentStrings(environment, (WCHAR *)data, length, expanded, needed, &needed);
		data = (BYTE *)expanded;
		size = (ULONG)(needed * sizeof(WCHAR));
		type = REG_SZ;
	}
	if (entry->Flags & QUERY_DIRECT) {
		status = store_direct(entry, type, data, size);
	} else if (type == REG_MULTI_SZ && !(entry->Flags & QUERY_NOEXPAND)) {
		for (WCHAR *text = (WCHAR *)data; *text && NT_SUCCESS(status); text += lstrlenW(text) + 1)
			status = entry->QueryRoutine(name, REG_SZ, text, (lstrlenW(text) + 1) * sizeof(WCHAR), context, entry->EntryContext);
	} else {
		status = entry->QueryRoutine(name, type, data, size, context, entry->EntryContext);
	}
	release(expanded);
	return status == STATUS_BUFFER_TOO_SMALL && !(entry->Flags & QUERY_DIRECT) ? STATUS_SUCCESS : status;
}

static NTSTATUS default_value(const RTL_QUERY_REGISTRY_TABLE *entry, void *context, WCHAR *environment)
{
	const ULONG type = entry->DefaultType & 0xff;
	ULONG size = entry->DefaultLength;
	if (type == REG_NONE)
		return entry->Flags & QUERY_REQUIRED ? STATUS_OBJECT_NAME_NOT_FOUND : STATUS_SUCCESS;
	if (!size && (type == REG_SZ || type == REG_EXPAND_SZ))
		size = (lstrlenW(entry->DefaultData) + 1) * sizeof(WCHAR);
	return hand_on(entry, entry->Name, type, entry->DefaultData, size, context, environment);
}

static NTSTATUS named_value(HKEY key, const RTL_QUERY_REGISTRY_TABLE *entry, void *context, WCHAR *environment)
{
	DWORD type, size = 0;
	if (RegQueryValueExW(key, entry->Name, NULL, &type, NULL, &size))
		return default_value(entry, context, environment);
	/* Two characters more end a string, or a list, that was stored without its end. */
	BYTE *data = allocate(size + 2 * sizeof(WCHAR));
	if (!data)
		return STATUS_NO_MEMORY;
	NTSTATUS status = key_status(RegQueryValueExW(key, entry->Name, NULL, &type, data, &size));
	if (NT_SUCCESS(status))
		status = hand_on(entry, entry->Name, type, data, size, context, environment);
	if (NT_SUCCESS(status) && (entry->Flags & QUERY_DELETE))
		RegDeleteValueW(key, entry->Name);
	release(data);
	return status;
}

static NTSTATUS every_value(HKEY key, const RTL_QUERY_REGISTRY_TABLE *entry, void *context, WCHAR *environment)
{
	DWORD longest = 0, largest = 0, index = 0;
	NTSTATUS status = key_status(RegQueryInfoKeyW(key, NULL, NULL, NULL, NULL, NULL, NULL, NULL, &longest, &largest, NULL, NULL));
	WCHAR *name = allocate((longest + 1) * sizeof(WCHAR));
	BYTE *data = allocate(largest + 2 * sizeof(WCHAR));
	if (!name || !data)
		status = STATUS_NO_MEMORY;
	while (NT_SUCCESS(status)) {
		DWORD length = longest + 1, size = largest, type;
		ZeroMemory(data, largest + 2 * sizeof(WCHAR));
		if (RegEnumValueW(key, index++, name, &length, NULL, &type, data, &size))
			break;
		status = hand_on(entry, name, type, data, size, context, environment);
	}
	release(name);
	release(data);
	return NT_SUCCESS(status) && index == 1 && (entry->Flags & QUERY_REQUIRED) ? STATUS_OBJECT_NAME_NOT_FOUND : status;
}

/* The table's entries in turn, each for one value, all values, a key below or a call without a value, until one of them fails. */
NATIVE(NTSTATUS) RtlQueryRegistryValues(ULONG relative, const WCHAR *path, RTL_QUERY_REGISTRY_TABLE *table, void *context, WCHAR *environment)
{
	HKEY top, key;
	NTSTATUS status = open_place(relative, path, KEY_READ, FALSE, &top);
	if (!NT_SUCCESS(status))
		return status;
	key = top;
	for (const RTL_QUERY_REGISTRY_TABLE *entry = table; NT_SUCCESS(status) && (entry->QueryRoutine || (entry->Flags & (QUERY_SUBKEY | QUERY_DIRECT))); ++entry) {
		if ((entry->Flags & QUERY_DIRECT) && (!entry->Name || (entry->Flags & QUERY_SUBKEY) || entry->QueryRoutine)) {
			status = STATUS_INVALID_PARAMETER;
			break;
		}
		if ((entry->Flags & (QUERY_SUBKEY | QUERY_TOPKEY)) && key != top) {
			RegCloseKey(key);
			key = top;
		}
		if (entry->Flags & QUERY_SUBKEY) {
			status = entry->Name ? key_status(RegOpenKeyExW(top, entry->Name, 0, KEY_READ, &key)) : STATUS_INVALID_PARAMETER;
			if (!NT_SUCCESS(status)) {
				key = top;
				if (!(entry->Flags & QUERY_REQUIRED) && status == STATUS_OBJECT_NAME_NOT_FOUND)
					status = STATUS_SUCCESS;
			} else if (entry->QueryRoutine) {
				status = every_value(key, entry, context, environment);
			}
		} else if (entry->Flags & QUERY_NOVALUE) {
			status = entry->QueryRoutine(NULL, REG_NONE, NULL, 0, context, entry->EntryContext);
		} else {
			status = entry->Name ? named_value(key, entry, context, environment) : every_value(key, entry, context, environment);
		}
	}
	if (key != top)
		RegCloseKey(key);
	close_place(relative, top);
	return status;
}

NATIVE(NTSTATUS) RtlQueryRegistryValuesEx(ULONG relative, const WCHAR *path, RTL_QUERY_REGISTRY_TABLE *table, void *context, WCHAR *environment)
{
	return RtlQueryRegistryValues(relative, path, table, context, environment);
}
