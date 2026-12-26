/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven ntdll component: named events, mutants, semaphores, timers, sections and jobs, over the Win32 calls for the same objects. */
#include "ntdll_private.h"

#define INHERITED 0x00000002
#define OPEN_EXISTING_TOO 0x00000080

/* What an object's attributes say in Win32's terms: its name in the session's or the global namespace, and how the handle is made. */
typedef struct {
	WCHAR *copy;
	const WCHAR *name;
	SECURITY_ATTRIBUTES security;
	BOOL inherit;
} named;

static BOOL starts(const WCHAR *text, const WCHAR *prefix)
{
	return CompareStringOrdinal(text, lstrlenW(prefix), prefix, -1, TRUE) == CSTR_EQUAL;
}

/* A name in the directory of named objects, by its whole path or by the directory's handle. */
static NTSTATUS open_name(const OBJECT_ATTRIBUTES *attributes, named *result)
{
	static const WCHAR sessions[] = L"\\Sessions\\", based[] = L"\\BaseNamedObjects\\";
	ZeroMemory(result, sizeof *result);
	result->security.nLength = sizeof result->security;
	if (!attributes)
		return STATUS_SUCCESS;
	if (attributes->Length != sizeof *attributes)
		return STATUS_INVALID_PARAMETER;
	result->inherit = result->security.bInheritHandle = (attributes->Attributes & INHERITED) != 0;
	result->security.lpSecurityDescriptor = attributes->SecurityDescriptor;
	if (!attributes->ObjectName || !attributes->ObjectName->Length)
		return STATUS_SUCCESS;
	if (attributes->ObjectName->Length & 1)
		return STATUS_OBJECT_NAME_INVALID;
	if (!(result->copy = copy_counted(attributes->ObjectName)))
		return STATUS_NO_MEMORY;
	const WCHAR *name = result->copy;
	if (*name == '\\') {
		if (attributes->RootDirectory)
			return STATUS_OBJECT_PATH_SYNTAX_BAD;
		if (starts(name, sessions))
			for (name += ARRAYSIZE(sessions) - 1; *name && *name != '\\'; ++name) {
			}
		if (!starts(name, based))
			return STATUS_OBJECT_PATH_NOT_FOUND;
		name += ARRAYSIZE(based) - 1;
	} else if (!attributes->RootDirectory) {
		return STATUS_OBJECT_PATH_SYNTAX_BAD;
	}
	result->name = name;
	return STATUS_SUCCESS;
}

/* The object made, or the status for one that was there: STATUS_OBJECT_NAME_EXISTS when the caller takes that too. */
static NTSTATUS made(HANDLE *handle, HANDLE object, const OBJECT_ATTRIBUTES *attributes, named *name)
{
	const DWORD error = GetLastError();
	release(name->copy);
	*handle = object;
	if (!object)
		return error == ERROR_INVALID_HANDLE ? STATUS_OBJECT_TYPE_MISMATCH : status_of(error);
	if (error != ERROR_ALREADY_EXISTS)
		return STATUS_SUCCESS;
	if (attributes->Attributes & OPEN_EXISTING_TOO)
		return STATUS_OBJECT_NAME_EXISTS;
	CloseHandle(object);
	*handle = NULL;
	return STATUS_OBJECT_NAME_COLLISION;
}

static NTSTATUS opened(HANDLE *handle, HANDLE object, named *name)
{
	const DWORD error = GetLastError();
	release(name->copy);
	*handle = object;
	return object ? STATUS_SUCCESS : error == ERROR_INVALID_HANDLE ? STATUS_OBJECT_TYPE_MISMATCH : status_of(error);
}

#define NAME_OR_FAIL(attributes, name) \
	named name; \
	do { \
		const NTSTATUS bad = open_name(attributes, &name); \
		if (!NT_SUCCESS(bad)) { \
			release(name.copy); \
			return bad; \
		} \
		SetLastError(ERROR_SUCCESS); \
	} while (0)

/* A name is what an object is opened by. */
#define OPEN_OR_FAIL(attributes, name) \
	NAME_OR_FAIL(attributes, name); \
	do { \
		if (!name.name) \
			return STATUS_OBJECT_PATH_SYNTAX_BAD; \
	} while (0)

NATIVE(NTSTATUS) NtOpenEvent(HANDLE *handle, ACCESS_MASK access, const OBJECT_ATTRIBUTES *attributes)
{
	OPEN_OR_FAIL(attributes, name);
	return opened(handle, OpenEventW(access, name.inherit, name.name), &name);
}

NATIVE(NTSTATUS) NtClearEvent(HANDLE event) { return done(ResetEvent(event)); }

NATIVE(NTSTATUS) NtPulseEvent(HANDLE event, LONG *before)
{
	const BOOL set = before && WaitForSingleObject(event, 0) == WAIT_OBJECT_0;
	if (before)
		*before = set;
	return done(PulseEvent(event));
}

NATIVE(NTSTATUS) NtCreateMutant(HANDLE *handle, ACCESS_MASK access, const OBJECT_ATTRIBUTES *attributes, BOOLEAN owned)
{
	NAME_OR_FAIL(attributes, name);
	return made(handle, CreateMutexExW(&name.security, name.name, owned ? CREATE_MUTEX_INITIAL_OWNER : 0, access), attributes, &name);
}

NATIVE(NTSTATUS) NtOpenMutant(HANDLE *handle, ACCESS_MASK access, const OBJECT_ATTRIBUTES *attributes)
{
	OPEN_OR_FAIL(attributes, name);
	return opened(handle, OpenMutexW(access, name.inherit, name.name), &name);
}

NATIVE(NTSTATUS) NtReleaseMutant(HANDLE mutant, LONG *before)
{
	if (before)
		*before = 0;
	return done(ReleaseMutex(mutant));
}

NATIVE(NTSTATUS) NtCreateSemaphore(HANDLE *handle, ACCESS_MASK access, const OBJECT_ATTRIBUTES *attributes, LONG count, LONG maximum)
{
	if (maximum <= 0 || count < 0 || count > maximum)
		return STATUS_INVALID_PARAMETER;
	NAME_OR_FAIL(attributes, name);
	return made(handle, CreateSemaphoreExW(&name.security, count, maximum, name.name, 0, access), attributes, &name);
}

NATIVE(NTSTATUS) NtOpenSemaphore(HANDLE *handle, ACCESS_MASK access, const OBJECT_ATTRIBUTES *attributes)
{
	OPEN_OR_FAIL(attributes, name);
	return opened(handle, OpenSemaphoreW(access, name.inherit, name.name), &name);
}

NATIVE(NTSTATUS) NtReleaseSemaphore(HANDLE semaphore, ULONG count, ULONG *before)
{
	return done(ReleaseSemaphore(semaphore, (LONG)count, (LONG *)before));
}

/* A notification timer, type 0, stays set until it is started again. */
NATIVE(NTSTATUS) NtCreateTimer(HANDLE *handle, ACCESS_MASK access, const OBJECT_ATTRIBUTES *attributes, ULONG type)
{
	if (type > 1)
		return STATUS_INVALID_PARAMETER_4;
	NAME_OR_FAIL(attributes, name);
	return made(handle, CreateWaitableTimerExW(&name.security, name.name, type ? 0 : CREATE_WAITABLE_TIMER_MANUAL_RESET, access), attributes, &name);
}

NATIVE(NTSTATUS) NtOpenTimer(HANDLE *handle, ACCESS_MASK access, const OBJECT_ATTRIBUTES *attributes)
{
	OPEN_OR_FAIL(attributes, name);
	return opened(handle, OpenWaitableTimerW(access, name.inherit, name.name), &name);
}

NATIVE(NTSTATUS) NtSetTimer(HANDLE timer, const LARGE_INTEGER *due, PTIMERAPCROUTINE routine, void *context, BOOLEAN resume, ULONG period, BOOLEAN *before)
{
	if (period > 0x7fffffff)
		return STATUS_INVALID_PARAMETER_6;
	if (before)
		*before = FALSE;
	return done(SetWaitableTimer(timer, due, (LONG)period, routine, context, resume));
}

NATIVE(NTSTATUS) NtCancelTimer(HANDLE timer, BOOLEAN *before)
{
	if (before)
		*before = FALSE;
	return done(CancelWaitableTimer(timer));
}

NATIVE(NTSTATUS) NtOpenSection(HANDLE *handle, ACCESS_MASK access, const OBJECT_ATTRIBUTES *attributes)
{
	OPEN_OR_FAIL(attributes, name);
	return opened(handle, OpenFileMappingW(access, name.inherit, name.name), &name);
}

NATIVE(NTSTATUS) NtCreateJobObject(HANDLE *handle, ACCESS_MASK access, const OBJECT_ATTRIBUTES *attributes)
{
	NAME_OR_FAIL(attributes, name);
	return made(handle, CreateJobObjectW(&name.security, name.name), attributes, &name);
}

NATIVE(NTSTATUS) NtAssignProcessToJobObject(HANDLE job, HANDLE process) { return done(AssignProcessToJobObject(job, process)); }
NATIVE(NTSTATUS) NtTerminateJobObject(HANDLE job, NTSTATUS status) { return done(TerminateJobObject(job, (UINT)status)); }

NATIVE(NTSTATUS) NtIsProcessInJob(HANDLE process, HANDLE job)
{
	BOOL inside = FALSE;
	if (!IsProcessInJob(process, job, &inside))
		return last_status();
	return inside ? STATUS_PROCESS_IN_JOB : STATUS_PROCESS_NOT_IN_JOB;
}

NATIVE(NTSTATUS) NtQueryInformationJobObject(HANDLE job, JOBOBJECTINFOCLASS kind, void *information, ULONG size, ULONG *needed)
{
	return done(QueryInformationJobObject(job, kind, information, size, needed));
}

NATIVE(NTSTATUS) NtSetInformationJobObject(HANDLE job, JOBOBJECTINFOCLASS kind, void *information, ULONG size)
{
	return done(SetInformationJobObject(job, kind, information, size));
}

/* A timeout is in 100 nanosecond steps from now, below zero, or a moment; none waits for ever. */
static DWORD milliseconds_of(const LARGE_INTEGER *timeout)
{
	if (!timeout || timeout->QuadPart == MINLONGLONG)
		return INFINITE;
	LONGLONG steps = -timeout->QuadPart;
	if (timeout->QuadPart > 0) {
		LARGE_INTEGER now;
		GetSystemTimeAsFileTime((FILETIME *)&now);
		steps = max(timeout->QuadPart - now.QuadPart, 0);
	}
	return (DWORD)min((steps + 9999) / 10000, INFINITE - 1);
}

NATIVE(NTSTATUS) NtSignalAndWaitForSingleObject(HANDLE signal, HANDLE wait, BOOLEAN alertable, const LARGE_INTEGER *timeout)
{
	const DWORD result = SignalObjectAndWait(signal, wait, milliseconds_of(timeout), alertable);
	/* The waits answer the native statuses, but for the one that failed. */
	return result == WAIT_FAILED ? last_status() : (NTSTATUS)result;
}

/* A packet carries the program's value as its OVERLAPPED; one that reports a failure has no Win32 call that posts it. */
NATIVE(NTSTATUS) NtSetIoCompletion(HANDLE port, ULONG_PTR key, ULONG_PTR value, NTSTATUS status, SIZE_T count)
{
	if (!NT_SUCCESS(status))
		return STATUS_NOT_SUPPORTED;
	return done(PostQueuedCompletionStatus(port, (DWORD)count, key, (OVERLAPPED *)value));
}

NATIVE(NTSTATUS) NtRemoveIoCompletion(HANDLE port, ULONG_PTR *key, ULONG_PTR *value, IO_STATUS_BLOCK *result, const LARGE_INTEGER *timeout)
{
	OVERLAPPED *packet = NULL;
	DWORD count = 0;
	const BOOL worked = GetQueuedCompletionStatus(port, &count, key, &packet, milliseconds_of(timeout));
	const DWORD error = GetLastError();
	if (!worked && !packet)
		return error == WAIT_TIMEOUT ? STATUS_TIMEOUT : status_of(error);
	*value = (ULONG_PTR)packet;
	result->Status = worked ? STATUS_SUCCESS : status_of(error);
	result->Information = count;
	return STATUS_SUCCESS;
}

/* A change takes effect at once, so a transaction is an object of its own, set when it ends, that leaves nothing to undo. */
NATIVE(NTSTATUS) NtCreateTransaction(HANDLE *handle, ACCESS_MASK access, const OBJECT_ATTRIBUTES *attributes, GUID *unit, HANDLE manager, ULONG options,
	ULONG isolation, ULONG isolation_flags, LARGE_INTEGER *timeout, UNICODE_STRING *description)
{
	if (!handle)
		return STATUS_ACCESS_VIOLATION;
	SECURITY_ATTRIBUTES security = {sizeof security, NULL, attributes && (attributes->Attributes & INHERITED)};
	const HANDLE transaction = CreateEventW(&security, TRUE, FALSE, NULL);
	if (!transaction)
		return last_status();
	*handle = transaction;
	return STATUS_SUCCESS;
}

NATIVE(NTSTATUS) NtCommitTransaction(HANDLE transaction, BOOLEAN wait) { return done(SetEvent(transaction)); }
NATIVE(NTSTATUS) NtRollbackTransaction(HANDLE transaction, BOOLEAN wait) { return done(SetEvent(transaction)); }

typedef struct {
	LONG Type, State;
} event_information;

#define AUTOMATIC_EVENT 1

__declspec(dllimport) NTSTATUS NTAPI NtQueryEvent(HANDLE event, ULONG kind, void *information, ULONG size, ULONG *used);

/* Sets an event that lets one thread through; the scheduler here has no boost to give it. */
NATIVE(NTSTATUS) NtSetEventBoostPriority(HANDLE event)
{
	event_information state;
	const NTSTATUS status = NtQueryEvent(event, 0, &state, sizeof state, NULL);
	if (!NT_SUCCESS(status))
		return status;
	return state.Type == AUTOMATIC_EVENT ? done(SetEvent(event)) : STATUS_OBJECT_TYPE_MISMATCH;
}

/* No object outlives its handles here, so each is already a temporary one. */
NATIVE(NTSTATUS) NtMakeTemporaryObject(HANDLE object)
{
	DWORD flags;
	return done(GetHandleInformation(object, &flags));
}

NATIVE(NTSTATUS) NtMakePermanentObject(HANDLE object) { return STATUS_PRIVILEGE_NOT_HELD; }
