/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven ntdll component: one-time initialization, shared and exclusive resources, barriers, and the locks of the process and the loader. */
#include "ntdll_private.h"

__declspec(dllimport) NTSTATUS NTAPI RtlWaitOnAddress(const void *address, const void *compare, SIZE_T size, const LARGE_INTEGER *timeout);
__declspec(dllimport) void NTAPI RtlWakeAddressAll(const void *address);

static NTSTATUS once_status(BOOL worked)
{
	return worked ? STATUS_SUCCESS : GetLastError() == ERROR_INVALID_PARAMETER ? STATUS_INVALID_PARAMETER : STATUS_UNSUCCESSFUL;
}

NATIVE(void) RtlRunOnceInitialize(INIT_ONCE *once)
{
	InitOnceInitialize(once);
}

/* STATUS_PENDING asks the caller to initialize and then to complete. */
NATIVE(NTSTATUS) RtlRunOnceBeginInitialize(INIT_ONCE *once, ULONG flags, void **context)
{
	BOOL pending = FALSE;
	const NTSTATUS status = once_status(InitOnceBeginInitialize(once, flags, &pending, context));
	return NT_SUCCESS(status) && pending ? STATUS_PENDING : status;
}

NATIVE(NTSTATUS) RtlRunOnceComplete(INIT_ONCE *once, ULONG flags, void *context)
{
	return once_status(InitOnceComplete(once, flags, context));
}

NATIVE(NTSTATUS) RtlRunOnceExecuteOnce(INIT_ONCE *once, PINIT_ONCE_FN routine, void *parameter, void **context)
{
	return once_status(InitOnceExecuteOnce(once, routine, parameter, context));
}

/* RTL_RESOURCE. The two semaphores of Windows are a condition variable here; the counters keep their places. */
typedef struct {
	CRITICAL_SECTION lock;
	CONDITION_VARIABLE released;
	ULONG shared_waiters;
	HANDLE exclusive_semaphore;
	ULONG exclusive_waiters;
	LONG active;
	HANDLE owner;
	ULONG flags;
	void *debug;
} RTL_RESOURCE;

#define SELF ((HANDLE)(ULONG_PTR)GetCurrentThreadId())

NATIVE(void) RtlInitializeResource(RTL_RESOURCE *resource)
{
	ZeroMemory(resource, sizeof *resource);
	InitializeCriticalSection(&resource->lock);
}

NATIVE(void) RtlDeleteResource(RTL_RESOURCE *resource)
{
	DeleteCriticalSection(&resource->lock);
}

/* `active` counts the readers, or below zero the times its owner took it for itself. */
NATIVE(BOOLEAN) RtlAcquireResourceExclusive(RTL_RESOURCE *resource, BOOLEAN wait)
{
	EnterCriticalSection(&resource->lock);
	BOOLEAN free = !resource->active || (resource->active < 0 && resource->owner == SELF);
	if (!free && wait) {
		++resource->exclusive_waiters;
		while (resource->active)
			SleepConditionVariableCS(&resource->released, &resource->lock, INFINITE);
		--resource->exclusive_waiters;
		free = TRUE;
	}
	if (free) {
		--resource->active;
		resource->owner = SELF;
	}
	LeaveCriticalSection(&resource->lock);
	return free;
}
