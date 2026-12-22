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
