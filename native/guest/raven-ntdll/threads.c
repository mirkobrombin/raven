/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven ntdll component: processes and threads, their states and the calls queued to them, and memory locked or written out. */
#include "ntdll_private.h"
#include <tlhelp32.h>

typedef struct {
	HANDLE UniqueProcess, UniqueThread;
} CLIENT_ID;

/* PS_ATTRIBUTE_LIST: its whole size, then what the call takes or answers beside its parameters. */
typedef struct {
	SIZE_T length;
	struct {
		ULONG_PTR kind;
		SIZE_T size;
		void *value;
		SIZE_T *answered;
	} items[1];
} attribute_list;

#define ATTRIBUTE_CLIENT_ID 0x10003
#define CREATED_SUSPENDED 1

static BOOL own(HANDLE process)
{
	return GetProcessId(process) == GetCurrentProcessId();
}

static NTSTATUS start(HANDLE *thread, HANDLE process, SECURITY_ATTRIBUTES *security, void *routine, void *parameter, BOOL suspended, SIZE_T stack, DWORD *id)
{
	const DWORD flags = (suspended ? CREATE_SUSPENDED : 0) | (stack ? STACK_SIZE_PARAM_IS_A_RESERVATION : 0);
	*thread = own(process) ? CreateThread(security, stack, (LPTHREAD_START_ROUTINE)routine, parameter, flags, id) :
		CreateRemoteThread(process, security, stack, (LPTHREAD_START_ROUTINE)routine, parameter, flags, id);
	return done(*thread != NULL);
}

NATIVE(NTSTATUS) RtlCreateUserThread(HANDLE process, SECURITY_DESCRIPTOR *descriptor, BOOLEAN suspended, ULONG zero_bits, SIZE_T reserve, SIZE_T commit,
	void *routine, void *parameter, HANDLE *thread, CLIENT_ID *client)
{
	SECURITY_ATTRIBUTES security = {sizeof security, descriptor, FALSE};
	HANDLE handle;
	DWORD id = 0;
	const NTSTATUS status = start(&handle, process, &security, routine, parameter, suspended, reserve, &id);
	if (!NT_SUCCESS(status))
		return status;
	if (client)
		*client = (CLIENT_ID){(HANDLE)(ULONG_PTR)GetProcessId(process), (HANDLE)(ULONG_PTR)id};
	if (thread)
		*thread = handle;
	else
		CloseHandle(handle);
	return status;
}

NATIVE(NTSTATUS) NtCreateThreadEx(HANDLE *thread, ACCESS_MASK access, const OBJECT_ATTRIBUTES *attributes, HANDLE process, void *routine, void *parameter,
	ULONG flags, SIZE_T zero_bits, SIZE_T commit, SIZE_T reserve, attribute_list *list)
{
	SECURITY_ATTRIBUTES security = {sizeof security, attributes ? attributes->SecurityDescriptor : NULL, attributes && (attributes->Attributes & 2)};
	DWORD id = 0;
	const NTSTATUS status = start(thread, process, &security, routine, parameter, (flags & CREATED_SUSPENDED) != 0, reserve, &id);
	const SIZE_T count = list ? (list->length - offsetof(attribute_list, items)) / sizeof list->items[0] : 0;
	for (SIZE_T index = 0; NT_SUCCESS(status) && index < count; ++index)
		if (list->items[index].kind == ATTRIBUTE_CLIENT_ID && list->items[index].size >= sizeof(CLIENT_ID)) {
			*(CLIENT_ID *)list->items[index].value = (CLIENT_ID){(HANDLE)(ULONG_PTR)GetProcessId(process), (HANDLE)(ULONG_PTR)id};
			if (list->items[index].answered)
				*list->items[index].answered = sizeof(CLIENT_ID);
		}
	return status;
}

NATIVE(void) RtlExitUserThread(ULONG status)
{
	ExitThread(status);
}

static NTSTATUS counted(DWORD before, ULONG *count)
{
	if (before == (DWORD)-1)
		return last_status();
	if (count)
		*count = before;
	return STATUS_SUCCESS;
}

NATIVE(NTSTATUS) NtSuspendThread(HANDLE thread, ULONG *count) { return counted(SuspendThread(thread), count); }
NATIVE(NTSTATUS) NtResumeThread(HANDLE thread, ULONG *count) { return counted(ResumeThread(thread), count); }
NATIVE(NTSTATUS) NtAlertResumeThread(HANDLE thread, ULONG *count) { return counted(ResumeThread(thread), count); }
NATIVE(NTSTATUS) NtGetContextThread(HANDLE thread, CONTEXT *context) { return done(GetThreadContext(thread, context)); }
NATIVE(NTSTATUS) NtSetContextThread(HANDLE thread, const CONTEXT *context) { return done(SetThreadContext(thread, context)); }

NATIVE(NTSTATUS) NtTerminateThread(HANDLE thread, NTSTATUS status)
{
	if (!thread || GetThreadId(thread) == GetCurrentThreadId())
		ExitThread((DWORD)status);
	return done(TerminateThread(thread, (DWORD)status));
}

/* Without a process the call ends the other threads, which the process's own end does as well. */
NATIVE(NTSTATUS) NtTerminateProcess(HANDLE process, NTSTATUS status)
{
	return process ? done(TerminateProcess(process, (UINT)status)) : STATUS_SUCCESS;
}

static NTSTATUS each_thread(HANDLE process, BOOL resume)
{
	const DWORD id = GetProcessId(process);
	THREADENTRY32 entry = {sizeof entry};
	if (!id)
		return last_status();
	const HANDLE list = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
	if (list == INVALID_HANDLE_VALUE)
		return last_status();
	for (BOOL more = Thread32First(list, &entry); more; more = Thread32Next(list, &entry)) {
		if (entry.th32OwnerProcessID != id || entry.th32ThreadID == GetCurrentThreadId())
			continue;
		const HANDLE thread = OpenThread(THREAD_SUSPEND_RESUME, FALSE, entry.th32ThreadID);
		if (!thread)
			continue;
		if (resume)
			ResumeThread(thread);
		else
			SuspendThread(thread);
		CloseHandle(thread);
	}
	CloseHandle(list);
	/* The caller's own thread stops last, with everything else done. */
	if (!resume && id == GetCurrentProcessId())
		SuspendThread(GetCurrentThread());
	return STATUS_SUCCESS;
}

NATIVE(NTSTATUS) NtSuspendProcess(HANDLE process) { return each_thread(process, FALSE); }
NATIVE(NTSTATUS) NtResumeProcess(HANDLE process) { return each_thread(process, TRUE); }

/* The native call queued to a thread has three arguments where the Win32 one has one. */
typedef struct {
	void (NTAPI *routine)(ULONG_PTR, ULONG_PTR, ULONG_PTR);
	ULONG_PTR arguments[3];
} queued_call;

static void CALLBACK run_queued(ULONG_PTR parameter)
{
	const queued_call call = *(queued_call *)parameter;
	release((void *)parameter);
	call.routine(call.arguments[0], call.arguments[1], call.arguments[2]);
}

NATIVE(NTSTATUS) NtQueueApcThread(HANDLE thread, void (NTAPI *routine)(ULONG_PTR, ULONG_PTR, ULONG_PTR), ULONG_PTR first, ULONG_PTR second, ULONG_PTR third)
{
	if (GetProcessIdOfThread(thread) != GetCurrentProcessId())
		return GetProcessIdOfThread(thread) ? STATUS_ACCESS_DENIED : STATUS_INVALID_HANDLE;
	queued_call *call = allocate(sizeof *call);
	if (!call)
		return STATUS_NO_MEMORY;
	*call = (queued_call){routine, {first, second, third}};
	if (QueueUserAPC(run_queued, thread, (ULONG_PTR)call))
		return STATUS_SUCCESS;
	const NTSTATUS status = last_status();
	release(call);
	return status;
}

NATIVE(BOOL) RtlIsCurrentProcess(HANDLE process) { return process == GetCurrentProcess() || own(process); }
NATIVE(BOOL) RtlIsCurrentThread(HANDLE thread) { return thread == GetCurrentThread() || GetThreadId(thread) == GetCurrentThreadId(); }

NATIVE(void *) RtlGetCurrentPeb(void)
{
#ifdef _WIN64
	return (void *)__readgsqword(0x60);
#else
	return (void *)__readfsdword(0x30);
#endif
}

NATIVE(BOOLEAN) RtlIsProcessorFeaturePresent(ULONG feature) { return (BOOLEAN)IsProcessorFeaturePresent(feature); }
NATIVE(void *) RtlEncodePointer(void *pointer) { return EncodePointer(pointer); }
NATIVE(void *) RtlDecodePointer(void *pointer) { return DecodePointer(pointer); }
NATIVE(void *) RtlEncodeSystemPointer(void *pointer) { return EncodeSystemPointer(pointer); }
NATIVE(void *) RtlDecodeSystemPointer(void *pointer) { return DecodeSystemPointer(pointer); }
NATIVE(void) RtlSetUnhandledExceptionFilter(LPTOP_LEVEL_EXCEPTION_FILTER filter) { SetUnhandledExceptionFilter(filter); }
NATIVE(void) NtFlushProcessWriteBuffers(void) { FlushProcessWriteBuffers(); }
