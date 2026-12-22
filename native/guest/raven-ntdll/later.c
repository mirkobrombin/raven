/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven ntdll component: calls that arrived with later systems or are kept for old ones: file completions of the thread pool, classic
 * event tracing, private atom tables, languages, and memory with extended parameters. */
#include "ntdll_private.h"
#include <wmistr.h>
#include <evntrace.h>

typedef void (NTAPI *io_routine)(TP_CALLBACK_INSTANCE *instance, void *context, void *overlapped, IO_STATUS_BLOCK *result, TP_IO *io);

typedef struct {
	io_routine routine;
	void *context;
	TP_IO *io;
} io_callback;

/* The pool of kernel32 gives an error and a count where this one gives the block the kernel wrote. */
static void CALLBACK io_finished(TP_CALLBACK_INSTANCE *instance, void *context, void *overlapped, ULONG error, ULONG_PTR bytes, TP_IO *io)
{
	const io_callback *callback = context;
	IO_STATUS_BLOCK result = {.Status = error ? status_of(error) : STATUS_SUCCESS, .Information = bytes};
	callback->routine(instance, callback->context, overlapped, &result, io);
}

NATIVE(NTSTATUS) TpAllocIoCompletion(TP_IO **io, HANDLE file, io_routine routine, void *context, TP_CALLBACK_ENVIRON *environment)
{
	io_callback *callback = allocate(sizeof *callback);
	if (!callback)
		return STATUS_NO_MEMORY;
	*callback = (io_callback){routine, context, NULL};
	/* The record lives as long as the process: a completion may still be on its way when the object is released. */
	*io = CreateThreadpoolIo(file, io_finished, callback, environment);
	const NTSTATUS status = done(*io != NULL);
	if (!NT_SUCCESS(status))
		release(callback);
	return status;
}

NATIVE(void) TpStartAsyncIoOperation(TP_IO *io) { StartThreadpoolIo(io); }
NATIVE(void) TpCancelAsyncIoOperation(TP_IO *io) { CancelThreadpoolIo(io); }
NATIVE(void) TpWaitForIoCompletion(TP_IO *io, BOOL cancel) { WaitForThreadpoolIoCallbacks(io, cancel); }
NATIVE(void) TpReleaseIoCompletion(TP_IO *io) { CloseThreadpoolIo(io); }

NATIVE(NTSTATUS) RtlSetIoCompletionCallback(HANDLE file, LPOVERLAPPED_COMPLETION_ROUTINE routine, ULONG flags)
{
	return done(BindIoCompletionCallback(file, routine, flags));
}

NATIVE(ULONG) EtwRegisterTraceGuidsW(WMIDPREQUEST request, void *context, const GUID *control, ULONG count, TRACE_GUID_REGISTRATION *classes,
	const WCHAR *image, const WCHAR *resource, TRACEHANDLE *handle)
{
	return RegisterTraceGuidsW(request, context, control, count, classes, image, resource, handle);
}

/* The image and the resource only say where the events' description is, which no session here asks for. */
NATIVE(ULONG) RegisterTraceGuidsA(WMIDPREQUEST request, void *context, const GUID *control, ULONG count, TRACE_GUID_REGISTRATION *classes,
	const char *image, const char *resource, TRACEHANDLE *handle)
{
	return RegisterTraceGuidsW(request, context, control, count, classes, NULL, NULL, handle);
}

NATIVE(ULONG) EtwRegisterTraceGuidsA(WMIDPREQUEST request, void *context, const GUID *control, ULONG count, TRACE_GUID_REGISTRATION *classes,
	const char *image, const char *resource, TRACEHANDLE *handle)
{
	return RegisterTraceGuidsA(request, context, control, count, classes, image, resource, handle);
}

NATIVE(ULONG) EtwUnregisterTraceGuids(TRACEHANDLE handle) { return UnregisterTraceGuids(handle); }
NATIVE(ULONG) EtwGetTraceEnableFlags(TRACEHANDLE handle) { return GetTraceEnableFlags(handle); }
NATIVE(UCHAR) EtwGetTraceEnableLevel(TRACEHANDLE handle) { return GetTraceEnableLevel(handle); }
NATIVE(TRACEHANDLE) EtwGetTraceLoggerHandle(void *buffer) { return GetTraceLoggerHandle(buffer); }
NATIVE(ULONG) EtwLogTraceEvent(TRACEHANDLE session, EVENT_TRACE_HEADER *event) { return TraceEvent(session, event); }

/* No session collects messages, so writing one succeeds and reaches nobody. */
NATIVE(ULONG) EtwTraceMessageVa(TRACEHANDLE session, ULONG flags, const GUID *message, USHORT number, va_list arguments)
{
	return ERROR_SUCCESS;
}

NATIVE_C(ULONG) EtwTraceMessage(TRACEHANDLE session, ULONG flags, const GUID *message, USHORT number, ...)
{
	return ERROR_SUCCESS;
}

/* No program takes part in Windows' quality reports. */
NATIVE(BOOL) WinSqmIsOptedIn(void) { return FALSE; }
NATIVE(void) WinSqmStartSession(void *session, ULONG identifier, ULONG flags) {}
NATIVE(void) WinSqmEndSession(HANDLE session) {}
NATIVE(void) WinSqmIncrementDWORD(HANDLE session, ULONG identifier, ULONG value) {}
NATIVE(void) WinSqmSetDWORD(HANDLE session, ULONG identifier, ULONG value) {}
NATIVE(void) WinSqmSetIfMaxDWORD(HANDLE session, ULONG identifier, ULONG value) {}

#define FIRST_ATOM 0xc000
#define PINNED 0x80000000U

/* A table of a program's own. Atom number 0xc000 plus the place; `uses` counts the additions, and a pinned atom is never taken out. */
typedef struct {
	SRWLOCK lock;
	ULONG count, room;
	struct {
		WCHAR *name;
		ULONG uses;
	} *atoms;
} atom_table;

NATIVE(NTSTATUS) RtlCreateAtomTable(ULONG buckets, atom_table **table)
{
	if (!*table && !(*table = allocate(sizeof **table)))
		return STATUS_NO_MEMORY;
	return STATUS_SUCCESS;
}

NATIVE(NTSTATUS) RtlEmptyAtomTable(atom_table *table, BOOLEAN pinned)
{
	AcquireSRWLockExclusive(&table->lock);
	for (ULONG index = 0; index < table->count; ++index)
		if (pinned || !(table->atoms[index].uses & PINNED)) {
			release(table->atoms[index].name);
			table->atoms[index].name = NULL;
			table->atoms[index].uses = 0;
		}
	ReleaseSRWLockExclusive(&table->lock);
	return STATUS_SUCCESS;
}

NATIVE(NTSTATUS) RtlDestroyAtomTable(atom_table *table)
{
	RtlEmptyAtomTable(table, TRUE);
	release(table->atoms);
	release(table);
	return STATUS_SUCCESS;
}

/* A name that is a number, as it is or as text after #, is the atom of that number; those are in no table. */
static BOOL number_atom(const WCHAR *name, ATOM *atom)
{
	ULONG value = 0;
	if ((ULONG_PTR)name < 0x10000) {
		*atom = LOWORD(name);
		return TRUE;
	}
	if (*name != '#' || !name[1])
		return FALSE;
	while (*++name >= '0' && *name <= '9' && value < 0x10000)
		value = value * 10 + *name - '0';
	*atom = value < 0x10000 ? (ATOM)value : 0;
	return !*name;
}

static ULONG place_of(const atom_table *table, const WCHAR *name)
{
	ULONG index = 0;
	while (index < table->count && (!table->atoms[index].name || CompareStringOrdinal(table->atoms[index].name, -1, name, -1, TRUE) != CSTR_EQUAL))
		++index;
	return index;
}

NATIVE(NTSTATUS) RtlLookupAtomInAtomTable(atom_table *table, const WCHAR *name, ATOM *atom)
{
	ATOM number;
	if (number_atom(name, &number)) {
		if (atom)
			*atom = number;
		return number && number < FIRST_ATOM ? STATUS_SUCCESS : STATUS_INVALID_PARAMETER;
	}
	AcquireSRWLockShared(&table->lock);
	const ULONG place = place_of(table, name);
	const BOOL found = place < table->count;
	ReleaseSRWLockShared(&table->lock);
	if (found && atom)
		*atom = (ATOM)(FIRST_ATOM + place);
	return found ? STATUS_SUCCESS : STATUS_OBJECT_NAME_NOT_FOUND;
}

NATIVE(NTSTATUS) RtlAddAtomToAtomTable(atom_table *table, const WCHAR *name, ATOM *atom)
{
	ATOM number;
	if (number_atom(name, &number))
		return RtlLookupAtomInAtomTable(table, name, atom);
	const int length = lstrlenW(name);
	if (!length)
		return STATUS_OBJECT_NAME_INVALID;
	if (length > 255)
		return STATUS_INVALID_PARAMETER;
	NTSTATUS status = STATUS_SUCCESS;
	AcquireSRWLockExclusive(&table->lock);
	ULONG place = place_of(table, name);
	if (place == table->count) {
		for (place = 0; place < table->count && table->atoms[place].name;)
			++place;
		if (place == table->room) {
			void *more = place < 0x4000 ? allocate((table->room + 64) * sizeof *table->atoms) : NULL;
			if (more) {
				CopyMemory(more, table->atoms, table->count * sizeof *table->atoms);
				release(table->atoms);
				table->atoms = more;
				table->room += 64;
			} else {
				status = STATUS_NO_MEMORY;
			}
		}
		if (NT_SUCCESS(status) && (table->atoms[place].name = allocate((length + 1) * sizeof(WCHAR)))) {
			lstrcpyW(table->atoms[place].name, name);
			table->atoms[place].uses = 0;
			if (place == table->count)
				++table->count;
		} else {
			status = STATUS_NO_MEMORY;
		}
	}
	if (NT_SUCCESS(status)) {
		++table->atoms[place].uses;
		if (atom)
			*atom = (ATOM)(FIRST_ATOM + place);
	}
	ReleaseSRWLockExclusive(&table->lock);
	return status;
}

static BOOL in_table(const atom_table *table, ATOM atom)
{
	return atom >= FIRST_ATOM && atom - FIRST_ATOM < (int)table->count && table->atoms[atom - FIRST_ATOM].name;
}

NATIVE(NTSTATUS) RtlDeleteAtomFromAtomTable(atom_table *table, ATOM atom)
{
	if (atom && atom < FIRST_ATOM)
		return STATUS_SUCCESS;
	NTSTATUS status = STATUS_INVALID_HANDLE;
	AcquireSRWLockExclusive(&table->lock);
	if (in_table(table, atom)) {
		ULONG *const uses = &table->atoms[atom - FIRST_ATOM].uses;
		status = *uses & PINNED ? STATUS_WAS_LOCKED : STATUS_SUCCESS;
		if (!(*uses & PINNED) && !--*uses) {
			release(table->atoms[atom - FIRST_ATOM].name);
			table->atoms[atom - FIRST_ATOM].name = NULL;
		}
	}
	ReleaseSRWLockExclusive(&table->lock);
	return status;
}

NATIVE(NTSTATUS) RtlPinAtomInAtomTable(atom_table *table, ATOM atom)
{
	if (atom && atom < FIRST_ATOM)
		return STATUS_SUCCESS;
	AcquireSRWLockExclusive(&table->lock);
	const BOOL found = in_table(table, atom);
	if (found)
		table->atoms[atom - FIRST_ATOM].uses |= PINNED;
	ReleaseSRWLockExclusive(&table->lock);
	return found ? STATUS_SUCCESS : STATUS_INVALID_HANDLE;
}

/* The length is bytes, on return without the terminator; a name longer than the room is cut. */
NATIVE(NTSTATUS) RtlQueryAtomInAtomTable(atom_table *table, ATOM atom, ULONG *uses, ULONG *pinned, WCHAR *name, ULONG *length)
{
	WCHAR text[256];
	ULONG count = 1, held = 1;
	if (!atom)
		return STATUS_INVALID_PARAMETER;
	if (atom < FIRST_ATOM) {
		WCHAR *end = text + 8;
		ULONG digits = atom;
		int length = 1;
		for (*--end = 0; digits; digits /= 10, ++length)
			*--end = (WCHAR)('0' + digits % 10);
		*--end = '#';
		MoveMemory(text, end, (length + 1) * sizeof(WCHAR));
	} else {
		AcquireSRWLockShared(&table->lock);
		const BOOL found = in_table(table, atom);
		if (found) {
			lstrcpyW(text, table->atoms[atom - FIRST_ATOM].name);
			count = table->atoms[atom - FIRST_ATOM].uses & ~PINNED;
			held = table->atoms[atom - FIRST_ATOM].uses & PINNED ? 1 : 0;
		}
		ReleaseSRWLockShared(&table->lock);
		if (!found)
			return STATUS_INVALID_HANDLE;
	}
	if (uses)
		*uses = count;
	if (pinned)
		*pinned = held;
	if (!name || !length)
		return STATUS_SUCCESS;
	const ULONG size = lstrlenW(text) * sizeof(WCHAR), room = *length;
	*length = size;
	if (room < sizeof(WCHAR))
		return STATUS_BUFFER_TOO_SMALL;
	*length = min(size, (room & ~1U) - (ULONG)sizeof(WCHAR));
	CopyMemory(name, text, *length);
	name[*length / sizeof(WCHAR)] = 0;
	return STATUS_SUCCESS;
}

NATIVE(NTSTATUS) RtlGetUserPreferredUILanguages(ULONG flags, ULONG unused, ULONG *count, WCHAR *languages, ULONG *room)
{
	return done(GetUserPreferredUILanguages(flags, count, languages, room));
}

NATIVE(NTSTATUS) RtlGetSystemPreferredUILanguages(ULONG flags, ULONG unused, ULONG *count, WCHAR *languages, ULONG *room)
{
	return done(GetSystemPreferredUILanguages(flags, count, languages, room));
}

NATIVE(NTSTATUS) RtlGetThreadPreferredUILanguages(ULONG flags, ULONG *count, WCHAR *languages, ULONG *room)
{
	return done(GetThreadPreferredUILanguages(flags, count, languages, room));
}

NATIVE(NTSTATUS) RtlGetProcessPreferredUILanguages(ULONG flags, ULONG *count, WCHAR *languages, ULONG *room)
{
	return done(GetProcessPreferredUILanguages(flags, count, languages, room));
}

NATIVE(NTSTATUS) RtlSetThreadPreferredUILanguages(ULONG flags, const WCHAR *languages, ULONG *count)
{
	return done(SetThreadPreferredUILanguages(flags, languages, count));
}

NATIVE(NTSTATUS) RtlSetProcessPreferredUILanguages(ULONG flags, const WCHAR *languages, ULONG *count)
{
	return done(SetProcessPreferredUILanguages(flags, languages, count));
}

NATIVE(BOOLEAN) RtlGetProductInfo(ULONG major, ULONG minor, ULONG pack_major, ULONG pack_minor, ULONG *product)
{
	return (BOOLEAN)GetProductInfo(major, minor, pack_major, pack_minor, product);
}

NATIVE(NTSTATUS) NtQueryPerformanceCounter(LARGE_INTEGER *counter, LARGE_INTEGER *frequency)
{
	if (frequency)
		QueryPerformanceFrequency(frequency);
	return done(QueryPerformanceCounter(counter));
}

#define LOGICAL_PROCESSORS 107

NATIVE(NTSTATUS) NtQuerySystemInformationEx(ULONG kind, const void *input, ULONG input_size, void *information, ULONG size, ULONG *used)
{
	if (kind != LOGICAL_PROCESSORS)
		return STATUS_INVALID_INFO_CLASS;
	if (!input || input_size < sizeof(ULONG))
		return STATUS_INVALID_PARAMETER;
	DWORD length = size;
	const NTSTATUS status = done(GetLogicalProcessorInformationEx(*(const LOGICAL_PROCESSOR_RELATIONSHIP *)input, information, &length));
	if (used)
		*used = length;
	return status == STATUS_BUFFER_TOO_SMALL ? STATUS_INFO_LENGTH_MISMATCH : status;
}

NATIVE(void *) VirtualAlloc2(HANDLE process, void *base, SIZE_T size, ULONG type, ULONG protection, MEM_EXTENDED_PARAMETER *parameters, ULONG count);
__declspec(dllimport) NTSTATUS NTAPI NtAllocateVirtualMemory(HANDLE process, void **base, ULONG_PTR zeroes, SIZE_T *size, ULONG type, ULONG protection);
__declspec(dllimport) NTSTATUS NTAPI NtCreateSection(HANDLE *section, ACCESS_MASK access, const OBJECT_ATTRIBUTES *attributes, const LARGE_INTEGER *size,
	ULONG protection, ULONG kind, HANDLE file);
__declspec(dllimport) NTSTATUS NTAPI NtMapViewOfSection(HANDLE section, HANDLE process, void **base, ULONG_PTR zeroes, SIZE_T commit, LARGE_INTEGER *offset,
	SIZE_T *size, ULONG inherit, ULONG type, ULONG protection);
__declspec(dllimport) NTSTATUS NTAPI NtUnmapViewOfSection(HANDLE process, void *base);

/* The extended parameters place memory within bounds or on a node; without any the older calls do the same. */
NATIVE(NTSTATUS) NtAllocateVirtualMemoryEx(HANDLE process, void **base, SIZE_T *size, ULONG type, ULONG protection, void *parameters, ULONG count)
{
	if (count) {
		void *made = VirtualAlloc2(process, *base, *size, type, protection, parameters, count);
		if (made)
			*base = made;
		return done(made != NULL);
	}
	return NtAllocateVirtualMemory(process, base, 0, size, type, protection);
}

NATIVE(NTSTATUS) NtCreateSectionEx(HANDLE *section, ACCESS_MASK access, const OBJECT_ATTRIBUTES *attributes, const LARGE_INTEGER *size, ULONG protection,
	ULONG kind, HANDLE file, void *parameters, ULONG count)
{
	return NtCreateSection(section, access, attributes, size, protection, kind, file);
}

NATIVE(NTSTATUS) NtMapViewOfSectionEx(HANDLE section, HANDLE process, void **base, LARGE_INTEGER *offset, SIZE_T *size, ULONG type, ULONG protection,
	void *parameters, ULONG count)
{
	return count ? STATUS_NOT_SUPPORTED : NtMapViewOfSection(section, process, base, 0, 0, offset, size, 2, type, protection);
}

NATIVE(NTSTATUS) NtUnmapViewOfSectionEx(HANDLE process, void *base, ULONG flags) { return NtUnmapViewOfSection(process, base); }

NATIVE(BOOLEAN) RtlEqualComputerName(const UNICODE_STRING *left, const UNICODE_STRING *right)
{
	return CompareStringOrdinal(left->Buffer, left->Length / sizeof(WCHAR), right->Buffer, right->Length / sizeof(WCHAR), TRUE) == CSTR_EQUAL;
}

NATIVE(BOOLEAN) RtlEqualDomainName(const UNICODE_STRING *left, const UNICODE_STRING *right) { return RtlEqualComputerName(left, right); }

NATIVE(NTSTATUS) RtlFormatMessage(const WCHAR *message, ULONG width, BOOLEAN ignore, BOOLEAN ansi, BOOLEAN array, va_list *arguments, WCHAR *buffer,
	ULONG size, ULONG *used)
{
	const DWORD flags = FORMAT_MESSAGE_FROM_STRING | (ignore ? FORMAT_MESSAGE_IGNORE_INSERTS : 0) | (array ? FORMAT_MESSAGE_ARGUMENT_ARRAY : 0) | (width & 0xff);
	if (ansi)
		return STATUS_NOT_SUPPORTED;
	const DWORD count = FormatMessageW(flags, message, 0, 0, buffer, size / sizeof(WCHAR), arguments);
	if (used)
		*used = count ? (count + 1) * sizeof(WCHAR) : 0;
	return count ? STATUS_SUCCESS : GetLastError() == ERROR_INSUFFICIENT_BUFFER ? STATUS_BUFFER_OVERFLOW : last_status();
}

NATIVE(NTSTATUS) RtlFindActivationContextSectionString(ULONG flags, const GUID *extension, ULONG kind, const UNICODE_STRING *name, ACTCTX_SECTION_KEYED_DATA *data)
{
	WCHAR *text = copy_counted(name);
	if (!text)
		return STATUS_NO_MEMORY;
	const NTSTATUS status = done(FindActCtxSectionStringW(flags, extension, kind, text, data));
	release(text);
	return status;
}

NATIVE(NTSTATUS) RtlFindActivationContextSectionGuid(ULONG flags, const GUID *extension, ULONG kind, const GUID *key, ACTCTX_SECTION_KEYED_DATA *data)
{
	return done(FindActCtxSectionGuid(flags, extension, kind, key, data));
}

NATIVE(NTSTATUS) RtlWow64EnableFsRedirectionEx(ULONG disable, ULONG *before)
{
	void *old = NULL;
	const BOOL worked = disable ? Wow64DisableWow64FsRedirection(&old) : Wow64RevertWow64FsRedirection(NULL);
	if (before)
		*before = old != NULL;
	return done(worked);
}

NATIVE(NTSTATUS) RtlWow64EnableFsRedirection(BOOLEAN enable) { return RtlWow64EnableFsRedirectionEx(!enable, NULL); }
