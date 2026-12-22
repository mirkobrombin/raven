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

NATIVE(BOOLEAN) RtlIsValidIndexHandle(const RTL_HANDLE_TABLE *table, ULONG index, handle_entry **entry)
{
	if (index >= table->MaximumNumberOfHandles || !table->CommittedHandles)
		return FALSE;
	handle_entry *place = (handle_entry *)(table->CommittedHandles + (SIZE_T)index * table->SizeOfHandleTableEntry);
	if (!RtlIsValidHandle(table, place))
		return FALSE;
	*entry = place;
	return TRUE;
}

NATIVE(BOOLEAN) RtlFreeHandle(RTL_HANDLE_TABLE *table, handle_entry *entry)
{
	if (!RtlIsValidHandle(table, entry))
		return FALSE;
	ZeroMemory(entry, table->SizeOfHandleTableEntry);
	entry->Next = table->FreeHandles;
	table->FreeHandles = entry;
	return TRUE;
}

NATIVE(NTSTATUS) RtlCreateActivationContext(HANDLE *context, const ACTCTXW *source)
{
	*context = CreateActCtxW(source);
	return done(*context != INVALID_HANDLE_VALUE);
}

NATIVE(void) RtlAddRefActivationContext(HANDLE context) { AddRefActCtx(context); }
NATIVE(NTSTATUS) RtlActivateActivationContext(ULONG flags, HANDLE context, ULONG_PTR *cookie) { return done(ActivateActCtx(context, cookie)); }
NATIVE(void) RtlDeactivateActivationContext(ULONG flags, ULONG_PTR cookie) { DeactivateActCtx(flags, cookie); }
NATIVE(NTSTATUS) RtlGetActiveActivationContext(HANDLE *context) { return done(GetCurrentActCtx(context)); }
NATIVE(NTSTATUS) RtlZombifyActivationContext(HANDLE context) { return done(ZombifyActCtx(context)); }

NATIVE(NTSTATUS) RtlQueryInformationActivationContext(ULONG flags, HANDLE context, void *instance, ULONG kind, void *buffer, SIZE_T size, SIZE_T *used)
{
	return done(QueryActCtxW(flags, context, instance, kind, buffer, size, used));
}

/* The heap's owner tunes it with settings that change nothing here. */
#undef RtlSetHeapInformation
#undef RtlQueryHeapInformation

NATIVE(NTSTATUS) RtlSetHeapInformation(HANDLE heap, HEAP_INFORMATION_CLASS kind, void *information, SIZE_T size)
{
	return done(HeapSetInformation(heap, kind, information, size));
}

NATIVE(NTSTATUS) RtlQueryHeapInformation(HANDLE heap, HEAP_INFORMATION_CLASS kind, void *information, SIZE_T size, SIZE_T *used)
{
	return done(HeapQueryInformation(heap, kind, information, size, used));
}

NATIVE(BOOLEAN) RtlValidateHeap(HANDLE heap, ULONG flags, const void *block) { return (BOOLEAN)HeapValidate(heap, flags, block); }
NATIVE(ULONG) RtlCompactHeap(HANDLE heap, ULONG flags) { return (ULONG)HeapCompact(heap, flags); }
NATIVE(ULONG) RtlGetProcessHeaps(ULONG count, HANDLE *heaps) { return GetProcessHeaps(count, heaps); }
NATIVE(NTSTATUS) RtlWalkHeap(HANDLE heap, void *entry) { return done(HeapWalk(heap, entry)); }

NATIVE(ULONG) EtwEventRegister(const GUID *provider, PENABLECALLBACK callback, void *context, REGHANDLE *handle)
{
	return EventRegister(provider, callback, context, handle);
}

NATIVE(ULONG) EtwEventUnregister(REGHANDLE handle) { return EventUnregister(handle); }
NATIVE(BOOLEAN) EtwEventEnabled(REGHANDLE handle, const EVENT_DESCRIPTOR *event) { return EventEnabled(handle, event); }
NATIVE(BOOLEAN) EtwEventProviderEnabled(REGHANDLE handle, UCHAR level, ULONGLONG keyword) { return EventProviderEnabled(handle, level, keyword); }

NATIVE(ULONG) EtwEventSetInformation(REGHANDLE handle, EVENT_INFO_CLASS kind, void *information, ULONG size)
{
	return EventSetInformation(handle, kind, information, size);
}

NATIVE(ULONG) EtwEventWrite(REGHANDLE handle, const EVENT_DESCRIPTOR *event, ULONG count, EVENT_DATA_DESCRIPTOR *data)
{
	return EventWrite(handle, event, count, data);
}

NATIVE(ULONG) EtwEventWriteTransfer(REGHANDLE handle, const EVENT_DESCRIPTOR *event, const GUID *activity, const GUID *related, ULONG count,
	EVENT_DATA_DESCRIPTOR *data)
{
	return EventWriteTransfer(handle, event, activity, related, count, data);
}

NATIVE(ULONG) EtwEventWriteString(REGHANDLE handle, UCHAR level, ULONGLONG keyword, const WCHAR *text)
{
	return EventWriteString(handle, level, keyword, text);
}

NATIVE(ULONG) EtwEventActivityIdControl(ULONG control, GUID *activity) { return EventActivityIdControl(control, activity); }
