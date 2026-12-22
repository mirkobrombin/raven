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
