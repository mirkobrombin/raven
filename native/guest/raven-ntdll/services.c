/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven ntdll component: atoms, tables of handles, activation contexts, the heap's settings, event tracing and locales, for which the
 * Win32 libraries have the same calls under other names. */
#include "ntdll_private.h"
#include <evntprov.h>

/* The atoms every program shares. */
NATIVE(NTSTATUS) NtAddAtom(const WCHAR *name, ULONG size, ATOM *atom)
{
	WCHAR text[256];
	const ULONG length = size / sizeof(WCHAR);
	if (length >= ARRAYSIZE(text))
		return STATUS_INVALID_PARAMETER;
	CopyMemory(text, name, length * sizeof(WCHAR));
	text[length] = 0;
	const ATOM made = GlobalAddAtomW(text);
	if (atom)
		*atom = made;
	return done(made != 0);
}

NATIVE(NTSTATUS) NtFindAtom(const WCHAR *name, ULONG size, ATOM *atom)
{
	WCHAR text[256];
	const ULONG length = size / sizeof(WCHAR);
	if (length >= ARRAYSIZE(text))
		return STATUS_INVALID_PARAMETER;
	CopyMemory(text, name, length * sizeof(WCHAR));
	text[length] = 0;
	const ATOM found = GlobalFindAtomW(text);
	if (atom)
		*atom = found;
	return found ? STATUS_SUCCESS : STATUS_OBJECT_NAME_NOT_FOUND;
}

NATIVE(NTSTATUS) NtDeleteAtom(ATOM atom)
{
	SetLastError(ERROR_SUCCESS);
	GlobalDeleteAtom(atom);
	return GetLastError() ? STATUS_INVALID_HANDLE : STATUS_SUCCESS;
}

/* RTL_HANDLE_TABLE: entries of a size the program chooses, reserved whole and handed out in turn. A free entry points to the next; the
 * first bit of a used one is set. */
typedef struct handle_entry {
	struct handle_entry *Next;
} handle_entry;

typedef struct {
	ULONG MaximumNumberOfHandles, SizeOfHandleTableEntry, Unused[2];
	handle_entry *FreeHandles;
	BYTE *CommittedHandles, *UnCommittedHandles, *MaxReservedHandles;
} RTL_HANDLE_TABLE;

NATIVE(void) RtlInitializeHandleTable(ULONG count, ULONG size, RTL_HANDLE_TABLE *table)
{
	*table = (RTL_HANDLE_TABLE){count, size};
}

NATIVE(NTSTATUS) RtlDestroyHandleTable(RTL_HANDLE_TABLE *table)
{
	return !table->CommittedHandles || VirtualFree(table->CommittedHandles, 0, MEM_RELEASE) ? STATUS_SUCCESS : last_status();
}

NATIVE(handle_entry *) RtlAllocateHandle(RTL_HANDLE_TABLE *table, ULONG *index)
{
	if (!table->FreeHandles) {
		const SIZE_T size = (SIZE_T)table->MaximumNumberOfHandles * table->SizeOfHandleTableEntry;
		if (table->CommittedHandles || !(table->CommittedHandles = VirtualAlloc(NULL, size, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE)))
			return NULL;
		table->UnCommittedHandles = table->MaxReservedHandles = table->CommittedHandles + size;
		for (ULONG place = table->MaximumNumberOfHandles; place; --place) {
			handle_entry *entry = (handle_entry *)(table->CommittedHandles + (SIZE_T)(place - 1) * table->SizeOfHandleTableEntry);
			entry->Next = table->FreeHandles;
			table->FreeHandles = entry;
		}
	}
	handle_entry *entry = table->FreeHandles;
	table->FreeHandles = entry->Next;
	entry->Next = NULL;
	if (index)
		*index = (ULONG)(((BYTE *)entry - table->CommittedHandles) / table->SizeOfHandleTableEntry);
	return entry;
}

NATIVE(BOOLEAN) RtlIsValidHandle(const RTL_HANDLE_TABLE *table, const handle_entry *entry)
{
	const BYTE *place = (const BYTE *)entry;
	return table->CommittedHandles && place >= table->CommittedHandles && place < table->MaxReservedHandles &&
		!((place - table->CommittedHandles) % table->SizeOfHandleTableEntry) && (*(const ULONG *)place & 1);
}
