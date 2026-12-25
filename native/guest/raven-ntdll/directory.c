/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven ntdll component: the directories of the object manager and its symbolic links, as programs list drives, ports and known libraries. */
#include "ntdll_private.h"

typedef struct {
	UNICODE_STRING Name, TypeName;
} DIRECTORY_INFORMATION;

/* The directories there are. A handle to one is that of an unnamed event, and its place in this list is remembered beside it. */
enum { ROOT, GLOBAL_DEVICES, KNOWN_LIBRARIES, KNOWN_LIBRARIES_32, NAMED_OBJECTS, SESSIONS, DEVICES, DRIVERS, RPC_CONTROL, PROGRAM_OWN };

static const struct {
	const WCHAR *path;
	int kind;
} directories[] = {{L"\\", ROOT}, {L"\\??", GLOBAL_DEVICES}, {L"\\GLOBAL??", GLOBAL_DEVICES}, {L"\\DosDevices", GLOBAL_DEVICES}, {L"\\KnownDlls", KNOWN_LIBRARIES},
	{L"\\KnownDlls32", KNOWN_LIBRARIES_32}, {L"\\BaseNamedObjects", NAMED_OBJECTS}, {L"\\Sessions", SESSIONS}, {L"\\Sessions\\0", SESSIONS},
	{L"\\Sessions\\0\\BaseNamedObjects", NAMED_OBJECTS}, {L"\\Sessions\\1", SESSIONS}, {L"\\Sessions\\1\\BaseNamedObjects", NAMED_OBJECTS},
	{L"\\Sessions\\1\\DosDevices", GLOBAL_DEVICES}, {L"\\Device", DEVICES}, {L"\\Driver", DRIVERS}, {L"\\RPC Control", RPC_CONTROL}};

typedef struct {
	HANDLE handle;
	int kind;
	WCHAR *link;
} opened_name;

static opened_name *opened;
static SIZE_T opened_count, opened_room;
static SRWLOCK opened_lock = SRWLOCK_INIT;

/* Remembers what a new handle stands for; a number used before belongs to a handle that was closed since. */
static NTSTATUS remember(HANDLE *handle, int kind, WCHAR *link)
{
	const HANDLE event = CreateEventW(NULL, TRUE, FALSE, NULL);
	SIZE_T place = 0;
	if (!event) {
		release(link);
		return last_status();
	}
	AcquireSRWLockExclusive(&opened_lock);
	while (place < opened_count && opened[place].handle != event)
		++place;
	if (place == opened_room) {
		opened_name *more = allocate((opened_room + 16) * sizeof *more);
		if (!more) {
			ReleaseSRWLockExclusive(&opened_lock);
			CloseHandle(event);
			release(link);
			return STATUS_NO_MEMORY;
		}
		CopyMemory(more, opened, opened_count * sizeof *more);
		release(opened);
		opened = more;
		opened_room += 16;
	}
	if (place == opened_count)
		++opened_count;
	else
		release(opened[place].link);
	opened[place] = (opened_name){event, kind, link};
	ReleaseSRWLockExclusive(&opened_lock);
	*handle = event;
	return STATUS_SUCCESS;
}

/* What a handle stands for; the link's target is a copy. */
static BOOL recall(HANDLE handle, int *kind, WCHAR **link)
{
	BOOL found = FALSE;
	DWORD flags;
	if (!GetHandleInformation(handle, &flags))
		return FALSE;
	AcquireSRWLockShared(&opened_lock);
	for (SIZE_T place = 0; place < opened_count && !found; ++place)
		if ((found = opened[place].handle == handle)) {
			*kind = opened[place].kind;
			if (link && opened[place].link && (*link = allocate((lstrlenW(opened[place].link) + 1) * sizeof(WCHAR))))
				lstrcpyW(*link, opened[place].link);
		}
	ReleaseSRWLockShared(&opened_lock);
	return found;
}

static NTSTATUS name_of(const OBJECT_ATTRIBUTES *attributes, WCHAR **name)
{
	*name = NULL;
	if (!attributes || attributes->Length != sizeof *attributes)
		return STATUS_INVALID_PARAMETER;
	if (!attributes->ObjectName || !attributes->ObjectName->Length)
		return STATUS_OBJECT_PATH_SYNTAX_BAD;
	return (*name = copy_counted(attributes->ObjectName)) ? STATUS_SUCCESS : STATUS_NO_MEMORY;
}

NATIVE(NTSTATUS) NtOpenDirectoryObject(HANDLE *handle, ACCESS_MASK access, const OBJECT_ATTRIBUTES *attributes)
{
	WCHAR *name;
	NTSTATUS status = name_of(attributes, &name);
	if (!NT_SUCCESS(status))
		return status;
	/* A closing backslash names the same directory. */
	int length = lstrlenW(name);
	if (length > 1 && name[length - 1] == '\\')
		name[--length] = 0;
	status = STATUS_OBJECT_NAME_NOT_FOUND;
	for (SIZE_T index = 0; index < ARRAYSIZE(directories) && status == STATUS_OBJECT_NAME_NOT_FOUND; ++index)
		if (CompareStringOrdinal(name, -1, directories[index].path, -1, TRUE) == CSTR_EQUAL)
			status = remember(handle, directories[index].kind, NULL);
	release(name);
	return status;
}

/* A directory of the program's own stays empty: the objects made in it are found by their names among all others. */
NATIVE(NTSTATUS) NtCreateDirectoryObject(HANDLE *handle, ACCESS_MASK access, const OBJECT_ATTRIBUTES *attributes)
{
	const NTSTATUS status = attributes && attributes->ObjectName && attributes->ObjectName->Length ? NtOpenDirectoryObject(handle, access, attributes) :
		STATUS_OBJECT_NAME_NOT_FOUND;
	return status == STATUS_OBJECT_NAME_NOT_FOUND ? remember(handle, PROGRAM_OWN, NULL) : status;
}

/* The names in a directory, one after the other with a terminator each and one more at the end, and their type. */
static WCHAR *names_in(int kind, const WCHAR **type)
{
	static const WCHAR root[] = L"??\0BaseNamedObjects\0Device\0Driver\0GLOBAL??\0KnownDlls\0KnownDlls32\0RPC Control\0Sessions\0";
	static const WCHAR libraries[] = L"advapi32.dll\0combase.dll\0comdlg32.dll\0gdi32.dll\0IMM32.dll\0kernel32.dll\0KERNELBASE.dll\0MSVCRT.dll\0ntdll.dll\0"
		L"ole32.dll\0oleaut32.dll\0rpcrt4.dll\0sechost.dll\0shell32.dll\0shlwapi.dll\0user32.dll\0WS2_32.dll\0";
	static const WCHAR sessions[] = L"0\0" L"1\0", devices[] = L"Afd\0HarddiskVolume1\0KsecDD\0Mup\0NamedPipe\0Null\0";
	const WCHAR *names = L"\0";
	SIZE_T size = 2 * sizeof(WCHAR);
	*type = L"Directory";
	if (kind == GLOBAL_DEVICES) {
		*type = L"SymbolicLink";
		WCHAR *list = allocate(0x8000 * sizeof(WCHAR));
		if (list)
			QueryDosDeviceW(NULL, list, 0x8000);
		return list;
	}
	if (kind == ROOT) {
		names = root;
		size = sizeof root;
	} else if (kind == SESSIONS) {
		names = sessions;
		size = sizeof sessions;
	} else if (kind == KNOWN_LIBRARIES || kind == KNOWN_LIBRARIES_32) {
		*type = L"Section";
		names = libraries;
		size = sizeof libraries;
	} else if (kind == DEVICES) {
		*type = L"Device";
		names = devices;
		size = sizeof devices;
	}
	WCHAR *copy = allocate(size);
	if (copy)
		CopyMemory(copy, names, size);
	return copy;
}

/* The entries come first, with an empty one after the last, and their texts behind them; `*context` is the number of the next one. */
NATIVE(NTSTATUS) NtQueryDirectoryObject(HANDLE directory, DIRECTORY_INFORMATION *buffer, ULONG size, BOOLEAN single, BOOLEAN restart, ULONG *context,
	ULONG *used)
{
	const WCHAR *type;
	int kind = PROGRAM_OWN;
	if (!recall(directory, &kind, NULL))
		return STATUS_INVALID_HANDLE;
	WCHAR *names = names_in(kind, &type), *at = names;
	if (!names)
		return STATUS_NO_MEMORY;
	ULONG skip = restart ? 0 : *context, count = 0, needed = sizeof *buffer;
	const ULONG first = skip, type_size = (lstrlenW(type) + 1) * sizeof(WCHAR);
	while (*at && skip--)
		at += lstrlenW(at) + 1;
	const WCHAR *start = at;
	BOOL more = FALSE;
	for (; *at; at += lstrlenW(at) + 1) {
		const ULONG entry = sizeof *buffer + (lstrlenW(at) + 1) * sizeof(WCHAR) + type_size;
		if (needed + entry > size || (single && count)) {
			more = TRUE;
			if (!count)
				needed += entry;
			break;
		}
		needed += entry;
		++count;
	}
	WCHAR *text = (WCHAR *)(buffer + count + 1);
	at = (WCHAR *)start;
	for (ULONG index = 0; index < count; ++index) {
		const USHORT length = (USHORT)(lstrlenW(at) * sizeof(WCHAR));
		buffer[index].Name = (UNICODE_STRING){length, (USHORT)(length + sizeof(WCHAR)), text};
		CopyMemory(text, at, length + sizeof(WCHAR));
		text += length / sizeof(WCHAR) + 1;
		buffer[index].TypeName = (UNICODE_STRING){(USHORT)(type_size - sizeof(WCHAR)), (USHORT)type_size, text};
		CopyMemory(text, type, type_size);
		text += type_size / sizeof(WCHAR);
		at += length / sizeof(WCHAR) + 1;
	}
	release(names);
	if (used)
		*used = needed;
	if (!count)
		return more ? STATUS_BUFFER_TOO_SMALL : STATUS_NO_MORE_ENTRIES;
	ZeroMemory(&buffer[count], sizeof *buffer);
	*context = first + count;
	return more && !single ? STATUS_MORE_ENTRIES : STATUS_SUCCESS;
}

/* The links the program made, by their whole names. They last as long as the program, and the others do not see them. */
typedef struct {
	WCHAR *name, *target;
} made_link;

static made_link made_links[64];
static LONG made_count;

static BOOL find_made(const WCHAR *name, WCHAR *target, int room)
{
	BOOL found = FALSE;
	AcquireSRWLockShared(&opened_lock);
	for (LONG index = 0; index < made_count && !found; ++index)
		if ((found = CompareStringOrdinal(name, -1, made_links[index].name, -1, TRUE) == CSTR_EQUAL))
			lstrcpynW(target, made_links[index].target, room);
	ReleaseSRWLockShared(&opened_lock);
	return found;
}

/* The drives and devices of DOS belong to the system: a link there is for DefineDosDevice, and of the others only a new name is taken. */
NATIVE(NTSTATUS) NtCreateSymbolicLinkObject(HANDLE *handle, ACCESS_MASK access, const OBJECT_ATTRIBUTES *attributes, const UNICODE_STRING *target)
{
	WCHAR *name, *kept, known[MAX_PATH];
	if (!handle || !target || !target->Length || (target->Length & 1))
		return STATUS_INVALID_PARAMETER;
	NTSTATUS status = name_of(attributes, &name);
	if (!NT_SUCCESS(status))
		return status;
	if (!(kept = copy_counted(target))) {
		release(name);
		return STATUS_NO_MEMORY;
	}
	WCHAR *const link = copy_counted(target);
	status = !link ? STATUS_NO_MEMORY : find_made(name, known, ARRAYSIZE(known)) ? STATUS_OBJECT_NAME_COLLISION : remember(handle, PROGRAM_OWN, link);
	if (!NT_SUCCESS(status)) {
		if (status == STATUS_OBJECT_NAME_COLLISION)
			release(link);
		release(kept);
		release(name);
		return status;
	}
	AcquireSRWLockExclusive(&opened_lock);
	const BOOL room = made_count < (LONG)ARRAYSIZE(made_links);
	if (room)
		made_links[made_count++] = (made_link){name, kept};
	ReleaseSRWLockExclusive(&opened_lock);
	if (!room) {
		release(kept);
		release(name);
	}
	return STATUS_SUCCESS;
}

/* The links are the drives and devices of DOS, the folder of the known libraries and those of the program. */
NATIVE(NTSTATUS) NtOpenSymbolicLinkObject(HANDLE *handle, ACCESS_MASK access, const OBJECT_ATTRIBUTES *attributes)
{
	static const WCHAR *const prefixes[] = {L"\\??\\", L"\\GLOBAL??\\", L"\\DosDevices\\"};
	WCHAR *name, target[MAX_PATH] = L"";
	NTSTATUS status = name_of(attributes, &name);
	if (!NT_SUCCESS(status))
		return status;
	const WCHAR *device = NULL;
	int kind = PROGRAM_OWN;
	if (attributes->RootDirectory && recall(attributes->RootDirectory, &kind, NULL)) {
		device = kind == GLOBAL_DEVICES ? name : NULL;
	} else {
		for (SIZE_T index = 0; index < ARRAYSIZE(prefixes); ++index)
			if (CompareStringOrdinal(name, lstrlenW(prefixes[index]), prefixes[index], -1, TRUE) == CSTR_EQUAL)
				device = name + lstrlenW(prefixes[index]);
	}
	if (device)
		QueryDosDeviceW(device, target, ARRAYSIZE(target));
	else if (CompareStringOrdinal(name, -1, L"\\KnownDlls\\KnownDllPath", -1, TRUE) == CSTR_EQUAL)
		GetSystemDirectoryW(target, ARRAYSIZE(target));
	else if (CompareStringOrdinal(name, -1, L"\\KnownDlls32\\KnownDllPath", -1, TRUE) == CSTR_EQUAL && !GetSystemWow64DirectoryW(target, ARRAYSIZE(target)))
		GetSystemDirectoryW(target, ARRAYSIZE(target));
	else
		find_made(name, target, ARRAYSIZE(target));
	release(name);
	if (!*target)
		return STATUS_OBJECT_NAME_NOT_FOUND;
	WCHAR *link = allocate((lstrlenW(target) + 1) * sizeof(WCHAR));
	if (!link)
		return STATUS_NO_MEMORY;
	lstrcpyW(link, target);
	return remember(handle, PROGRAM_OWN, link);
}

NATIVE(NTSTATUS) NtQuerySymbolicLinkObject(HANDLE handle, UNICODE_STRING *target, ULONG *size)
{
	WCHAR *link = NULL;
	int kind;
	if (!recall(handle, &kind, &link))
		return STATUS_INVALID_HANDLE;
	if (!link)
		return STATUS_OBJECT_TYPE_MISMATCH;
	const ULONG length = lstrlenW(link) * sizeof(WCHAR);
	if (size)
		*size = length + sizeof(WCHAR);
	const BOOL fits = length <= target->MaximumLength;
	if (fits) {
		CopyMemory(target->Buffer, link, length + (length + sizeof(WCHAR) <= target->MaximumLength ? sizeof(WCHAR) : 0));
		target->Length = (USHORT)length;
	}
	release(link);
	return fits ? STATUS_SUCCESS : STATUS_BUFFER_TOO_SMALL;
}
